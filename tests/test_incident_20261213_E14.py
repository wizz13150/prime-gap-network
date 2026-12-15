"""At cold start, dispatch a placed batch immediately on relay.start()."""
from unittest.mock import Mock, patch
from incident_audits_dialogue import Dialogue, OpenAuditService, PlacedBatchKind, f, report, subject
import audit_payments
import gold_gateway_server as gs
from work_relay import piece_id


class FirstOffer(Dialogue):
    def test_first_native_placement_reaches_owner_before_any_periodic_poll(self):
        r = report(220)
        self.core.move(77)
        data = self.batch(self.b, [r], 76)
        server = object.__new__(gs.GoldGatewayServer)
        server.gateway, server.neighbour_relay = self.a, True
        self.a.planned_report = self.a.planned_gold_work = Mock()
        self.a.ticket_assignments = Mock()
        self.a.open_audit_options = dict(identity=r.owner, handoff=True, challenger=f.FakeChallenger())
        self.a.relay_active_work = lambda: None
        name = PlacedBatchKind.name

        def immediate(relay):
            self.assertIs(relay.verify(name, data), True)
            relay.on_piece(piece_id(name, data).hex(), name, data)
            self.assertEqual(relay.stats[name+"_in"], 1)

        def after_start(*args):
            self.assertIsNotNone(self.a.batches.report_place(r.request, r.owner, 77))
            self.start([r], 77)
            self.finish({subject(r, False)}, peer=self.a)

        with patch.object(gs, 'Thread'), patch.object(gs.ReplyRouter, 'start'), \
                patch.object(gs.ReplyRouter, 'stop'), patch.object(gs.NeighbourRelay, 'stop'), \
                patch.object(gs.NeighbourRelay, 'start', immediate), patch.object(OpenAuditService, 'start'), \
                patch.object(audit_payments, 'AuditPayments'), \
                patch.object(gs._PooledTlsServer, 'serve_forever', side_effect=after_start):
            server.serve_forever()
