"""Every ticket audited (Alex, 10 Dec 2026): on a chain that audits every report, a ticket without a Gold is
audited through its place in its block's report batch. Engine side of Core ReportAuditGoldRules."""
from pathlib import Path
import sys
import unittest

SOURCE = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(SOURCE / "src/engine/gold"), str(SOURCE / "src/engine/runtime_host"), str(SOURCE / "src/protocol")]

from gold_audit_proof import GoldReport, ReportBatch  # noqa: E402
from gold_chain_rules import FRONTIER_RULES, REPORT_AUDIT_RULES, SELF_RESERVATION_RULES, rules_for  # noqa: E402
from open_gold_audits import (OpenGoldAuditError, OpenGoldAuditOpening, OpenReceipts, member_subject,  # noqa: E402
                              place_from_wire, place_wire, ticket_subject)

CHAIN = "27fef3c54116e76f87e0060df9af1cab3126dfba47673e173e89176feabfa5d2"
REPORT_CHAIN = "093328ec9407c5dcc8ded42988d83b83e9bb20310c7bb9ede44045299e1ef0d5"  # Beta 85: the chain where every ticket report is audited
WEEKLY_HOURLY_CHAIN = "61589578f155ffb8dd337592e76a11519a726e7154845296afd6a4e18180b37c"  # 11 Dec reset: weekly pay, hourly target


def report(request, owner, count, range_number=1):
    return GoldReport(CHAIN, request, range_number, 0, owner, count, "55" * 32, "ab" * 40)


class ReportAuditRules(unittest.TestCase):
    def test_only_the_new_rules_audit_every_report(self):
        self.assertTrue(REPORT_AUDIT_RULES.reports_audited(1))
        self.assertFalse(REPORT_AUDIT_RULES.reports_audited(0))
        self.assertFalse(REPORT_AUDIT_RULES.reports_audited(None))
        self.assertEqual(rules_for(REPORT_CHAIN), REPORT_AUDIT_RULES)
        self.assertTrue(rules_for(REPORT_CHAIN).reports_audited(1))
        self.assertTrue(rules_for(WEEKLY_HOURLY_CHAIN).reports_audited(1))
        self.assertEqual(rules_for(WEEKLY_HOURLY_CHAIN).audit_pay_seconds, 604800)
        self.assertEqual(rules_for(WEEKLY_HOURLY_CHAIN).hourly_target_from, 1797012000)
        self.assertEqual(rules_for(REPORT_CHAIN).audit_pay_seconds, 0)
        for rules in (FRONTIER_RULES, SELF_RESERVATION_RULES, rules_for(CHAIN)):
            self.assertFalse(rules.reports_audited(10 ** 6))
        self.assertEqual(REPORT_AUDIT_RULES.__class__(**{**REPORT_AUDIT_RULES.__dict__, "report_audits_from": 0}),
                         FRONTIER_RULES)


class OwnedBatch(unittest.TestCase):
    def test_a_leaf_names_its_owner(self):
        mine, theirs = report("22" * 32, "0014" + "33" * 20, "44" * 32), report("22" * 32, "0014" + "77" * 20, "44" * 32)
        self.assertEqual(mine.identity, theirs.identity)
        self.assertNotEqual(mine.owned_leaf, theirs.owned_leaf)
        other = report("66" * 32, "0014" + "77" * 20, "88" * 32, 2)
        batch = ReportBatch([mine, other], owned=True)
        position, path = batch.path_for(mine.request)
        self.assertEqual(mine.batch_root(position, path, owned=True), batch.root)
        self.assertNotEqual(theirs.batch_root(position, path, owned=True), batch.root)
        self.assertNotEqual(ReportBatch([mine, other]).root, batch.root)


class TicketOpening(unittest.TestCase):
    def setUp(self):
        self.ticket = report("22" * 32, "0014" + "33" * 20, "44" * 32)
        other = report("66" * 32, "0014" + "77" * 20, "88" * 32, 2)
        position, path = ReportBatch([self.ticket, other], owned=True).path_for(self.ticket.request)
        self.place = ("aa" * 32, position, tuple(path))

    def opening(self, place):
        return OpenGoldAuditOpening(self.ticket, "bb" * 32, "0014" + "99" * 20, "cc" * 32, "-", "QUJD",
                                    "4b" + "00" * 160, place)

    def test_subject_and_draw_param(self):
        gold, ticket = self.opening(None), self.opening(self.place)
        self.assertEqual(gold.subject, self.ticket.request)
        self.assertIsNone(gold.member)
        self.assertEqual(ticket.subject, ticket_subject(self.ticket.request, self.ticket.owner))
        reblind = report(self.ticket.request, self.ticket.owner, "99" * 32)  # the same ticket, another blind
        self.assertNotEqual(reblind.owned_leaf, self.ticket.owned_leaf)
        self.assertEqual(ticket_subject(reblind.request, reblind.owner), ticket.subject, "one key per request and owner")
        self.assertNotEqual(ticket_subject(self.ticket.request, "0014" + "77" * 20), ticket.subject, "a rival keeps its own")
        self.assertEqual(member_subject(ticket.member), ticket.subject)
        self.assertEqual(ticket.member["request_id"], self.ticket.request)
        self.assertEqual(ticket.seed, gold.seed)  # the samples depend on the report, not on its place
        self.assertNotEqual(ticket.claim, gold.claim)

    def test_wire_round_trip(self):
        ticket = self.opening(self.place)
        self.assertEqual(OpenGoldAuditOpening.from_wire(ticket.to_wire()), ticket)
        self.assertNotIn("place", self.opening(None).to_wire())
        self.assertEqual(place_from_wire(place_wire(self.place)), self.place)

    def test_a_malformed_place_is_refused(self):
        block, _, path = self.place
        for place in ((block, 2, path), (block, 0, ()), (block, -1, path), ("zz", 0, path)):
            with self.assertRaises((OpenGoldAuditError, ValueError)):
                self.opening(place)


class Receipts(unittest.TestCase):
    def test_one_receipt_per_request_and_block(self):
        receipts = OpenReceipts()
        request = "22" * 32
        receipts.add(request, "01" * 40)
        receipts.add(request, "02" * 40, "ee" * 32)
        receipts.add("33" * 32, "03" * 40, "dd" * 32)
        first = receipts.collect()
        # The Gold of request 22 and the ticket of request 33: never two receipts of one request in a block.
        self.assertIn("01" * 40, first)
        self.assertIn("03" * 40, first)
        self.assertNotIn("02" * 40, first)
        receipts.settled(request)
        second = receipts.collect(skip={"dd" * 32})
        self.assertEqual(second, "02" * 40)
        receipts.settled("ee" * 32)
        self.assertEqual(receipts.collect(skip={"dd" * 32}), None)


if __name__ == "__main__":
    unittest.main()
