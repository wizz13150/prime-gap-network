"""H318. One Core tip and two independent stores. Python Work views only."""
import unittest
from types import SimpleNamespace
from incident_audits_grants import Grants, exp, f, OpeningKind
from incident_audits_dialogue import subject
from planned_work_gateway import PlannedWorkGateway
from relay_reports import ReportKind, encode_report


def read(peer, r):
    # A Core exact lookup has no settled row and no outstanding *Gold* for this
    # non-winner. The local and relayed material must come from the real stores.
    def rpc(method, args):
        if method != 'getpgnworkview':
            return peer.rpc.call(method, args)
        kind, offset, limit, key = args
        return dict(schema="PGN_WORK_VIEW_V1", kind=kind, offset=offset, limit=limit,
                    request_id=key, reports=[], audits=[],
                    state=dict(genesis=peer.genesis, bestblockhash=peer.rpc.head, height=peer.rpc.height,
                               leases=[], active_lease_count=0, lease_offset=0))

    view = object.__new__(PlannedWorkGateway)
    view.genesis, view.audit_queue, view.ticket_assignments = peer.genesis, None, None
    view.archive_free_gold, view.early_audit_challenges = True, None
    view._ready_head, view._call = peer._ready_head, rpc
    view.gold_settlement, view.open_audits = peer.gold_settlement, peer.open_audits
    view._chain_claims = SimpleNamespace(pending=lambda head, exclude: [])
    result = view.work_view(dict(kind="tickets", offset=0, limit=1, request_id=r.request,
                                 head_hash=peer.rpc.head))
    return result['view']['state']['leases']


class SameTip(Grants):
    def setUp(self):
        super().setUp()
        a, b = self.gateway(f.OWNER), self.gateway(f.AUDITOR)
        b.planned_report = b.gold_settlement.stage_report
        relay = ReportKind(b, clock=lambda: exp.ISSUE)
        self.core.chain[316] = a.tip
        self.core.move(316)
        self.rows = []
        for n in (1019, 1009, 1005, 920, 1053):
            piece = exp.reservation(n-1, f.OWNER)
            row, payload = self.stage(a, piece)
            self.rows.append(row)
            self.assertFalse(read(self.b, row))
            raw = encode_report(a.genesis, payload)
            self.assertIs(relay.verify(raw), True)
            self.assertTrue(relay.deliver(raw)["report_staged"])
            self.assertIn(raw, relay.pieces())
        self.core.move(317)
        data = self.batch(self.a, self.rows, 317)
        self.send_batch(data, self.b)
        self.start(self.rows, 318)
        self.assertEqual(self.transfer(OpeningKind, self.a, self.b), len(self.rows))
        self.own = [read(self.a, r) for r in self.rows]
        self.remote = [read(self.b, r) for r in self.rows]
        self.assertTrue(all(len(x) == 1 for x in self.own))
        for r in self.rows:
            self.assertEqual(self.a.batches.report_place(r.request, r.owner, 318),
                             self.b.batches.report_place(r.request, r.owner, 318))

    @unittest.expectedFailure
    def test_defaut_ouvert_report_and_opening_present_but_views_differ(self):
        self.assertEqual(self.own, self.remote)

    def test_remote_audit_still_settles_the_five_reports(self):
        self.finish({subject(r, False) for r in self.rows})
