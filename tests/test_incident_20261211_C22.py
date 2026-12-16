"""C22 — Ne pas abandonner un candidat à cause de la réponse d'un pair en retard."""
import json
from time import perf_counter
import unittest
from unittest.mock import Mock, patch

import test_gold_before_stage as fx


class LaggingGateway(unittest.TestCase):
    def exercise(self, age, *, still_behind=False, replaced=False):
        gold = fx.GoldBeforeStage()
        self.addCleanup(gold.doCleanups)
        gold.setUp()
        now = [0.0]
        self.enterContext(patch.object(fx.cycle, "monotonic", lambda: now[0]))
        self.enterContext(patch.object(fx.cycle, "uniform", lambda *args: 0.001))
        gold.builder.return_value = gold.evidence
        miner, client = gold.miner, gold.client
        tip, behind = gold.parent, "bb" * 32
        initial = dict(ready=True, head_hash=tip, head_height=31, ticket_plan=dict(anchor=client.genesis))
        stale = dict(initial, head_hash=behind, head_height=30)
        client.status.return_value = initial if replaced else stale
        cursor = gold.root / "planned-work-cursor.json"
        original, stages = gold.source.read_bytes(), []
        observed = []

        def observe(anchor, script, number, **options):
            self.assertEqual(number, 2)
            observed.append(number)
            if len(observed) == 1:
                return tip, dict(gold.work, ticket_hour_left=300)
            return (tip if replaced else behind), dict(gold.work, ticket="fe" * 32, request_id="fd" * 32, range=3)

        def stage(anchor, parent, report, signature, **kw):
            stages.append((parent, report.identity))
            self.assertFalse(cursor.exists())
            self.assertEqual(gold.source.read_bytes(), original)
            if len(stages) == 1:
                now[0] += age
                if not still_behind:
                    client.status.return_value = initial
                raise fx.WorkServiceUnavailable("ticket not admitted at the observed head")
            return dict(report_staged=True)

        client.observe_planned_work = observe
        client.stage_compact_report.side_effect = stage
        miner.compute_planned = Mock(return_value=(gold.work, gold.sealed["report_root"]))
        miner.on_publication_wait = lambda message: setattr(client.status, "return_value", initial)
        end = perf_counter() + 4

        def stream():
            miner.stream_planned(client.genesis, 2, None, lambda: perf_counter() >= end,
                                 follow_gold_plan=True, round_limit=3, initial_status=(initial, now[0]),
                                 publish_report=lambda *a, **k: miner.publish_compact(*a, builder="native", **k))

        if replaced:
            with self.assertRaises(fx.cycle.WorkPlanChanged):
                stream()
            self.assertFalse(cursor.exists())
            client.submit_planned_gold.assert_not_called()
        else:
            try:
                stream()
            except fx.cycle.WorkPlanChanged:
                self.fail("a stale assignment stopped publication before a current decision")
            self.assertEqual([parent for parent, _ in stages], [behind, tip])
            self.assertEqual(stages[0][1], stages[1][1])
            client.submit_planned_gold.assert_called_once()
            self.assertEqual(json.loads(cursor.read_bytes())["round"], 3)
        miner.compute_planned.assert_called_once()
        self.assertEqual(gold.source.read_bytes(), original)

    def test_one_transient_refusal_on_previous_head(self):
        self.exercise(0.0)

    def test_changed_ticket_quote_at_stale_head_after_periodic_recheck(self):
        self.exercise(fx.cycle.ASSIGNMENT_CHECK_SECONDS)

    def test_old_peer_still_behind_checked_height_at_periodic_recheck(self):
        self.exercise(fx.cycle.ASSIGNMENT_CHECK_SECONDS, still_behind=True)

    def test_genuine_reassignment_at_checked_head_does_not_hold_the_queue(self):
        self.exercise(fx.cycle.ASSIGNMENT_CHECK_SECONDS, replaced=True)


