"""A refusal, a dead issuer or a broken gateway delays a Light Miner; it never ends it.

Run against another copy of the engine: PGN_GOLD_SOURCE=<folder> python test_light_miner_keeps_going.py
"""
import json
import os
from pathlib import Path
import sys
import tempfile
from threading import Event
import unittest
from unittest import mock

SOURCE = Path(os.environ.get("PGN_GOLD_SOURCE") or Path(__file__).resolve().parents[1] / "src/engine/gold")
sys.path[:0] = [str(SOURCE), str(SOURCE.parents[1] / "protocol"), str(SOURCE.parent / "runtime_host")]
for extra in os.environ.get("PGN_GOLD_EXTRA", "").split(os.pathsep):
    if extra:
        sys.path.append(extra)

import light_ticket_cycle as cycle  # noqa: E402
import light_work_client as client  # noqa: E402

GENESIS = client.PRIVATE_FRESH_GOLD_GENESIS
ANCHOR, HEAD, EPOCH = GENESIS, "a" * 64, "b" * 64
ACTOR = "5120" + "1" * 64
ISSUERS = sorted("5120" + digit * 64 for digit in "234")
GATEWAYS = {issuer: (f"node{index}.example", 443, f"{index}" * 64) for index, issuer in enumerate(ISSUERS)}


class Clock:
    """Minutes pass without waiting."""

    def __init__(self):
        self.now = 1000.0

    def __call__(self):
        return self.now

    def forward(self, seconds):
        self.now += seconds


class RoutedTickets(unittest.TestCase):
    """The journal sends one ticket to one issuer; the others answer normally."""

    def setUp(self):
        self.folder = tempfile.TemporaryDirectory()
        self.addCleanup(self.folder.cleanup)
        self.root = Path(self.folder.name)
        self.clock = Clock()
        patched = mock.patch("time.monotonic", self.clock)
        patched.start()
        self.addCleanup(patched.stop)
        self.client = client.LightWorkClient("https://node0.example", GENESIS, "0" * 64)
        self.client._gateways = tuple(GATEWAYS.values())
        self.broken = {}
        self.unreachable = set()
        self.asked = []

        def status(*, gateway=None, prefer_native_work=True):
            issuer = next(key for key, value in GATEWAYS.items() if value == (gateway or GATEWAYS[ISSUERS[0]]))
            if issuer in self.unreachable:
                raise client.WorkServiceUnavailable("Work-service connection failed")
            return {"ready": True, "head_hash": HEAD, "head_height": 5, "ticket_plan": {"anchor": ANCHOR},
                    "early_gold_audits": True, "work_issuer_ready": True, "work_issuer": issuer,
                    "work_epoch": {"identity": EPOCH, "width": 100, "issuers": ISSUERS}}

        def observation(*, gateway=None, prefer_native_work=True):
            for endpoint in GATEWAYS.values():
                try:
                    return status(gateway=endpoint), endpoint
                except client.WorkServiceUnavailable:
                    pass
            raise client.WorkServiceUnavailable("Work-service connection failed")

        def planned_work(anchor, actor, number, head, *, gateway=None, **ignored):
            issuer = next(key for key, value in GATEWAYS.items() if value == gateway)
            self.asked.append(issuer)
            if issuer in self.broken:
                raise self.broken[issuer]()
            return {"ticket": number, "issuer": issuer}

        self.client.status = status
        self.client._status_observation = observation
        self.client.planned_work = planned_work

    def ask(self):
        return self.client.observe_planned_work(
            ANCHOR, ACTOR, 201, include_head=True, require_active_gold_plan=True,
            ticket_signer=lambda challenge: "signature", route_root=self.root)[1]

    def saved_issuer(self):
        return json.loads((self.root / EPOCH / "201.json").read_bytes())["issuer"]

    def keep_asking(self, minutes):
        """What the mining loop does: one attempt a minute, only for the errors it knows how to wait for."""
        for _ in range(int(minutes)):
            try:
                return self.ask()
            except client.WorkServiceUnavailable:
                self.clock.forward(60)
        return None

    def test_issuer_that_answers_503(self):
        first = self.ask()["issuer"]
        self.broken[first] = lambda: client._RetryableWorkResponse("Work service returned HTTP 503", http_status=503)
        quote = self.keep_asking(8)
        self.assertIsNotNone(quote, "the miner waits for ever on the issuer that refuses it")
        self.assertNotEqual(quote["issuer"], first)
        self.assertEqual(self.saved_issuer(), quote["issuer"])

    def test_short_503_keeps_the_ticket(self):
        first = self.ask()["issuer"]
        self.broken[first] = lambda: client._RetryableWorkResponse("Work service returned HTTP 503", http_status=503)
        self.assertIsNone(self.keep_asking(2))
        del self.broken[first]
        self.assertEqual(self.ask()["issuer"], first)

    def test_issuer_that_left_the_network(self):
        first = self.ask()["issuer"]
        self.unreachable.add(first)
        self.assertIsNone(self.keep_asking(8), "a restarting issuer loses the ticket in progress")
        quote = self.keep_asking(8)
        self.assertIsNotNone(quote, "the miner waits for ever on the issuer that left")
        self.assertNotEqual(quote["issuer"], first)

    def test_no_other_issuer(self):
        first = self.ask()["issuer"]
        self.unreachable.update(ISSUERS)
        self.assertIsNone(self.keep_asking(30))
        self.unreachable.clear()
        self.assertEqual(self.ask()["issuer"], first, "a network outage abandoned the saved ticket")

    def test_refusal_is_waited_for(self):
        first = self.ask()["issuer"]
        self.broken[first] = lambda: client.WorkConnectionError("Work service returned HTTP 400 (invalid_scope)").at(
            GATEWAYS[first], "/v1/planned-work", 400)
        quote = self.keep_asking(8)
        self.assertNotEqual(quote["issuer"], first)

    def test_meaningful_answers_are_unchanged(self):
        first = self.ask()["issuer"]
        for kind in (client.WorkNotAssigned, client.WorkRoundAlreadyAudited, client.WorkPlanChanged):
            self.broken[first] = lambda: kind("as before")
            with self.assertRaises(kind):
                self.ask()


