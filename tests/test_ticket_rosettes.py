"""Robert, 17 Dec 2026: the near misses of a ticket audited without a Gold are paid too, from a given block height.

Core refuses them today: a claim names its report by its request, and the audit of such a ticket is kept under its
request and owner. ticket_rosettes_from gives the height from which any Gold may carry them. From there the miner
also gives those of the tickets settled before it, from their sealed reports. Real miner, real node service, real node queue and real
export. The chain, the proofs and the transport are fixtures; Core's own rule is tested in gold_self_reservation_test.cpp.
"""
from dataclasses import replace
import json
from pathlib import Path
import re
import unittest
from unittest.mock import patch

from incident_gold_reorg import data, relay, worker
import gold_chain_rules as rules
import horizon_range_awards as awards
import test_compact_gold_rosettes as r
import test_range_award_files as files
from test_rosette_early import Chain, EarlyRosettes, entries_of
from test_rosette_restart import one_pass

CORE = Path(__file__).resolve().parents[1] / "wallet/riecoin-core-upstream-v2606/src/pgn/gold_chain_rules.h"
START = 40


class TicketChain(Chain):
    """Core's rule: a claim of an audited ticket is refused before the height, and a gap is paid once."""

    def __init__(self, core):
        super().__init__(core)
        self.start = START

    def call(self, method, params):
        if self.core.height + 1 < self.start:
            raise r.CoreRpcError(-25, "Rosette claim does not match settled audit history")
        return super().call(method, params)


class TicketsWithoutGold(EarlyRosettes):
    start = START

    def setUp(self):
        base = replace(rules.SELF_RESERVATION_RULES, report_audits_from=1, ticket_unique_from=1)
        self.active = replace(base, ticket_rosettes_from=self.start)
        for module in (worker, relay):
            self.enterContext(patch.object(module, "rules_for", lambda genesis: self.active))
        super().setUp()
        for module in (worker, relay):  # the harness installs its own table last
            self.enterContext(patch.object(module, "rules_for", lambda genesis: self.active))
        self.chain = TicketChain(self.core)
        self.queue.gateway.rpc = self.chain
        self.client.status = lambda: dict(ready=True, head_hash=self.core.head, head_height=self.core.height)
        core = self.core.call

        def call(method, params=None):  # this range has no Gold: Core knows the ticket as a member of its batch only
            if method == "getpgngoldauditdraw" and len(params) < 4:
                return dict(core(method, params[:2]), request_id="cc" * 32, audited=False)
            return core(method, params)
        self.enterContext(patch.object(self.core, "call", side_effect=call))
        self.enterContext(patch.object(self.service, "_report_place", return_value=dict(
            block=data.HEAD, position=1, path=["ab" * 32])))

    def saved(self):
        state = super().saved()
        del state["early_proof"]
        state["deposit"] = "01"
        self.path.write_bytes(worker.canonical_bytes(state) + b"\n")
        return state

    def settle(self, miner):
        """As the confirmation look does today (_inspect), before the height."""
        self.core.mine(audited=7)
        _, state, report = next(miner._active())
        self.assertTrue(miner._set_settled_aside(self.path, state, report))
        for _ in range(3):
            self.idle(miner)
            self.core.mine()
        self.assertEqual(len(self.sent), 1)
        self.assertEqual(self.proofs(), [])
        self.assertTrue(self.path.with_suffix(".json.settled").is_file())

    def proofs(self):
        return sorted(p.name for p in self.path.parent.glob("*.rosettes*") if "delivered" not in p.name)


def load_tests(loader, _, __):
    # The inherited tests are those of a Gold: only the tests below are about a ticket without one.
    suite = unittest.TestSuite()
    for case in (NotDelivered, FromTheHeight, OneRule, Attribution):
        suite.addTests(case(name) for name in sorted(vars(case)) if name.startswith("test_"))
    return suite


class NotDelivered(TicketsWithoutGold):
    start = 0

    def test_height_zero_changes_nothing(self):
        miner = self.new_miner()
        self.assertEqual(miner._open_audit_reports(), {}, "such a deposit is not shown to the node")
        self.settle(miner)
        reply = self.service.miner_work(data.OWNER, [relay.report_wire(self.report)])
        self.assertEqual(reply["audited"], [])
        self.assertFalse(list(self.path.parent.glob("*rosettes-delivered*")))
        self.core.height = START + 50
        self.core.mine()
        self.idle(self.new_miner())
        self.assertEqual(len(self.sent), 1)


