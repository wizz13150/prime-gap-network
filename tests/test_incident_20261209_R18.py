"""R18. First ticket after loading an issuer-free early report with no seed-audit salts."""
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch

import test_light_miner_door_client as door
from compact_audit_worker import CompactAuditHandoff
from gold_audit_proof import GoldReport
from light_ticket_cycle import LightTicketCycle


BETA71 = "1042aed3beff69a19b9aad347c404fb6a3ce7517b69df7f3a7ea67c1369254c5"


class IssuerFreeStart(unittest.TestCase):
    def test_retained_open_report_needs_no_seed_offer_and_first_ticket_is_signed(self):
        root = Path(self.enterContext(TemporaryDirectory()))
        # Keep the actual chain rules. Move only the test gateway's synthetic genesis and plan anchor.
        for fixture in (door, door.door_base):
            self.enterContext(patch.multiple(fixture, CHAIN=BETA71, ANCHOR=BETA71))
        node = door.Door(root, "peer")
        node.light_door = door.LightDoor(clock=lambda: door.NOW)
        door.add_self_reservation_kind(door.door_base.Relay(), node)
        self.enterContext(patch.object(door.light_work_client, "time", return_value=door.NOW))
        self.enterContext(patch.object(door.light_work_client, "HTTPSConnection", side_effect=AssertionError))
        client = door.LightWorkClient("https://door.invalid", BETA71, door.PIN)

        def exchange(endpoint, method, route, schema, payload):
            if route == "/v1/status":
                status = node.status()
                del status["work_issuer"], status["work_issuer_ready"]
                return status
            return {"/v1/self-reservation-offer": node.self_reservation_offer,
                    "/v1/self-reservation": node.self_reservation,
                    "/v1/planned-work": node.planned_work}[route](payload)

        client._exchange_at = exchange
        signer = lambda challenge: door.sign(door.MINER, challenge)
        cycle = LightTicketCycle(client, actor="light", actor_script=door.MINER, sign=signer, state=root)
        notes = []
        audit = CompactAuditHandoff(cycle, None, door.verify, notes.append)
        # Supply only what a retained autonomous report has. The historical seed path required salts.
        report = GoldReport(BETA71, door.lane_request(BETA71, BETA71, 7), 7, 0,
                            door.MINER, "44" * 32, "55" * 32)
        state = dict(ticket="c1" * 32, report_root="c2" * 32)
        planned = root / "member.json", state, report, {"inclusion": True}
        audit._inspect = lambda *a, **k: [planned]
        cycle._retained_report = lambda ticket, report_root: (None, {"computed": {"counts": [0] * 100}})
        with patch.object(audit, "_open_audit_slots", wraps=audit._open_audit_slots) as seed:
            self.assertEqual(audit._audit_candidates(door.HEAD, lambda: False), {})
        head, work = client.observe_planned_work(
            BETA71, door.MINER, 0, include_head=True, engine_contract=True, require_active_gold_plan=True,
            ticket_signer=signer, route_root=root / "report-outbox" / "work-request-rounds")
        self.assertEqual(head, door.HEAD)
        self.assertEqual(node.requests, ["status", "offer", "deposit", "planned-work"])
        piece = node.self_reservations.store.held(door.MINER, door.NOW)
        self.assertTrue(door.verify(door.MINER, piece.signature, piece.challenge()))
        self.assertEqual((work["assigned_ticket"], work["request_id"], work["ticket_hour_left"]),
                         (piece.lease_wire(), piece.request, 3600))
        self.assertEqual((seed.call_count, notes), (0, []))