class BrokenGateway(unittest.TestCase):
    def test_next_gateway_is_tried(self):
        work = client.LightWorkClient("https://node0.example", GENESIS, "0" * 64,
                                      fallbacks=(("https://node1.example", "1" * 64),))

        def exchange(endpoint, method, route, schema, payload):
            if endpoint[0] == "node0.example":
                raise client.WorkConnectionError("Work service returned HTTP 500").at(endpoint, route, 500)
            return {"ready": True, "from": endpoint[0]}

        work._exchange_at = exchange
        answer, gateway = work._exchange_with_gateway("GET", "/v1/status", "PGN_LIGHT_STATUS_V1")
        self.assertEqual((answer["from"], gateway[0]), ("node1.example", "node1.example"))

    def test_only_gateway_is_waited_for(self):
        work = client.LightWorkClient("https://node0.example", GENESIS, "0" * 64)

        def exchange(endpoint, method, route, schema, payload):
            raise client.WorkConnectionError("Work service returned HTTP 500").at(endpoint, route, 500)

        work._exchange_at = exchange
        with self.assertRaises(client.WorkServiceUnavailable) as raised:
            work._exchange_with_gateway("GET", "/v1/status", "PGN_LIGHT_STATUS_V1")
        self.assertEqual(raised.exception.http_status, 500)
        with self.assertRaises(client.WorkConnectionError):
            work._exchange_with_gateway("POST", "/v1/planned-report", "X", {})


