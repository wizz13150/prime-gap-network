"""A Full Node restarting with a sealed report may replay only its own live piece."""
from base64 import b64encode
import json
from pathlib import Path
from socket import socket
from tempfile import TemporaryDirectory
from types import SimpleNamespace
import unittest
from unittest.mock import Mock, patch

from test_self_reservations import COLOUR_GENESIS as CHAIN, OWNER_ONE
from light_ticket_cycle import LightTicketCycle
from light_work_client import LightWorkClient, WorkClockDiffers, WorkServiceUnavailable, _WorkTransportUnavailable
from self_reservations import HOUR, SelfReservation, lane_request

CLOSED = _WorkTransportUnavailable("closed", request_started=False)


SWITCH = 1797868800


class AskedNode(Exception):
    pass


class Restart(unittest.TestCase):
    def setUp(self):
        directory = TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.node = SimpleNamespace(genesis=CHAIN, worker=0, door_dialogue=False,
                                    observe_planned_work=Mock(side_effect=AskedNode))
        self.cycle = LightTicketCycle(self.node, actor="miner", actor_script=OWNER_ONE,
                                      sign=None, state=Path(directory.name))
        self.pointer = self.cycle._work_route_root / "self-0.json"
        self.pointer.parent.mkdir(parents=True)
        self.identity = dict(genesis=CHAIN, anchor=CHAIN, actor=OWNER_ONE)
        self.saved = {}

    def seal(self, issued, generation="40"):
        piece = SelfReservation(CHAIN, OWNER_ONE, 42, lane_request(CHAIN, CHAIN, 42), issued + HOUR,
                                generation * 16, b64encode(bytes(65)).decode())
        self.pointer.write_text(json.dumps(dict(lane=self.identity, round=0, reservation=piece.wire())))
        root = self.cycle.outbox.root
        for path in (self.cycle._planned_report_path(piece.ticket_hex()), root / "compact-audits" / "pending.json",
                     root / "gold-followups" / "proof.json"):
            path.parent.mkdir(parents=True, exist_ok=True)
            self.saved[path] = path.name.encode()
            path.write_bytes(self.saved[path])
        return piece

    def start(self, now):
        self.node.observe_planned_work.reset_mock()
        with patch("light_ticket_cycle.time", return_value=now), self.assertRaises(AskedNode):
            self.cycle.stream_planned(CHAIN, 0, None, lambda: False, follow_gold_plan=True, round_limit=1)
        self.node.observe_planned_work.assert_called_once()
        self.assertEqual(self.saved, {p: p.read_bytes() for p in self.saved})
        return self.node.observe_planned_work.call_args.kwargs.get("assigned_ticket")

    def test_expired_across_activation_after_two_or_three_hours_off(self):
        self.seal(SWITCH - 300, "01")
        for elapsed in (HOUR, 2 * HOUR, 3 * HOUR):
            with self.subTest(elapsed=elapsed):
                self.assertIsNone(self.start(SWITCH - 300 + elapsed))

    def test_live_pre_switch_piece_still_belongs_to_card_zero(self):
        piece = self.seal(SWITCH - 300, "01")
        self.assertEqual(piece.lease_wire(), self.start(SWITCH + 10))
        self.node.worker = 1
        self.assertIsNone(self.start(SWITCH + 10))

    def test_live_post_switch_piece_only_replayed_on_its_card(self):
        piece = self.seal(SWITCH, "01")
        self.assertIsNone(self.start(SWITCH + 10))
        self.node.worker = 1
        self.assertEqual(piece.lease_wire(), self.start(SWITCH + 10))

    def test_invalid_replay_hint_never_stops_the_draw(self):
        piece = self.seal(SWITCH)
        hint = dict(lane=self.identity, round=0)
        for raw in (b"{", b"[]", b"[" * 1500, json.dumps(hint).encode(),
                    json.dumps(dict(hint, reservation={})).encode(),
                    json.dumps(dict(hint, reservation=dict(piece.wire(), signature="!"))).encode()):
            with self.subTest(size=len(raw)):
                self.pointer.write_bytes(raw)
                self.assertIsNone(self.start(SWITCH + 60))

    def test_future_signed_hour_still_stops_the_draw(self):
        self.seal(SWITCH + 300)
        with patch("light_ticket_cycle.time", return_value=SWITCH), self.assertRaisesRegex(
                WorkServiceUnavailable, "Local clock"):
            self.cycle.stream_planned(CHAIN, 0, None, lambda: False, follow_gold_plan=True, round_limit=1)
        self.node.observe_planned_work.assert_not_called()
        self.assertEqual(self.saved, {p: p.read_bytes() for p in self.saved})