class FromTheHeight(TicketsWithoutGold):
    def reach(self):
        while self.core.height + 1 < START:
            self.core.mine()

    def test_refused_before_the_height_then_paid_once(self):
        miner = self.new_miner()
        self.settle(miner)
        self.assertLess(self.core.height + 1, START)
        self.assertIsNone(self.next_gold(), "no Gold carries them before the height")
        sent = len(self.sent)
        builds = self.builds.call_count
        for _ in range(3):
            self.idle(miner)
        self.assertEqual(len(self.sent), sent, "and is not offered again and again")
        self.reach()
        for _ in range(3):
            self.idle(miner)
        self.assertTrue(self.next_gold(), "the first Gold that may carry them does")
        self.assertEqual(self.sent[-1], self.sent[0], "activation rebuilds the same proof")
        self.assertEqual(self.builds.call_count, 2 * builds)
        self.assertTrue(self.chain.counted)
        paid = set(self.chain.counted)
        self.assertEqual(self.proofs(), [])
        for _ in range(4):
            self.idle(miner)
            self.assertIsNone(self.next_gold(), "never carried twice")
        self.idle(self.new_miner())
        self.assertIsNone(self.next_gold(), "nor after a restart")
        self.assertEqual(self.chain.counted, paid)

    def test_a_restart_while_they_wait_loses_nothing(self):
        self.settle(self.new_miner())
        self.idle(self.new_miner())
        self.reach()
        miner = self.new_miner()
        for _ in range(3):
            self.idle(miner)
        self.assertTrue(self.next_gold())

    def test_those_marked_done_by_the_version_before_are_offered_once_more(self):
        """Real chain, 23 Dec 2026: its node had answered yes, then dropped them after two hours."""
        self.settle(self.new_miner())
        self.reach()
        archive = self.path.with_name(self.path.name + ".settled")
        state = worker.canonical_bytes(worker.read_state(archive))
        for mark in ("done", "kept"):  # until 23 December, then until Beta 152
            archive.with_suffix(f".rosettes-{mark}-" + worker.sha256(state).hexdigest()).write_bytes(b"")
        for _ in range(3):
            self.idle(self.new_miner())
        self.assertTrue(self.next_gold())

    def test_given_back_once_not_at_every_restart(self):
        self.settle(self.new_miner())
        self.reach()
        miner = self.new_miner()
        for _ in range(3):
            self.idle(miner)
        self.assertTrue(self.next_gold())
        sent = len(self.sent)
        for _ in range(2):
            again = self.new_miner()
            for _ in range(3):
                self.idle(again)
        self.assertEqual(len(self.sent), sent)

    def test_after_the_height_the_next_gold_carries_them_at_once(self):
        self.reach()
        miner = self.new_miner()
        self.idle(miner)
        # Handed over once before the audit, as a Gold's (test_rosette_early): this node holds no such report.
        self.assertEqual((len(self.sent), self.queue.waiting(10)), (1, []))
        self.sent.clear()
        self.core.mine(audited=7)
        self.idle(miner)
        self.assertEqual(len(self.sent), 1)
        self.assertTrue(self.next_gold(), "no wait for the settlement depth")

    def test_an_unreachable_node_never_loses_them(self):
        miner = self.new_miner()
        self.settle(miner)
        self.reach()
        self.client.status = lambda: (_ for _ in ()).throw(worker.WorkServiceUnavailable("down"))
        for _ in range(3):
            self.idle(miner)
        self.client.status = lambda: dict(ready=True, head_hash=self.core.head, head_height=self.core.height)
        for _ in range(3):
            self.idle(miner)
        self.assertTrue(self.next_gold())