class MiningLoop(unittest.TestCase):
    def prepare(self, folder, work):
        miner = cycle.LightTicketCycle(work, actor="actor", actor_script=ACTOR, sign=None, state=Path(folder))
        miner.messages = []
        miner.on_unassigned = lambda reason: miner.messages.append(f"Waiting for a Gold ticket · {reason}")
        miner.on_publication_wait = miner.messages.append
        return miner

    def test_wait_names_its_reason_once(self):
        with tempfile.TemporaryDirectory() as folder:
            work = mock.Mock(genesis=GENESIS)
            calls = []

            def status():
                calls.append(1)
                raise client.WorkServiceUnavailable("Work service returned HTTP 503", http_status=503)

            work.status = status
            miner = self.prepare(folder, work)
            with mock.patch.object(cycle, "_wait_to_retry", lambda seconds, stopping: True):
                miner._stream_gold_plans(ANCHOR, 0, None, lambda: len(calls) >= 8, audit_handoff=None,
                                         publish_report=None, observe_plan=None, submit_audit=None)
            self.assertEqual(miner.messages, ["Waiting for a Gold ticket · HTTP 503"])

    def test_wait_for_a_ticket_stays_short(self):
        with tempfile.TemporaryDirectory() as folder:
            work = mock.Mock(genesis=GENESIS)
            waits = []

            def status():
                raise client.WorkServiceUnavailable("Work service returned HTTP 503", http_status=503)

            work.status = status
            miner = self.prepare(folder, work)
            with mock.patch.object(cycle, "_wait_to_retry", lambda seconds, stopping: waits.append(seconds)):
                miner._stream_gold_plans(ANCHOR, 0, None, lambda: len(waits) >= 12, audit_handoff=None,
                                         publish_report=None, observe_plan=None, submit_audit=None)
            self.assertEqual(waits[:4], [1.0, 2.0, 4.0, 8.0])
            self.assertLessEqual(max(waits), 15.0)

    def publish(self, error, forgive_after=None, given_out_after=None):
        """Mine two tickets while the first report meets an error. Returns the state of the miner."""
        with tempfile.TemporaryDirectory() as folder:
            clock = Clock()
            work = mock.Mock(genesis=GENESIS)
            miner = self.prepare(folder, work)
            attempts, rounds, done = [], [], Event()

            def observe(anchor, script, number, **ignored):
                if number == 0 and given_out_after is not None and len(attempts) >= given_out_after:
                    return HEAD, {"ticket": "f" * 64, "number": number}
                return HEAD, {"ticket": f"{number}" * 64, "number": number}

            def compute(assignment, run_job, *ignored):
                rounds.append(assignment["number"])
                return assignment, "root"

            def publish(anchor, number, assignment, root, announce):
                attempts.append(number)
                clock.forward(90)
                if number == 0 and (forgive_after is None or len(attempts) <= forgive_after):
                    raise error
                if number == 1:
                    done.set()

            work.observe_planned_work = observe
            work.status = lambda: {"ready": True, "ticket_plan": {"anchor": ANCHOR}, "head_hash": HEAD}
            miner.compute_planned = compute
            miner._planned_report_path = lambda ticket: mock.Mock(is_file=lambda: True)
            failure = None
            with mock.patch.object(cycle, "monotonic", clock), mock.patch.object(cycle, "uniform", lambda a, b: 0.001):
                try:
                    miner.stream_planned(ANCHOR, 0, None, done.is_set, publish_report=publish, follow_gold_plan=True, round_limit=2)
                except Exception as caught:  # noqa: BLE001
                    failure = caught
            cursor = Path(miner.outbox.root) / "planned-work-cursor.json"
            return failure, rounds, attempts, json.loads(cursor.read_bytes())["round"] if cursor.is_file() else 0, miner.messages

    def test_refused_report_does_not_end_mining(self):
        for error in (client.WorkConnectionError("Work service returned HTTP 400"), OSError(28, "No space left"), ValueError("proof")):
            failure, rounds, attempts, cursor, messages = self.publish(error, forgive_after=3)
            self.assertIsNone(failure, f"{error!r} ended the miner")
            self.assertEqual((attempts[:4], cursor), ([0, 0, 0, 0], 2))
            self.assertEqual(messages, ["Gold report retained. Waiting to retry publication."])

    def test_report_refused_for_an_hour_lets_the_next_one_pass(self):
        for error in (client.WorkServiceUnavailable("down"), client.WorkConfirmedReportMismatch("settled by another miner")):
            failure, rounds, attempts, cursor, messages = self.publish(error)
            self.assertIsNone(failure)
            self.assertEqual((attempts[-1], cursor), (1, 2))
            self.assertGreaterEqual(attempts.count(0) * 90, 3600)
            self.assertEqual(messages[-1], "A report could not be delivered. Mining continues with the next ticket.")

    def test_report_whose_ticket_was_given_out_again_is_left_at_once(self):
        # 7 December: the issuer of the ticket stopped at an old block; the network gave the round a new
        # ticket, and the old report held the GPU for 18 minutes until the miner was restarted by hand.
        failure, rounds, attempts, cursor, messages = self.publish(client.WorkServiceUnavailable("issuer stopped"),
                                                                   given_out_after=3)
        self.assertIsInstance(failure, client.WorkPlanChanged)
        self.assertLess(attempts.count(0) * 90, 600)
        self.assertEqual(cursor, 0)  # the round starts again with its new ticket

    def test_report_whose_range_core_refuses_is_left_at_once(self):
        # 16 December, WIZZ: the Gold of ticket 96 made block 13 and closed its range. After a restart the
        # miner offered the ticket's report with its reservation, Core refused it ("Self reservation
        # rejected", HTTP 503) and the miner retried until hour E: no ticket from 22:58 to 23:41.
        refused = client._RetryableWorkResponse("Work service returned HTTP 503", http_status=503)
        refused.self_reservation_refused = True
        failure, rounds, attempts, cursor, messages = self.publish(refused)
        self.assertIsNone(failure)
        self.assertEqual((attempts, cursor), ([0, 1], 2))
        self.assertEqual(messages, ["A report could not be delivered. Mining continues with the next ticket."])

    def test_other_503_still_waits_for_the_report(self):
        plain = client._RetryableWorkResponse("Work service returned HTTP 503", http_status=503)
        failure, rounds, attempts, cursor, messages = self.publish(plain, forgive_after=3)
        self.assertIsNone(failure)
        self.assertEqual((attempts[:4], cursor), ([0, 0, 0, 0], 2))


