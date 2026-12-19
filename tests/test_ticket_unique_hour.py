"""One hour, even in a block, once the chain settles one report per range (ticket_unique_from). Off everywhere."""
from dataclasses import replace
import sqlite3
import unittest
from unittest.mock import patch

import test_expired_self_reports as exp
from test_expired_self_reports import (ALICE, BLOCK, BOB, CHAIN, FORK, HOUR, ISSUE, PARENT, _id, _script, _tagged_hash,
                                       reservation)
import gold_chain_rules
from gold_chain_rules import RULE_TABLE, WEEKLY_AUDIT_RULES
from light_gateway import CoreObservationError, InvalidScope

MINED = ISSUE + 600  # the carrying block's time


class Gateway(exp.Gateway):
    broken = False

    def _call(self, method, args):
        if method == "getblockheader" and args == [BLOCK]:
            if self.broken:
                raise CoreObservationError("header unavailable")
            return dict(hash=BLOCK, height=22, confirmations=1 if self.tip == BLOCK else -1, time=MINED,
                        previousblockhash=PARENT)
        return super()._call(method, args)


class UniqueHour(exp.Expiry):
    """The inherited cases must also hold: only tickets carried by a block change."""
    height = 1

    def setUp(self):
        rules = replace(WEEKLY_AUDIT_RULES, ticket_unique_from=self.height)
        table = tuple((g, rules if g == CHAIN else r) for g, r in RULE_TABLE)
        self.enterContext(patch.object(gold_chain_rules, "RULE_TABLE", table))
        self.enterContext(patch.object(exp, "Gateway", Gateway))
        super().setUp()

    def included(self, piece):
        root = self.g.roots[BLOCK] = self.batch(piece)
        self.g.tip = BLOCK
        with self.db:
            self.settlement.batches.accept(self.db, (CHAIN, PARENT, piece.request), root, BLOCK, 22)
        return root

    def relayed(self, piece, forget):
        """The neighbour's batch. forget: this node never saw the report nor its signed hour."""
        batches = self.settlement.batches
        rows = self.db.execute(f"SELECT {batches.REPORT_FIELDS} FROM compact_gold_reports").fetchall()
        batch = batches.report_batch(CHAIN, rows, owned=True)
        if forget:
            with self.db:
                for table in "compact_gold_reports", "compact_gold_assignments", "self_reservations":
                    self.db.execute(f"DELETE FROM {table}")
        self.g.roots[BLOCK] = batch.root
        self.g.tip = BLOCK
        batches.keep_placed(BLOCK, PARENT, 22, batch, rows, b"placed")

    # ---- the four inherited cases that state today's protection of an included report
    def test_m10_empty_active_then_expired_with_one_inclusion(self):
        ticket60 = self.stage(reservation(59))
        self.g.roots[BLOCK] = self.batch(ticket60)
        for number in 26, 70, 91:
            self.stage(reservation(number))
        self.now += HOUR - 1
        self.assertEqual(self.draws(), [])
        self.now += 1
        self.g.tip = BLOCK
        self.assertEqual(self.draws(), list(exp.HOLES))

    def test_inclusion_after_e_then_reorganisation(self):
        old = self.stage(reservation(59))
        self.included(old)
        self.now = old.deadline - 1
        self.assertNotIn(59, self.draws())
        self.now += 1
        self.assertIn(59, self.draws())
        self.g.tip = FORK
        self.assertIn(59, self.draws())
        self.assertEqual(len(self.archive()), 1)

    def test_relayed_place_alone_protects_ticket_60(self):
        old = self.stage(reservation(59))
        self.relayed(old, forget=False)
        self.now = old.deadline - 1
        self.assertNotIn(59, self.draws())
        self.now += 1  # its signed hour is known here: not one second more
        self.assertIn(59, self.draws())
        self.assertEqual(self.settlement.batches.report_place(old.request, ALICE, 22)["block"], BLOCK)

    def test_evicted_neighbour_place_before_first_expiry_read(self):
        old = self.stage(reservation(59))
        self.relayed(old, forget=False)
        with self.db:
            self.db.execute("DELETE FROM compact_gold_report_places")
        self.now += HOUR
        self.assertIn(59, self.draws())
        self.assertEqual(self.settlement.batches.report_place(old.request, ALICE, 22)["block"], BLOCK)

    def test_late_neighbour_place_only_pins_the_signed_leaf(self):
        old = self.stage(reservation(59))
        batches = self.settlement.batches
        rows = self.db.execute(f"SELECT {batches.REPORT_FIELDS} FROM compact_gold_reports").fetchall()
        self.now = old.deadline
        self.assertIn(59, self.draws())
        batch = batches.report_batch(CHAIN, rows, owned=True)
        self.g.tip, self.g.roots[BLOCK] = BLOCK, batch.root
        batches.keep_placed(BLOCK, PARENT, 22, batch, rows, b"placed")
        self.assertIn(59, self.draws())
        self.assertEqual(batches.report_place(old.request, ALICE, 22)["block"], BLOCK)

    def test_batch_becomes_canonical_after_local_release_then_leaves_again(self):
        old = self.stage(reservation(59))
        self.g.roots[BLOCK] = self.batch(old)
        self.now = old.deadline
        self.assertIn(59, self.draws())
        self.g.tip = BLOCK
        self.assertIn(59, self.draws())
        self.stage(reservation(59, BOB, self.now))
        self.assertNotIn(59, self.draws())

    def test_gold_and_audit_registry_both_keys_and_degraded_window(self):
        pieces = [self.stage(reservation(n)) for n in exp.HOLES]
        self.now += HOUR
        self.g.tip, self.g.window = BLOCK, [70, 91]
        self.g.audits[pieces[2].request] = True  # settled: never again
        subject = _tagged_hash("PGN/GOLD/TICKET-AUDIT/1", _id(pieces[3].request) + _script(ALICE))
        self.g.audits[_tagged_hash("PGN/GOLD/CERTIFIED-BATCH-REPORT/1", _id(CHAIN) + _id(subject))] = False
        self.assertEqual(self.draws(), [91])  # opened, its audits not passed, its hour over

    def test_known_gold_before_batch_index_and_retained_unreadable_proof(self):
        invalid = self.stage(reservation(91))
        with self.db:
            self.db.execute("UPDATE compact_gold_assignments SET proof=?", (reservation(26).lease_wire(),))
        self.now += HOUR
        self.assertNotIn(91, self.draws())  # no trustworthy hour
        self.assertFalse(self.archive())
        self.assertEqual(invalid.range, 91)

    def test_new_place_arriving_during_verification_is_preserved(self):
        piece = self.stage(reservation(26))
        self.relayed(piece, forget=False)
        self.now = piece.deadline
        self.assertIn(26, self.draws())
        self.assertEqual(self.settlement.batches.report_place(piece.request, ALICE, 22)["block"], BLOCK)

    def draws(self):
        """What the miner can really get: the draw window, then the store."""
        free = self.service._draw_window(self.service.window())
        return [n for n in exp.HOLES if n in free and self.store.draw([n]) == n]

    # ---- the whole life of a ticket carried by a block and never audited
    def test_included_ticket_is_mined_again_by_another_miner(self):
        old, other = self.stage(reservation(59)), self.stage(reservation(70, BOB, ISSUE + 1200))
        root = self.included(old)
        batches = self.settlement.batches
        winner = self.db.execute("SELECT winner FROM compact_gold_batches").fetchone()[0]
        published = batches.placement_rows(PARENT, winner, 0, 2, root)
        self.assertEqual(len(published), 2)
        self.now = old.deadline
        self.assertEqual(self.draws(), [26, 59, 91])  # ticket 71 keeps its own hour
        new = self.stage(reservation(59, BOB, self.now))
        self.assertNotIn(59, self.draws())
        self.assertEqual(self.db.execute("SELECT actor_script FROM compact_gold_reports WHERE request_id=?",
                                         (old.request,)).fetchone(), (BOB,))
        # The block's batch is still published as it was, and the first report can still be audited.
        self.assertEqual(batches.placement_rows(PARENT, winner, 0, 2, root), published)
        self.assertEqual(batches.report_place(old.request, ALICE, 22)["block"], BLOCK)
        self.assertIsNone(batches.report_place(new.request, BOB, 22))
        # Nobody takes the new report for the one already in the block.
        head = self.g._head()
        self.assertEqual({r.request for _, _, r, _ in self.pending(head)}, {other.request})
        with self.assertRaises(InvalidScope):
            self.stage(old)
        self.restart()
        self.g.tip, self.g.roots[BLOCK] = BLOCK, root
        self.assertNotIn(59, self.draws())
        self.now = new.deadline
        self.assertIn(59, self.draws())
        self.assertEqual(len([1 for proof, *_ in self.archive() if proof in (old.lease_wire(), new.lease_wire())]), 2)

    def pending(self, head):
        with patch("compact_gold_batches.settled_audit_requests", return_value=set()):
            return self.settlement.batches.pending_work(dict(head, head_height=23))[1]

    def test_unknown_hour_waits_one_hour_after_the_block(self):
        self.relayed(self.stage(reservation(59)), forget=True)
        self.now = MINED + HOUR - 1
        self.assertNotIn(59, self.draws())
        self.now += 1
        self.assertIn(59, self.draws())

    def test_unreadable_block_time_only_defers(self):
        self.relayed(self.stage(reservation(59)), forget=True)
        self.now = MINED + HOUR
        self.g.broken = True
        self.assertNotIn(59, self.draws())
        self.g.broken = False
        self.assertIn(59, self.draws())


class BeforeTheHeight(exp.Expiry):
    """Same Core and engine, height not reached: exactly today's behaviour, all inherited cases."""
    def setUp(self):
        rules = replace(WEEKLY_AUDIT_RULES, ticket_unique_from=1000)
        table = tuple((g, rules if g == CHAIN else r) for g, r in RULE_TABLE)
        self.enterContext(patch.object(gold_chain_rules, "RULE_TABLE", table))
        super().setUp()


class Off(unittest.TestCase):
    def test_only_the_16_december_testnet_sets_it(self):
        # The 16 Dec testnet (1b003fb5) sets it, and so does every later one (551f12d3, 17 Dec, keeps its rules).
        first = next(index for index, (genesis, _) in enumerate(RULE_TABLE) if genesis.startswith("1b003fb5"))
        for genesis, rules in RULE_TABLE[:first]:
            self.assertEqual(rules.ticket_unique_from, 0, genesis)
            self.assertFalse(rules.unique_tickets_active(10 ** 6))
        for genesis, rules in RULE_TABLE[first:]:
            self.assertTrue(rules.unique_tickets_active(1), genesis)


del exp.Expiry  # run once, by its own file
if __name__ == "__main__":
    unittest.main()