class QuotedHead(unittest.TestCase):
    """Use the real quote validator, engine contract, seal, queue and compact publisher."""

    def replay(self, handoff, *, verdict="lag"):
        from light_work_client import LightWorkClient
        from report_commitment import digest
        from self_reservations import lane_request
        from ticket_intent import _id, _tagged_hash

        fx_case = fx.GoldBeforeStage()
        self.addCleanup(fx_case.doCleanups)
        fx_case.setUp()
        now = [0.0]
        self.enterContext(patch.object(fx.cycle, "monotonic", lambda: now[0]))
        self.enterContext(patch.object(fx.cycle, "uniform", lambda *args: 0.001))
        fx_case.builder.return_value = fx_case.evidence
        miner, stub = fx_case.miner, fx_case.client
        chain = stub.genesis
        client = miner.client = LightWorkClient("https://offline.invalid", chain, "1" * 64)
        client.planned_gold_batch = stub.planned_gold_batch
        client.planned_gold_work = stub.planned_gold_work
        client.submit_planned_gold = stub.submit_planned_gold
        tip = dict(genesis=chain, ready=True, head_hash=fx_case.parent, head_height=31,
                   archive_free_gold=True, ticket_plan=dict(anchor=chain, anchor_height=0))
        behind = dict(tip, head_hash="bb" * 32, head_height=30)
        newer = dict(tip, head_hash="cc" * 32, head_height=32)
        checked = {"same": tip, "newer": newer}.get(verdict, behind)
        initial = {"none": None, "expired": (behind, -2.0), "moved": (behind, 0.0),
                   "fresh": (tip, 0.0)}[handoff]
        quotes, stages, attempts, messages, checks = [], [], [], [], []
        cursor = fx_case.root / "planned-work-cursor.json"
        computed = fx_case.computed["body"]

        def quote(number):
            request = lane_request(chain, chain, number)
            ticket_id = _tagged_hash("PGN/TICKET-LANE-TICKET/1", _id(request))
            return dict(genesis=chain, anchor=chain, request_id=request, ticket_id=ticket_id,
                        ticket=_id(ticket_id).hex(), range=str(number), start=computed["start"], end=computed["end"],
                        target_numerator="26", target_denominator="1", ticket_hour_left=300)

        assigned = quote(2)
        source = miner._planned_report_path(assigned["ticket"])
        client.submit_planned_gold.return_value = dict(accepted=True, request_id=assigned["request_id"])

        def exchange(endpoint, method, route, schema, payload):
            if (method, route) == ("GET", "/v1/status"):
                if not quotes or messages:
                    return tip
                if stages:
                    checks.append(checked["head_height"])
                    if verdict == "cross_e":
                        now[0] = 300.0
                return checked
            self.assertEqual((method, route), ("POST", "/v1/planned-work"))
            self.assertEqual(payload["round"], 2)
            attempts.append(payload["head_hash"])
            if not quotes and payload["head_hash"] == behind["head_hash"]:
                # The handoff went stale before the quote. The client must read the new tip itself.
                raise fx.WorkServiceUnavailable("head changed before ticket issue")
            status = checked if quotes else tip
            self.assertEqual(payload["head_hash"], status["head_hash"])
            quotes.append(status["head_height"])
            return dict(status, schema=schema, work=assigned if len(quotes) == 1 else quote(3))

        def stage(anchor, parent, report, signature, **options):
            self.assertFalse(cursor.exists())
            stages.append((parent, report.identity, source.read_bytes()))
            if len(stages) == 1:
                now[0] = fx.cycle.ASSIGNMENT_CHECK_SECONDS
                raise fx.WorkServiceUnavailable("refused at this head")
            return dict(report_staged=True)

        def engine(job):
            body = dict(computed, ticket_id=job["ticket_id"])
            self.assertEqual(body["policy_sha256"], job["threshold_policy"]["sha256"])
            return dict(body=body, sha256=digest(body), network_accepted=False)

        client._exchange_at = exchange
        client.stage_compact_report = stage
        miner.on_publication_wait = messages.append
        compute = Mock(side_effect=engine)
        end = perf_counter() + 4

        def stream():
            miner.stream_planned(chain, 2, compute, lambda: perf_counter() >= end,
                                 follow_gold_plan=True, round_limit=3, initial_status=initial,
                                 publish_report=lambda *a, **k: miner.publish_compact(*a, builder="native", **k))

        if verdict in ("same", "newer"):
            with self.assertRaisesRegex(fx.cycle.WorkPlanChanged, "given out again"):
                stream()
            self.assertFalse(cursor.exists())
            self.assertEqual(len(stages), 1)
            client.submit_planned_gold.assert_not_called()
        else:
            stream()
            self.assertEqual(json.loads(cursor.read_bytes())["round"], 3)
            if verdict == "cross_e":
                self.assertEqual(len(stages), 1, "the periodic check crossed E")
                client.submit_planned_gold.assert_not_called()
            else:
                self.assertEqual([x[0] for x in stages], [behind["head_hash"], tip["head_hash"]])
                self.assertEqual(stages[0][1:], stages[1][1:])
                client.submit_planned_gold.assert_called_once()
                self.assertEqual(client.submit_planned_gold.call_args.args[:2],
                                 (tip["head_hash"], assigned["request_id"]))
        self.assertEqual(source.read_bytes(), stages[0][2])
        self.assertEqual(checks[0], checked["head_height"])
        self.assertEqual(quotes, [31, checked["head_height"]] if verdict in ("same", "newer") else [31])
        self.assertEqual(attempts[0], (behind if handoff == "moved" else tip)["head_hash"])
        compute.assert_called_once()

    def test_no_initial_status(self):
        self.replay("none")

    def test_expired_initial_status(self):
        self.replay("expired")

    def test_handoff_changed_before_the_ticket_was_issued(self):
        self.replay("moved")

    def test_confirmed_replacement_on_issuing_head(self):
        self.replay("none", verdict="same")

    def test_confirmed_replacement_on_newer_head(self):
        self.replay("moved", verdict="newer")

    def test_recheck_crossing_e_does_not_send_a_late_report(self):
        self.replay("fresh", verdict="cross_e")


