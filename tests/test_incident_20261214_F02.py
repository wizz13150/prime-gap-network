"""H318 and H440. One simulated Core tip and two independent in-memory stores."""
from types import SimpleNamespace
from unittest.mock import patch

from incident_audits_grants import Grants, exp, f, OpeningKind
from incident_audits_dialogue import block, subject
from planned_work_gateway import PlannedWorkGateway
from relay_reports import ReportKind, encode_report
from relay_self_reservations import ReservationKind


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

    def test_report_and_verified_opening_give_both_nodes_the_same_rows(self):
        self.assertEqual(self.own, self.remote)
        for (lease,) in self.remote:
            self.assertTrue(lease["ticket_in_block"])
            self.assertEqual(lease["state"], "submitted_pending_audits")
            self.assertEqual((lease["issued_time"], lease["deadline_time"]), (exp.ISSUE, exp.ISSUE + exp.HOUR))

    def test_remote_audit_still_settles_the_five_reports(self):
        self.finish({subject(r, False) for r in self.rows})


class PeerPage(Grants):
    def setUp(self):
        super().setUp()
        self.origin = self.gateway(f.OWNER)
        self.observer = self.gateway(f.AUDITOR)
        self.core.chain[438] = self.origin.tip
        self.core.move(438)
        self.reports = [self.stage(self.origin, exp.reservation(n-1, f.OWNER, exp.ISSUE-900))[0]
                        for n in (1314, 1347, 1417, 1461)]
        self.core.move(439)
        self.batch_wire = self.batch(self.a, self.reports, 439)
        self.start(self.reports, 440)
        self.held = exp.reservation(1469, f.OWNER)
        self.now = exp.ISSUE
        self.enterContext(patch('planned_work_gateway.time', side_effect=lambda: self.now))
        for g in (self.origin, self.observer):
            g.tip = self.core.head
            g.window = [1469, 1313]
        self.pa = self.view(self.a, self.origin)
        self.pb = self.view(self.b, self.observer)

    def view(self, peer, g):
        def rpc(method, args):
            if method in ('getblockhash', 'getblock'):  # the signed hour of a settled ticket (16 Dec 2026)
                return {} if method == 'getblock' else f'{args[0]:064x}'
            self.assertEqual(method, 'getpgnworkview')
            kind, offset, limit, key = args
            tickets = [*range(295, 0, -1), 975, 1031, 1098, 1128, 1139]
            history = [] if key else [dict(request=f"{n:064x}", ticket_number=str(n),
                                           state="audits_passed", settlement_height=300)
                                       for n in tickets[offset:offset+limit]]
            state = dict(genesis=peer.genesis, bestblockhash=self.core.head, height=self.core.height,
                         leases=history, active_lease_count=0 if key else 300, lease_offset=offset,
                         range_origin="100", ticket_width="10", range_limit="100000")
            return dict(schema="PGN_WORK_VIEW_V1", kind=kind, offset=offset, limit=limit,
                        request_id=key, reports=[], audits=[], state=state)

        v = object.__new__(PlannedWorkGateway)
        v.genesis, v.audit_queue, v.archive_free_gold = peer.genesis, None, True
        v._ready_head, v._call = peer._ready_head, rpc
        v.ticket_assignments, v.self_reservations = g.ticket_assignments, g.service
        v.gold_settlement, v.open_audits = peer.gold_settlement, peer.open_audits
        v._chain_claims = SimpleNamespace(pending=lambda head, exclude: [])
        v._scientific_coverage_at = v._next_unissued_tickets = lambda head: None
        return v

    def page(self, v, offset=0, **extra):
        query = dict(kind="tickets", offset=offset, limit=1 if extra else 100,
                     head_hash=self.core.head, **extra)
        return v.work_view(query)["view"]["state"]["leases"]

    def relay_lease(self, g, piece):
        relay = ReservationKind(g.service)
        raw = relay.encode(piece)
        self.assertIs(relay.verify(raw), True)
        relay.deliver(raw)

    def test_three_pages_converge_only_after_verified_evidence(self):
        self.relay_lease(self.origin, self.held)
        before = self.page(self.pb)
        self.assertEqual(before[0]["state"], "audits_passed")
        self.assertEqual(self.page(self.pa)[5:], before[:-5])
        self.assertEqual(self.transfer(OpeningKind, self.a, self.b), 4)
        self.relay_lease(self.observer, self.held)
        self.enterContext(patch.object(self.observer.gold_settlement, 'release_expired_self_reports',
                                       side_effect=AssertionError("The page must not retire a report")))
        # Receipt by a particular gateway is a local observation, not the signed
        # issue time. The observer got the opening without the original upload.
        for offset in (0, 100, 200, 300):
            owner_page = self.page(self.pa, offset)
            for row in owner_page:
                if row.get("ticket_in_block"):
                    self.assertGreater(row.pop("reported_time"), 0)
                    self.assertIsNone(row.pop("report_deadline_time"))
            self.assertEqual(owner_page, self.page(self.pb, offset))
        self.assertEqual([r["ticket_number"] for r in self.page(self.pb, 300)],
                         ["975", "1031", "1098", "1128", "1139"])
        held, *placed = self.page(self.pb)[:5]
        self.assertEqual((held["state"], held["ticket_number"], held["issued_time"]),
                         ("assigned", "1470", exp.ISSUE))
        self.assertEqual(self.page(self.pb, request_id=self.held.request)[0]["issued_time"], exp.ISSUE)
        self.assertEqual({int(p["ticket_number"]) for p in placed}, {1314, 1347, 1417, 1461})
        for item in placed:
            self.assertTrue(item["ticket_in_block"])
            self.assertEqual((item["issued_time"], item["deadline_time"]),
                             (exp.ISSUE-900, exp.ISSUE-900+exp.HOUR))
            self.assertEqual(self.page(self.pb, request_id=item["audit_request"]), [item])
        self.now += exp.HOUR
        self.assertEqual(self.page(self.pb, request_id=self.held.request), [])
        self.assertEqual(self.page(self.pb)[:4], placed)

    def test_placed_batch_alone_ends_searching_without_inventing_an_opening(self):
        piece = exp.reservation(1313, f.OWNER)
        self.relay_lease(self.observer, piece)
        self.assertEqual(self.page(self.pb)[0]["state"], "assigned")
        self.send_batch(self.batch_wire, self.b)
        self.assertEqual(self.page(self.pb, request_id=piece.request), [])

    def test_competing_reservation_does_not_replace_the_winner_or_supply_its_hour(self):
        for g in (self.origin, self.observer):
            self.relay_lease(g, self.held)
            earlier = exp.reservation(1469, f.OTHER, exp.ISSUE - 1)
            self.relay_lease(g, earlier)
        for gateway in (self.pa, self.pb):
            row, = self.page(gateway, request_id=self.held.request)
            self.assertEqual((row["miner_script"], row["issued_time"], row["deadline_time"]),
                             (earlier.owner, earlier.issued, earlier.deadline))

    def test_a_draw_without_a_verified_place_cannot_create_a_row(self):
        self.core.roots[self.core.at(439)] = 'ff' * 32
        self.assertEqual(self.transfer(OpeningKind, self.a, self.b), 4)
        self.assertEqual(self.page(self.pb)[0]["state"], "audits_passed")

    def test_next_head_requires_fresh_draw_and_excludes_settled_or_rebased(self):
        self.assertEqual(self.transfer(OpeningKind, self.a, self.b), 4)
        self.core.move(441)
        self.assertEqual(self.page(self.pb)[0]["state"], "audits_passed")
        self.core.settled.add(subject(self.reports[0], False))
        self.b.open_audits.step()
        self.assertEqual({row.get("ticket_request") for row in self.page(self.pb)[:3]},
                         {r.request for r in self.reports[1:]})
        self.assertEqual(self.page(self.pb)[3]["state"], "audits_passed")
        self.assertEqual(self.page(self.pb, request_id=self.reports[0].request), [])
        self.core.chain[440] = block(440, "other")
        self.core.move(442)
        self.b.open_audits.step()
        self.assertEqual(self.page(self.pb)[0]["state"], "audits_passed")