class RetainedTicketClosedByAGold(unittest.TestCase):
    """17 December, WIZZ: Horizon was restarted while ticket 26 was published. Its Gold had made block 14 and
    closed range 25; at the restart the miner replayed the retained ticket, Core refused its reservation
    ("Self reservation rejected", HTTP 503) and the miner waited for a ticket until hour E."""

    def test_the_round_ends_and_the_next_one_starts(self):
        import self_reservations as reservations
        genesis = "1b003fb550073a25d2f0ad9d7d4c372097be09f91073b7486c51d917d7b2c4f3"
        with tempfile.TemporaryDirectory() as folder:
            work = mock.Mock(genesis=genesis, door_dialogue=False)
            miner = cycle.LightTicketCycle(work, actor="actor", actor_script=ACTOR, sign=None, state=Path(folder))
            piece = dict(genesis=genesis, owner=ACTOR, range="25",
                         request=reservations.lane_request(genesis, genesis, 25).hex()
                         if isinstance(reservations.lane_request(genesis, genesis, 25), bytes)
                         else reservations.lane_request(genesis, genesis, 25),
                         deadline=int(cycle.time()) + 1800, generation="ab" * 16, signature="AAAA")
            lane = {"genesis": genesis, "anchor": genesis, "actor": ACTOR}
            rounds = Path(miner.outbox.root) / "work-request-rounds"
            rounds.mkdir(parents=True)
            (rounds / "self-7.json").write_text(json.dumps({"lane": lane, "round": 7, "reservation": piece}))
            (Path(miner.outbox.root) / "planned-work-cursor.json").write_text(json.dumps({**lane, "round": 7}))
            miner._planned_report_path = lambda ticket: mock.Mock(is_file=lambda: True)
            sent = []

            def observe(anchor, script, number, **options):
                sent.append((number, "assigned_ticket" in options))
                refused = client._RetryableWorkResponse("Work service returned HTTP 503", http_status=503)
                refused.self_reservation_refused = True
                raise refused

            work.observe_planned_work = observe
            miner.stream_planned(genesis, 0, None, lambda: False, follow_gold_plan=True)
            cursor = json.loads((Path(miner.outbox.root) / "planned-work-cursor.json").read_text())
            self.assertEqual(sent, [(7, True)])
            self.assertEqual(cursor["round"], 8)
            self.assertFalse((rounds / "self-7.json").exists())


if __name__ == "__main__":
    unittest.main(verbosity=1)