class SignedReservation(unittest.TestCase):
    def test_a_lagging_peer_cannot_spend_or_replace_the_live_signed_reservation(self):
        from pathlib import Path
        from tempfile import TemporaryDirectory
        import test_light_miner_door_client as door
        from test_incident_20261209_R18 import BETA71
        from report_commitment import digest

        root = Path(self.enterContext(TemporaryDirectory()))
        for fixture in (door, door.door_base):
            self.enterContext(patch.multiple(fixture, CHAIN=BETA71, ANCHOR=BETA71))
        now = [0.0]
        self.enterContext(patch.object(fx.cycle, "monotonic", lambda: now[0]))
        self.enterContext(patch.object(fx.cycle, "uniform", lambda *args: 0.001))
        self.enterContext(patch.object(fx.cycle, "time", lambda: door.NOW + now[0]))
        self.enterContext(patch.object(door.light_work_client, "time", lambda: door.NOW + now[0]))
        self.enterContext(patch.object(door.light_work_client, "HTTPSConnection", side_effect=AssertionError))

        def peer(name, block, height, available):
            node = door.Door(root, name, window=[available])
            node.head = block
            node.light_door = door.LightDoor(clock=lambda: door.NOW + now[0])
            door.add_self_reservation_kind(door.door_base.Relay(), node)
            ready, status, rpc = node._ready_head, node.status, node._call
            node._ready_head = lambda *args: dict(ready(*args), head_height=height)
            node.status = lambda: dict(status(), head_height=height)

            def call(method, params):
                result = rpc(method, params)
                if "verified_height" in result:
                    width = 250_000_000_000_000
                    start = 150_000_000_000_000_000_000 + int(result["range"]) * width
                    return dict(result, verified_height=height, start=str(start), end=str(start + width))
                return result
            node._call = call
            return node

        current = peer("current", door.HEAD, 900, 100)
        older = peer("older", "ab" * 32, 899, 101)
        selected = [current]
        client = door.LightWorkClient("https://offline.invalid", BETA71, door.PIN)

        def exchange(endpoint, method, route, schema, payload):
            node = selected[0]
            if route == "/v1/status":
                status = node.status()
                del status["work_issuer"], status["work_issuer_ready"]
                return status
            return {"/v1/self-reservation-offer": node.self_reservation_offer,
                    "/v1/self-reservation": node.self_reservation,
                    "/v1/planned-work": node.planned_work}[route](payload)

        client._exchange_at = exchange
        signer = Mock(side_effect=lambda challenge: door.sign(door.MINER, challenge))
        miner = fx.cycle.LightTicketCycle(client, actor="light", actor_script=door.MINER, sign=signer, state=root)
        published = []

        def engine(job):
            body = dict(schema="PGN_HORIZON_COMPUTED_REPORT_V1", start=job["start"], end=job["end"],
                        positions=str(int(job["end"]) - int(job["start"])), ticket_id=job["ticket_id"],
                        policy_sha256=job["threshold_policy"]["sha256"], counts=["1"] + ["0"] * 99, best=[])
            return dict(body=body, sha256=digest(body), network_accepted=False)

        def publish(anchor, number, work, report_root, **kw):
            published.append((work["assigned_ticket"], report_root, client._door_tickets.path.read_bytes()))
            if len(published) == 1:
                selected[0] = older
                now[0] = fx.cycle.ASSIGNMENT_CHECK_SECONDS
                raise fx.WorkServiceUnavailable("peer one block behind")

        miner.on_publication_wait = lambda message: selected.__setitem__(0, current)
        end = perf_counter() + 4
        miner.stream_planned(BETA71, 0, engine, lambda: perf_counter() >= end,
                             follow_gold_plan=True, round_limit=1, publish_report=publish)
        signer.assert_called_once()
        self.assertEqual(len(published), 2)
        self.assertEqual(published[0], published[1])
        self.assertEqual(client._door_tickets.piece.lease_wire(), published[0][0])
        self.assertEqual(client._door_tickets.piece.deadline, door.NOW + door.HOUR)
        self.assertEqual(set(older.requests), {"status"})
