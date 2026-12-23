"""M19. Real ticket, report and batch transitions with in-memory SQLite and simulated Core."""
from pathlib import Path
import unittest
from unittest.mock import patch

import test_expired_self_reports as exp
import test_settled_draw as draw
from gold_audit_proof import GoldReport
from gold_publication import SCIENCE_BLOCK
from horizon_gold_proof import push
from relay_gold import BatchKind, GoldKind
from relay_reports import ReportKind, encode_report
from relay_self_reservations import ReservationKind
from ticket_intent import _id


class ProductionHistory(unittest.TestCase):
    restart = exp.Expiry.restart
    stage = exp.Expiry.stage
    payload = exp.Expiry.payload
    archive = exp.Expiry.archive
    batch = exp.Expiry.batch

    def setUp(self):
        exp.Expiry.setUp(self)
        draw.SettledRanges.core(self, "lowest_unsearched")
        self.settled = []

    def after_window_shift(self, *, late_place=False):
        # A peer signed the new hour before a fork reopened a lower range.
        # At the receiving node this range is now outside the 400 offered for
        # a new draw, but Core still admits a claim and has no qualified entry.
        number = self.g.window[-1]
        if not late_place:
            self.g.tip = exp.BLOCK
        old = self.stage(exp.reservation(number))
        if late_place:
            # The old report was an ordinary member, not the Gold closing its range.
            winner = self.stage(exp.reservation(draw.FIRST, "0014" + "56" * 20))
            root = self.batch(winner)
        self.now = old.deadline
        fresh = exp.reservation(number, exp.BOB, self.now)
        if late_place:
            self.service.window()
            self.assertIn(old.lease_wire(), [row[0] for row in self.archive()])
            self.g.roots[exp.BLOCK] = root
            self.g.tip = exp.BLOCK
            self.closed.add(winner.range)
            self.service.window()
            self.assertIn(number, self.store.spent(None))
            self.closed.clear()
        self.g.tip = exp.FORK
        self.g.window = [draw.FIRST - 1, *self.g.window[:-1]]
        observed = self.service.window()
        self.assertNotIn(number, observed[2])
        self.assertIn(number, self.service.open_ranges(observed, number))
        self.assertEqual(fresh.request, old.request)
        self.assertIsNone(self.settlement.batches.report_place(old.request, old.owner, 22))
        return fresh

    def test_expired_unplaced_hour_cannot_veto_admitted_peer_report(self):
        fresh = self.after_window_shift()
        # The expired report was staged on BLOCK. Its parent header, now
        # off the active branch, must not be mistaken for PARENT at H21.
        original, orphan_reads = self.g._call, []

        def branch(method, args):
            if method == 'getblockheader' and args == [exp.BLOCK]:
                self.assertEqual(self.g.tip, exp.FORK)
                orphan_reads.append(method)
                return dict(hash=exp.BLOCK, height=22, confirmations=-1)
            return original(method, args)

        self.g._call = branch
        relay = ReportKind(self.g, clock=lambda: self.now)
        data = encode_report(exp.CHAIN, self.payload(fresh))
        self.assertIs(relay.verify(data), True)
        self.g.planned_report = self.settlement.stage_report
        self.assertTrue(relay.deliver(data)["report_staged"])
        self.assertTrue(orphan_reads)
        self.assertEqual(self.db.execute("SELECT proof FROM compact_gold_assignments").fetchone(),
                         (fresh.lease_wire(),))

    def test_orphaned_archive_cannot_veto_admitted_reservation(self):
        fresh = self.after_window_shift(late_place=True)
        relay = ReservationKind(self.service)
        data = relay.encode(fresh)
        self.assertIs(relay.verify(data), True)
        relay.deliver(data)
        self.assertEqual(self.store.live()[fresh.range], fresh)

    def test_orphaned_archive_cannot_veto_admitted_report(self):
        fresh = self.after_window_shift(late_place=True)
        self.stage(fresh)
        self.assertNotIn(fresh.lease_wire(), [row[0] for row in self.archive()])

    def test_refused_deposit_does_not_hold_the_next_range(self):
        mine = self.service.reserve()
        lost = exp.reservation(mine.range, exp.BOB, self.now)
        verdict = self.service.deposit(dict(head_hash=self.g.tip, reservation=lost.wire()))
        self.assertEqual(verdict["refusal"], "taken")
        offered = self.service.offer(dict(head_hash=self.g.tip, owner=exp.BOB, done=[]))
        next_piece = exp.reservation(int(offered["range"]), exp.BOB, self.now)
        self.assertNotEqual(next_piece.range, lost.range)
        self.assertTrue(self.service.deposit(dict(head_hash=self.g.tip, reservation=next_piece.wire()))["kept"])
        self.stage(next_piece)
        self.assertEqual(self.service.reserve(), mine)

    def test_certified_core_full_window_expiry_control(self):
        self.check_full_window("lowest_unsearched")

    def test_legacy_core_draw_with_only_expired_unplaced_reports(self):
        self.check_full_window(None)

    def check_full_window(self, mode):
        # Only the certified self_draw_from flag differs. All listed entries are
        # still eligible according to Core. Nothing was ever in a block.
        self.g.mode = mode
        for number in self.g.window:
            self.stage(exp.reservation(number, issued=self.now))
            self.now += exp.HOUR
        window = self.service.window()[2]
        self.assertEqual(len(window), 400 if mode is None else len(self.g.window))
        self.assertFalse(self.store.live())
        self.assertIsNotNone(self.store.draw(window, self.now))

    def mixed_batch(self, *, relayed=False):
        self.g.window = list(range(1352, 1752))
        self.old = self.stage(exp.reservation(1352, exp.BOB))
        self.now = self.old.deadline - 1
        self.winner = self.stage(exp.reservation(1353, issued=self.now))
        batches = self.settlement.batches
        rows = self.db.execute(f"SELECT {batches.REPORT_FIELDS} FROM compact_gold_reports").fetchall()
        batch = batches.report_batch(exp.CHAIN, rows, owned=True)
        self.key = exp.CHAIN, exp.PARENT, self.winner.request
        self.members = [[r[0], r[4], r[5]] for r in sorted(rows, key=lambda r: batch.positions[r[0]])]
        self.assertEqual(len(self.members), 2)
        if relayed:
            self.relay = BatchKind(self.g)
            self.wire = self.relay.encode(exp.PARENT, self.winner.request, batch.root, self.members)
            self.assertIs(self.relay.verify(self.wire), True)
            self.relay.deliver(self.wire)
        else:
            self.assertEqual(self.batch(self.winner), batch.root)
        batches.require(self.key, batch.root, relayed=relayed)
        winner = self.winner
        fields = self.payload(winner)
        report = GoldReport(exp.CHAIN, winner.request, winner.range, 0, winner.owner,
                            fields["count_root"], fields["scientific_root"], winner.lease_wire())
        claim = report.claim(fields["signature"], *batch.path_for(winner.request))
        # Only Core judges the scientific proof. Use the existing network fixture's gap.
        candidate = dict(lower_prime="150338268368908818019", gap="1302")
        self.job = dict(head_hash=exp.PARENT, request_id=winner.request, scientific_root=report.scientific_root,
                        commitment=batch.root, claim=claim, gold_candidate=candidate)
        proof = (b"\x6a" + push(b"PGNPROOF-UNAPPROVED-1") + push(SCIENCE_BLOCK + _id(winner.request))).hex()
        self.intent = dict(head_hash=exp.PARENT, request_id=winner.request, commitment=batch.root,
                           claim=claim, proof=proof, audit_receipts=None)
        call = self.g._call

        def rpc(method, args):
            if method == "getpgnscientificwork":
                self.assertEqual(args, [winner.request, report.scientific_root, None, claim, batch.root, candidate])
                return dict(schema="PGN_NATIVE_SCIENTIFIC_WORK1", parent=exp.PARENT, height=22,
                            request_id=winner.request, genesis=exp.CHAIN, accepted=False,
                            report_root=report.scientific_root, gold_candidate=candidate)
            if method == "getpgnscientifictemplate":
                self.assertEqual(args[:6], [proof, None, None, None, claim, batch.root])
                return dict(work_verified=True, accepted=False, parent=exp.PARENT, height=22,
                            hash=exp.BLOCK, block="aabb")
            if method == "submitblock":
                self.assertEqual(args, ["aabb"])
                self.g.roots[exp.BLOCK] = batch.root
                self.g.tip = exp.BLOCK
                return None
            return call(method, args)

        self.g._call = rpc
        return batch

    def expire_member(self):
        self.now = self.old.deadline
        self.service.window()
        self.assertLess(self.now, self.winner.deadline)
        self.assertEqual(self.g.tip, exp.PARENT)

    def submit_prepared(self):
        # Do not read a local payment file when using the simulated template.
        with patch.object(Path, "open", side_effect=FileNotFoundError):
            receipt = self.settlement.submit(self.intent)
        self.assertTrue(receipt["accepted"])
        self.assertEqual(receipt["block"], exp.BLOCK)
        self.assertTrue(self.settlement.batches.has_canonical(self.winner.request, self.g._head()))

    def test_same_prepared_intent_before_expiry_control(self):
        self.mixed_batch()
        self.settlement.prepare(self.job)
        self.submit_prepared()

    def test_expiry_between_quote_and_submission_keeps_prepared_winner(self):
        self.mixed_batch()
        self.settlement.prepare(self.job)
        self.expire_member()
        self.submit_prepared()

    def test_same_winner_can_rebuild_before_quote_after_another_member_expires(self):
        original = self.mixed_batch()
        self.expire_member()
        batches = self.settlement.batches
        try:
            batches.require(self.key, original.root)
            root = original.root
        except exp.InvalidScope:
            root = self.batch(self.winner)
            self.assertNotEqual(root, original.root)
            batches.require(self.key, root)
        self.g.roots[exp.BLOCK] = root
        self.g.tip = exp.BLOCK
        with self.db:
            batches.accept(self.db, self.key, root, exp.BLOCK, 22)
        self.assertTrue(batches.has_canonical(self.winner.request, self.g._head()))
        self.assertEqual(batches.report_place(self.winner.request, self.winner.owner, 22)["block"], exp.BLOCK)

    def test_peer_claim_still_reaches_core_after_another_member_expires(self):
        self.mixed_batch(relayed=True)
        gold = GoldKind(self.g)
        claim = gold.encode(self.job)
        self.assertIs(gold.verify(claim), True)
        self.expire_member()
        # Retry the original batch as a neighbour would. It cannot change the
        # root signed by the winner or renew a former member's signed hour.
        if self.relay.verify(self.wire) is True:
            self.relay.deliver(self.wire)
        self.assertIs(gold.verify(claim), True)


if __name__ == "__main__":
    unittest.main()