class OneRule(unittest.TestCase):
    def test_core_and_engine_have_the_same_height(self):
        source = CORE.read_text(encoding="utf-8")
        height, = re.findall(r"TicketRosettesFrom551f12d3\{(\d+)\}", source)
        self.assertEqual(int(height), rules.TICKET_ROSETTES_FROM_551F12D3)
        self.assertEqual(source.count("ticket_rosettes_from = TicketRosettesFrom551f12d3"), 1)
        self.assertEqual(rules.COLOUR_RULES.ticket_rosettes_from, rules.TICKET_ROSETTES_FROM_551F12D3)
        for genesis, row in rules.RULE_TABLE[:-1]:
            self.assertEqual(row.ticket_rosettes_from, 0, genesis)

    def test_active_from_its_height_only(self):
        on = replace(rules.COLOUR_RULES, ticket_rosettes_from=700)
        self.assertEqual([on.ticket_rosettes_active(h) for h in (None, 699, 700, 701)], [False, False, True, True])
        self.assertFalse(replace(on, ticket_unique_from=0).ticket_rosettes_active(700))
        self.assertFalse(replace(on, ticket_rosettes_from=0).ticket_rosettes_active(10**9))


class Attribution(unittest.TestCase):
    """The export names the owner Core paid, also when a ticket and a later Gold share their request."""

    def proof(self, report, lower, gap, *, combined=False):
        from horizon_gold_proof import compact
        segment, siblings = f"segment {lower}".encode(), [bytes([i]) * 32 for i in range(1, 8)]
        node, index = awards.sha256(segment).digest(), 25
        for sibling in siblings:
            node = awards.sha256(b"PGN result node V1\0" + (sibling + node if index % 2 else node + sibling)).digest()
            index //= 2
        identity = bytes.fromhex(report["ticket"])
        for value in (report["start"], report["end"] - report["start"]):
            raw = value.to_bytes((value.bit_length() + 7) // 8, "big")
            identity += compact(len(raw)) + raw
        root = awards.sha256(b"PGN range root V1\0" + identity + compact(100) + node).digest()
        other = b"\x5a" * 32
        report["details_root"] = (awards.sha256(b"PGN/GOLD-SCIENTIFIC-ROOT/2\0" + root + other).digest()
                                  if combined else root).hex()
        return (bytes.fromhex(report["request"])[::-1] + ((combined << 31) | 25).to_bytes(4, "little")
                + compact(0) + compact(7) + b"".join(siblings) + files.field(segment) + files.field(files.certified(lower, gap))
                + (root + other if combined else b""))

    def test_the_proof_names_the_report(self):
        request, start = "1" * 64, files.ORIGIN
        ticket = dict(request=request, ticket="3" * 64, start=start, end=start + files.files.RANGE_SIZE)
        gold = dict(ticket, ticket="4" * 64)
        claims = [self.proof(ticket, files.PRIME + 2, 1220), self.proof(gold, files.PRIME + 4, 1220, combined=True)]
        payload = b"PGN/GOLD-ROSETTE-CLAIMS/2\0" + files.compact(2)
        # Version 2 always opens the roots when a claim has them, and version 1 never: both shapes are read.
        first, second = [list(awards.rosette_proofs(payload[:-1] + files.compact(1) + claim))[0] for claim in claims]
        self.assertTrue(awards.in_report(first[3], ticket) and awards.in_report(second[3], gold))
        self.assertFalse(awards.in_report(first[3], gold) or awards.in_report(second[3], ticket))

    def test_a_ticket_without_a_gold_is_paid_to_its_owner(self):
        chain = files.Rpc()
        real = chain.call
        key = "9" * 64  # its audit key: Core lists the ticket under it, with its own request beside

        def call(method, params=()):
            page = real(method, params)
            if method == "getpgnworkview":
                for row in page["reports"] + page["audits"]:
                    if row["request_id"] == "2" * 64:
                        row.update(request_id=key, ticket_request="2" * 64)
                for row in page["audits"]:
                    row["details_root"] = "ab" * 32
            return page
        before = awards.read_awards(chain, *self.read(chain))
        with patch.object(chain, "call", call):
            reports, height = self.read(chain)
            self.assertIn(key, reports)
            self.assertEqual(awards.read_awards(chain, reports, height), before)

    @staticmethod
    def read(chain):
        reports, _, height = awards.read_reports(chain)
        return reports, height


if __name__ == "__main__":
    unittest.main()