class FailureMessages(unittest.TestCase):
    def setUp(self):
        import desktop_light_worker as desktop
        self.desktop = desktop
        directory = TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.state = Path(directory.name)
        (self.state / "supervisor").mkdir()

    def test_user_sees_the_cause_not_the_type_or_private_details(self):
        cases = [
            ("Local clock precedes the retained ticket's signed hour", "Check this computer's clock"),
            ("Expected the retained ticket for publication", "Saved ticket not confirmed"),
            ("The Gold network is synchronizing", "Node is syncing"),
            ("Work-service public-key pin differs", "Gateway identity changed"),
            ("The signed Gold ticket lease expired before calculation", "Ticket expired"),
            ("Work-service connection ended during the response", "Incomplete reply"),
            ("Work-service connection failed", "Gateway not reachable"),
            ("private-test /home/someone/private", "Work request failed"),
        ]
        for message, expected in cases:
            with self.subTest(case=expected), patch.object(self.desktop, "status") as notify:
                error = WorkServiceUnavailable(message)
                self.desktop.record_worker_failure(self.state, error)
                text = notify.call_args.args[0]
                self.assertIn(expected, text)
                self.assertNotIn("WorkServiceUnavailable", text)
                self.assertNotIn("private", text)
                self.assertNotIn("someone", text)
                detail = (self.state / "supervisor" / "last-worker-failure.json").read_text()
                self.assertEqual(json.loads(detail)["type"], "WorkServiceUnavailable")
                self.assertNotIn("someone", detail)

    def test_http_and_changed_head_are_not_an_unreachable_node(self):
        for error, expected in [(WorkServiceUnavailable("test", http_status=503), "HTTP 503"),
                                (self.desktop.WorkHeadChanged("test"), "New block"),
                                (WorkClockDiffers("private"), "Check this computer's clock"),
                                (WorkServiceUnavailable("Work-service connection failed").at(
                                    ("private.invalid", 8443, None), "/v1/status", 200), "Incomplete reply")]:
            with self.subTest(reason=expected), patch.object(self.desktop, "status") as notify:
                self.desktop.record_worker_failure(self.state, error)
                text = notify.call_args.args[0]
                self.assertIn(expected, text)
                self.assertNotIn("private", text)
                self.assertNotIn("not reachable", text)

    def test_network_wait_preserves_cause_and_still_retries(self):
        client, stop = Mock(longest_wait=Mock(return_value=30.0)), Mock()
        stop.is_set.return_value = False
        client.status.side_effect = [WorkServiceUnavailable("The pinned gateways are synchronizing"),
                                     WorkServiceUnavailable("Work-service connection failed"),
                                     WorkServiceUnavailable("test", http_status=503), {"ready": True}]
        with patch.object(self.desktop, "status") as notify:
            self.assertEqual(self.desktop.wait_for_work_network(client, stop), {"ready": True})
        messages = [c.args[0] for c in notify.call_args_list]
        self.assertIn("Node is syncing", messages[0])
        self.assertIn("Gateway not reachable", messages[1])
        self.assertIn("HTTP 503", messages[2])
        self.assertTrue(all("retrying automatically" in m for m in messages))
        self.assertEqual(stop.wait.call_count, 3)

    def waits(self, client, answers):
        stop, waited = Mock(), []
        stop.is_set.return_value = False
        stop.wait.side_effect = waited.append
        asks = iter([client.status] * answers + [lambda: {"ready": True}])
        with patch.object(client, "status", side_effect=lambda: next(asks)()), \
                patch.object(self.desktop, "status"), patch.object(self.desktop, "uniform", return_value=1.0):
            self.assertEqual(self.desktop.wait_for_work_network(client, stop), {"ready": True})
        return waited

    LONGER = [1.0, 2.0, 4.0, 8.0, 16.0, 30.0, 30.0]
    HERE, FAR = "https://127.0.0.1:1", "https://node.example"

    def node(self, origin, answers, **options):
        """A client whose gateways answer by `answers`: {host: ready or an error}; no network at all."""
        client = LightWorkClient(origin, CHAIN, "0" * 64, timeout=1, **options)

        def answer(endpoint, *_):
            value = answers[endpoint[0]]
            if isinstance(value, Exception):
                raise value
            return {"schema": "PGN_LIGHT_STATUS_V1", "genesis": CHAIN, "head_hash": "1" * 64, "head_height": 5, "ready": value}

        client._exchange_once = answer
        return client

    def test_a_gateway_that_starts_on_this_computer_is_seen_at_once(self):
        with socket() as unused:
            unused.bind(("127.0.0.1", 0))
            here = f"https://127.0.0.1:{unused.getsockname()[1]}"
        light = LightWorkClient(here, CHAIN, "0" * 64, timeout=1)
        self.assertEqual(self.waits(light, 6), [1.0] * 6)

    def test_this_computers_own_node_is_asked_each_second_while_it_finds_its_peers(self):
        for answer in (False, CLOSED, WorkServiceUnavailable("busy", http_status=503)):
            with self.subTest(answer=answer):
                own = self.node(self.HERE, {"127.0.0.1": answer}, owned_work=True)
                self.assertEqual(self.waits(own, 5), [1.0] * 5)

    def test_a_node_that_serves_others_is_asked_ever_less_often(self):
        busy = WorkServiceUnavailable("busy", http_status=503)
        boot = dict(origin="https://door.example", pin="0" * 64, fallbacks=[], ca=None)
        for name, client in {
                "a node far away": self.node(self.FAR, {"node.example": busy}),
                "a node far away, closed": self.node(self.FAR, {"node.example": CLOSED}),
                "the relay of this computer passes the question on": self.node(self.HERE, {"127.0.0.1": busy}),
                "its relay is closed, the other gateway is far away": self.node(
                    self.HERE, {"127.0.0.1": CLOSED, "node.example": CLOSED}, fallbacks=[(self.FAR, "0" * 64)]),
                "its own node still reads the chain, the door is asked": self.node(
                    self.HERE, {"127.0.0.1": False, "door.example": False}, owned_work=True, verified_bootstrap=boot),
                "its own node is closed, the door too": self.node(
                    self.HERE, {"127.0.0.1": CLOSED, "door.example": CLOSED}, owned_work=True, verified_bootstrap=boot),
        }.items():
            with self.subTest(name):
                self.assertEqual(self.waits(client, 7), self.LONGER)

    def test_the_wait_is_short_again_once_only_this_computer_is_asked(self):
        answers = {"127.0.0.1": WorkServiceUnavailable("busy", http_status=503)}
        light = self.node(self.HERE, answers)
        self.waits(light, 7)
        answers["127.0.0.1"] = CLOSED
        self.assertEqual(self.waits(light, 3), [1.0] * 3)


if __name__ == "__main__":
    unittest.main()
