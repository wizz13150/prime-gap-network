"""A ticket without a Gold, audited in a block, is seen settled (AU, 11 Dec 2026).

Core keys the audit of such a ticket by its own TicketAuditSubject; the row names the ticket's request. The
gateway looked it up by the request alone, never saw it audited, and its miner kept the report pending and
computed its audit again (WIZZ: ticket 569, audited at block 71, computed again at block 77). The view below is
Core 1.0.22's answer for that ticket on chain 093328ec, read on a replay node.
"""
from pathlib import Path
import sys
import unittest

P = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(P / "src/engine/gold"), str(P / "src/protocol"), str(P / "src/engine/runtime_host")]

from compact_gold_batches import CompactGoldBatches  # noqa: E402
from light_gateway import CoreObservationError  # noqa: E402

HEAD = "aa" * 32
REQUEST = "d577b1e5dc6bc0dc90d386fbac98d9085ab0ff334ade7a37e587a25874e52720"
SUBJECT = "3d77264aa9063553b575e58946a98c6e4c55e0b74de2baeffb1dc70fed5bf1b5"
OWNER = "0014969da985619b46d1a600405e22012bb193548333"
BLOCK = "cf007010a07a313a0757d5a362a5436ae25012e55a8e2c927aba6a6a61567530"
ROOT = "428b01031ac94fc32db0adf10dab421c6a5b7eceddf5fd2bf1d6f80c9b9f632d"
DETAILS = "08d797a5d8a217796e6aed94b87ccfeb87e895516d28187514ad17589bbc7416"
ANCHOR = "54fdf29d94467177f285f0ba3e4d0147d83e64951d7292ca466a94a0d64a4c82"


def ticket_view(**changes):
    report = dict(request_id=SUBJECT, gold=False, ticket_request=REQUEST, report_root=ROOT, block=BLOCK, height=71,
                  commitment_block=BLOCK, commitment_height=71, challenge_anchor=ANCHOR, miner_script=OWNER,
                  state="audits_passed", scientific_accepted=True)
    audit = dict(request_id=SUBJECT, audited=True, report_kind="ticket", ticket_request=REQUEST,
                 certified_report=ROOT, certified_owner=OWNER, settlement_block=BLOCK, details_root=DETAILS)
    report.update(changes.pop("report", {}))
    audit.update(changes.pop("audit", {}))
    return dict(schema="PGN_WORK_VIEW_V1", kind="audits", request_id=REQUEST, state=dict(bestblockhash=HEAD),
                reports=[report], audits=[audit], **changes)


class Gateway:
    genesis = "093328ec9407c5dcc8ded42988d83b83e9bb20310c7bb9ede44045299e1ef0d5"

    def __init__(self, view):
        self.view = view

    def _call(self, method, params):
        assert method == "getpgnworkview" and params == ["audits", 0, 1, REQUEST], (method, params)
        return self.view


class TicketAuditConfirmed(unittest.TestCase):
    def batches(self, view):
        batches = CompactGoldBatches.__new__(CompactGoldBatches)  # only the Core lookup is under test
        batches.gateway = Gateway(view)
        return batches

    def test_audited_ticket_is_confirmed(self):
        confirmed = self.batches(ticket_view())._confirmed_report(HEAD, REQUEST, OWNER)
        self.assertEqual(dict(block=BLOCK, height=71, commitment_block=BLOCK, commitment_height=71, report_root=ROOT,
                              miner_script=OWNER, details_root=DETAILS, challenge_anchor=ANCHOR), confirmed)

    def test_ticket_not_yet_audited_stays_open(self):
        self.assertIsNone(self.batches(ticket_view(audit=dict(audited=False)))._confirmed_report(HEAD, REQUEST, OWNER))

    def test_row_of_another_ticket_is_refused(self):
        for view in (ticket_view(audit=dict(ticket_request="11" * 32)),
                     ticket_view(audit=dict(report_kind="gold")),
                     ticket_view(report=dict(ticket_request="11" * 32)),
                     ticket_view(report=dict(request_id="22" * 32))):
            with self.assertRaises(CoreObservationError):
                self.batches(view)._confirmed_report(HEAD, REQUEST, OWNER)

    def test_ticket_of_another_miner_or_unknown_owner_is_refused_as_before(self):
        rival = "0014e696de5af36e55e88c568f54afd710b7c95afb5e"
        for owner in (rival, None):
            with self.assertRaises(CoreObservationError):
                self.batches(ticket_view())._confirmed_report(HEAD, REQUEST, owner)
        view = ticket_view(audit=dict(certified_owner=rival), report=dict(miner_script=rival))
        with self.assertRaises(CoreObservationError):
            self.batches(view)._confirmed_report(HEAD, REQUEST, OWNER)

    def test_gold_report_is_read_as_before(self):
        view = ticket_view(audit=dict(request_id=REQUEST, report_kind="gold", ticket_request=None),
                           report=dict(request_id=REQUEST, gold=True, ticket_request=None))
        self.assertEqual(ROOT, self.batches(view)._confirmed_report(HEAD, REQUEST)["report_root"])


if __name__ == "__main__":
    unittest.main()
