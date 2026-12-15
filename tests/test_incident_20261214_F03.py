"""H318. The draw changes to audited only at receipt inclusion (pgn_native.cpp:1213).
Two local answers and an assembled receipt are still *pending* on the remote peer.
"""
from threading import Lock
from incident_audits_dialogue import Dialogue, OpeningKind, f, report
from planned_work_gateway import PlannedWorkGateway


class RemoteHistory(Dialogue):
    def setUp(self):
        super().setUp()
        self.r = r = report(1009)
        self.core.include(r, 317)
        self.start([r], 318)
        self.assertEqual(self.transfer(OpeningKind, self.a, self.b), 1)
        self.script = r.claim(f.sign(r.owner, r.challenge(self.core.at(316))))
        self.gateway = gateway = object.__new__(PlannedWorkGateway)
        gateway.genesis, gateway.audit_queue, gateway.ticket_assignments = self.genesis, None, None
        gateway.archive_free_gold, gateway.early_audit_challenges = True, None
        gateway._ready_head, gateway._call = self.b._ready_head, self.rpc
        gateway.gold_settlement, gateway.open_audits = self.b.gold_settlement, self.b.open_audits
        gateway._coverage_refresh, gateway._coverage_cache = Lock(), None

    def rpc(self, method, args=None):
        tip, r = self.core, self.r
        if method == 'getpgncoverage':
            return None
        if method == 'getblock':
            h = next(i for i in range(1, tip.height+1) if tip.at(i) == args[0])
            return dict(hash=args[0], height=h, previousblockhash=tip.at(h-1),
                        tx=[dict(vout=[dict(scriptPubKey=dict(hex=self.script if h==317 else '6a0474657374'))])])
        if method == 'getpgngoldauditdraw':
            return dict(tip.call(method, args), claim_block=tip.at(317))
        if method == 'getpgnworkview':
            kind, offset, limit, key = args
            self.assertIsNone(key)
            leases, reports, audits = [], [], []
            if r.request in tip.settled:
                root = r.identity[::-1].hex()
                leases.append(dict(request=r.request, ticket_number="1009", miner_script=r.owner,
                                   report_root=root, state="audits_passed", settlement_height=320))
                reports.append(dict(request_id=r.request, report_root=root, miner_script=r.owner, gold=True))
                audits.append(dict(request_id=r.request, audited=True))
            return dict(schema="PGN_WORK_VIEW_V1", kind=kind, offset=offset, limit=limit,
                        reports=reports, audits=audits,
                        state=dict(genesis=self.genesis, bestblockhash=tip.head, height=tip.height,
                                   leases=leases, active_lease_count=len(leases), lease_offset=0))
        return tip.call(method, args)

    def check_page(self, included):
        view = self.gateway.work_view(dict(kind='tickets', offset=0, limit=100,
                                           head_hash=self.core.head))["view"]
        self.assertEqual(view["state"]["active_lease_count"], 1)
        row, = view["state"]["leases"]
        evidence, = view["reports"]
        audit, = view["audits"]
        self.assertEqual({row['request'], evidence['request_id'], audit['request_id']}, {self.r.request})
        self.assertEqual(row['report_root'], self.r.identity[::-1].hex())
        self.assertIs(audit['audited'], included)
        if included:
            self.assertEqual(row["settlement_height"], 320)
        else:
            self.assertEqual(row["source"], "chain_claim")

    def test_remote_claim_visible_until_receipt_block_takes_over(self):
        self.check_page(False)
        expected = {self.r.request}
        self.respond(self.b, f.AUDITOR, expected)
        self.respond(self.b, f.OTHER, expected)
        self.assertIsNotNone(self.qualify(self.b, expected))
        self.core.move(319)
        self.assertFalse(self.core.settled)
        self.check_page(False)
        self.core.settled.update(expected)
        self.core.move(320)
        self.check_page(True)
        # Negative control. At this tip the settled ledger is now the sole
        # source. A lagging ledger could produce a hole, but this test does
        # not prescribe a fictitious audited=True prior to receipt inclusion.
        head = self.b._head()
        self.assertEqual(self.gateway._chain_claims.pending(head), [])
        self.assertEqual(len(self.rpc("getpgnworkview", ["tickets", 0, 100, None])["reports"]), 1)
