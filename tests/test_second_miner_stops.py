"""Two miners on one ticket: the later reservation stops at once, the earlier one never loses its ticket."""
from contextlib import closing
import json
from pathlib import Path
import sqlite3
import sys
import tempfile
from threading import Event, Thread
from time import monotonic, sleep, time
from types import SimpleNamespace
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "src/engine/gold"), str(ROOT / "src/engine/runtime_host"), str(ROOT / "src/protocol"),
                str(ROOT / "tests")]

import desktop_light_worker as worker
import light_ticket_cycle as cycle_module
import test_expired_self_reports as expiry
import test_settled_draw as settled
from light_ticket_cycle import LightTicketCycle, TAKEN_IN_A_ROW, TICKET_TAKEN, TicketTaken
from light_work_client import WorkHeadChanged, WorkServiceUnavailable
from loopback_http import LIGHT_DOOR_PUBLIC_ROUTES, LOCAL_OPERATIONS, ROUTES
from native_work_transport import WORK_ROUTES
from report_commitment import digest
from self_reservations import HOUR, SelfReservations
import test_light_door as door_case
from light_work_client import LightWorkClient
from gold_chain_rules import rules_for

FIRST = settled.FIRST
OTHER = "0014" + "77" * 20


def report(job):
    body = dict(schema="PGN_HORIZON_COMPUTED_REPORT_V1", ticket_id=job["ticket_id"], start=job["start"],
                end=job["end"], positions=str(int(job["end"]) - int(job["start"])), counts=["0"] * 100, best=[],
                policy_sha256=job["threshold_policy"]["sha256"])
    return dict(body=body, sha256=digest(body), network_accepted=False)


class WhoKeepsTheTicket(unittest.TestCase):
    """The node's answer: exactly one of the miners on a range keeps it, on every node."""

    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.now = 1_700_000_000
        self.store = SelfReservations(Path(folder.name) / "r.sqlite3", expiry.CHAIN, verify=lambda *_: True,
                                      clock=lambda: self.now)

    def keep(self, *pieces):
        for piece in pieces:
            with closing(sqlite3.connect(self.store.path)) as db, db:
                self.store._keep(db, piece, self.now, None)

    def test_only_the_later_one_is_told(self):
        early, late = (expiry.reservation(FIRST, owner, self.now + delay)
                       for owner, delay in ((expiry.BOB, 0), (OTHER, 1)))
        self.keep(late)
        self.assertFalse(self.store.lost(late), "alone on its range")
        self.keep(early)
        self.assertTrue(self.store.lost(late))
        self.assertFalse(self.store.lost(early))

    def test_same_second_still_names_exactly_one(self):
        pieces = [expiry.reservation(FIRST, owner, self.now) for owner in (expiry.BOB, OTHER)]
        self.keep(*pieces)
        self.assertEqual(sorted(map(self.store.lost, pieces)), [False, True])

    def test_a_rival_that_works_elsewhere_or_whose_hour_is_over_takes_nothing(self):
        mine = expiry.reservation(FIRST, OTHER, self.now)
        elsewhere = expiry.reservation(FIRST + 5, expiry.BOB, self.now - 60)
        stale = expiry.reservation(FIRST, expiry.BOB, self.now - 30)
        self.keep(mine)
        with closing(sqlite3.connect(self.store.path)) as db, db:
            for piece in (elsewhere, stale):
                db.execute("INSERT INTO self_reservations VALUES (?,?,?,?,?,?,?,?,?)",
                           (piece.genesis, piece.owner, str(piece.range), piece.request, piece.deadline,
                            piece.generation, piece.signature, self.now, 0))
        self.assertFalse(self.store.lost(mine))
        self.now += HOUR
        self.assertFalse(self.store.lost(mine))

    def test_the_question_changes_nothing(self):
        early, late = (expiry.reservation(FIRST, owner, self.now + delay)
                       for owner, delay in ((expiry.BOB, 0), (OTHER, 1)))
        self.keep(early, late)
        with closing(sqlite3.connect(self.store.path)) as db:
            before = list(db.iterdump())
        self.store.lost(late)
        with closing(sqlite3.connect(self.store.path)) as db:
            self.assertEqual(list(db.iterdump()), before)

    def test_only_the_nodes_own_miner_can_ask(self):
        self.assertIn("/v1/owned-ticket-state", LOCAL_OPERATIONS)
        self.assertEqual(ROUTES["/v1/owned-ticket-state"], "POST")
        self.assertFalse(LOCAL_OPERATIONS & (LIGHT_DOOR_PUBLIC_ROUTES | WORK_ROUTES))


class ThroughTheNode(door_case.DoorCase):
    """The real gateway methods, with the same fake Core as the door's own tests."""

    def piece(self, owner, number, issued, mark):
        offer = {"range": str(number), "anchor": door_case.ANCHOR,
                 "request": door_case.lane_request(door_case.CHAIN, door_case.ANCHOR, number)}
        return door_case.signed(owner, offer, issued=issued, generation=mark * 16)

    def wire(self, piece):
        return json.dumps(dict(piece.wire(), genesis=door_case.CHAIN), sort_keys=True, separators=(",", ":")).encode()

    def test_the_nodes_own_ticket(self):
        gateway, service, kind = self.node("own", door=False)
        mine = service.reserve(door_case.NOW)
        ask = lambda piece: gateway.owned_ticket_state({"reservation": piece.wire()})  # noqa: E731
        self.assertEqual((ask(mine)["taken"], ask(mine)["head_hash"]), (False, door_case.HEAD))
        with mock.patch.object(service.store, "clock", lambda: door_case.NOW):
            kind.deliver(self.wire(self.piece(door_case.OTHER, mine.range, door_case.NOW + 1, "02")))
            self.assertIs(ask(mine)["taken"], False, "the first one lost its ticket to a later reservation")
            kind.deliver(self.wire(self.piece(door_case.MINER, mine.range, door_case.NOW - 1, "03")))
            self.assertIs(ask(mine)["taken"], True)
            following = service.reserve(door_case.NOW)
            self.assertNotEqual(following.range, mine.range)
            self.assertIs(ask(following)["taken"], False)

    def test_a_light_miners_ticket_at_its_door(self):
        gateway, service, kind = self.node("door")
        service.store.rules = rules_for(expiry.CHAIN)  # the chain in use: a lost ticket is named as such
        client = object.__new__(LightWorkClient)
        client.genesis, client._owned_work, client._gateways = door_case.CHAIN, None, ("door",)

        def exchange(endpoint, method, route, schema, payload):
            if route == "/v1/status":
                return gateway._ready_head(None, "status")
            return gateway.self_reservation(payload)

        client._exchange_at = exchange
        with (mock.patch.object(type(client), "door_dialogue", True),
              mock.patch.object(service.store, "clock", lambda: door_case.NOW)):
            mine = self.piece(door_case.MINER, 150, door_case.NOW, "05")
            self.assertIs(client.ticket_taken(mine), False, "no door holds it: never stop on a guess")
            self.assertIs(self.deposit(gateway, mine)["reservation"]["kept"], True)
            client._ticket_door = "door"
            self.assertIs(client.ticket_taken(mine), False)
            kind.deliver(self.wire(self.piece(door_case.OTHER, 150, door_case.NOW - 1, "06")))
            self.assertIs(client.ticket_taken(mine), True)
            with mock.patch.object(service, "deposit", lambda payload: dict(kept=False, refusal="taken")):
                self.assertIs(client.ticket_taken(mine), False, "an older door does not say who came first")

    def test_the_first_one_goes_on_when_its_door_forgot_it(self):
        """A door that lost its store takes a later reservation: the range is occupied there, not lost."""
        gateway, service, kind = self.node("forgetful")
        service.store.rules = rules_for(expiry.CHAIN)
        client = object.__new__(LightWorkClient)
        client.genesis, client._owned_work, client._gateways = door_case.CHAIN, None, ("door",)
        client._ticket_door = "door"
        client._exchange_at = lambda endpoint, method, route, schema, payload: (
            gateway._ready_head(None, "status") if route == "/v1/status" else gateway.self_reservation(payload))
        first = self.piece(door_case.MINER, 150, door_case.NOW, "10")
        later = self.piece(door_case.OTHER, 150, door_case.NOW + 1, "11")
        with (mock.patch.object(LightWorkClient, "door_dialogue", True),
              mock.patch.object(service.store, "clock", lambda: door_case.NOW)):
            self.assertIs(self.deposit(gateway, later)["reservation"]["kept"], True)
            self.assertEqual(self.deposit(gateway, first)["reservation"]["refusal"], "taken")
            self.assertIs(client.ticket_taken(first), False)

    def test_the_next_ticket_is_not_refused_by_a_neighbour_that_lags(self):
        """The loser's new reservation can reach a neighbour before the one that beat it."""
        _, service, kind = self.node("neighbour", door=False)
        with mock.patch.object(service.store, "clock", lambda: door_case.NOW):
            kind.deliver(self.wire(self.piece(door_case.MINER, 150, door_case.NOW, "07")))
            moved = self.wire(self.piece(door_case.MINER, 160, door_case.NOW, "08"))
            self.assertIsNone(kind.verify(moved), "refused for good, or a strike for an honest neighbour")
            kind.deliver(self.wire(self.piece(door_case.OTHER, 150, door_case.NOW - 1, "09")))
            self.assertIs(kind.verify(moved), True)
            forged = json.loads(moved)
            forged["signature"] = "sig:" + "0" * 64
            self.assertIs(kind.verify(json.dumps(forged, sort_keys=True, separators=(",", ":")).encode()), False)

    def test_a_new_reservation_is_announced_at_once_and_only_once(self):
        _, service, _ = self.node("own", door=False)
        told = service.announce = mock.Mock()
        service.reserve(door_case.NOW)
        service.reserve(door_case.NOW)
        told.assert_called_once_with()


class EngineStops(unittest.TestCase):
    class Engine:
        def __init__(self):
            self.stdin, self.stopped = mock.Mock(), []

        def poll(self):
            return None

        def terminate(self):
            self.stopped.append("terminate")

        def wait(self, timeout=None):
            return -15

    def test_stopped_when_taken_and_never_when_the_report_is_there(self):
        with tempfile.TemporaryDirectory() as folder:
            result, taken, engine = Path(folder) / "report.json", Event(), self.Engine()
            taken.set()
            with self.assertRaises(TicketTaken):
                worker.wait_for_engine_result(result, engine, ["engine"], Event(), taken=taken)
            self.assertEqual(engine.stopped, ["terminate"])
            result.write_text("{}")
            engine = self.Engine()
            worker.wait_for_engine_result(result, engine, ["engine"], Event(), taken=taken)
            self.assertEqual(engine.stopped, [])

    def test_a_report_finished_during_the_stop_is_kept(self):
        with tempfile.TemporaryDirectory() as folder:
            result, taken, engine = Path(folder) / "report.json", Event(), self.Engine()
            taken.set()
            engine.terminate = lambda: result.write_text("{}")
            worker.wait_for_engine_result(result, engine, ["engine"], Event(), taken=taken)
            self.assertTrue(result.is_file())


class MinerMovesOn(unittest.TestCase):
    """The miner's loop against a node that says, range by range, whether a ticket was taken."""

    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.home = Path(folder.name)
        self.taken, self.asked, self.started, self.published, self.notes = set(), [], [], [], []
        self.left = []
        self.issued = int(time())
        self.number, self.failure, self.slow, self.keep = 20, None, 0, False
        self.enterContext(mock.patch.object(cycle_module, "TAKEN_CHECK_SECONDS", 0.02))

    def assignment(self, number):
        piece = expiry.reservation(number, OTHER, issued=self.issued)
        start = 150_000_000_000_000_000_000 + number * 250_000_000_000_000
        return dict(ticket=piece.ticket_hex(), request_id=piece.request, assigned_ticket=piece.lease_wire(),
                    range=number, issued_round=0, start=str(start), end=str(start + 250_000_000_000_000),
                    target_numerator="29", target_denominator="1")

    def mine(self, *, door=False, rounds=1, search=0.5):
        tip = "ab" * 32
        status = dict(ready=True, head_hash=tip, head_height=18, ticket_plan={"anchor": expiry.ANCHOR})

        def observe(*args, check_head, **kwargs):
            check_head(status)
            while (self.number in self.taken and not self.keep) or self.number in self.published:
                self.number += 1
            return tip, self.assignment(self.number)

        def ticket_taken(piece):
            self.asked.append(piece.range)
            if self.failure is not None:
                raise self.failure
            sleep(self.slow)
            return piece.range in self.taken

        client = SimpleNamespace(door_dialogue=door, genesis=expiry.CHAIN, status=lambda: status,
                                 observe_planned_work=observe, ticket_taken=ticket_taken,
                                 leave_ticket=lambda piece: self.left.append(piece.range))
        miner = LightTicketCycle(client, actor="offline", actor_script=OTHER, sign=lambda _: "", state=self.home,
                                 verify=lambda *_: True, on_publication_wait=self.notes.append)

        def engine(job):
            self.started.append(self.number)
            self.on_start(self.number)
            end = monotonic() + search
            while monotonic() < end:
                if miner.ticket_taken is not None and miner.ticket_taken.is_set():
                    raise TicketTaken("taken")
                sleep(0.005)
            return report(job)

        miner.stream_planned(expiry.ANCHOR, 0, engine, lambda: False, follow_gold_plan=True, round_limit=rounds,
                             publish_report=lambda a, n, work, root, **_: self.published.append(int(work["range"])))
        return miner

    def on_start(self, number):
        pass

    def test_the_second_miner_stops_and_takes_another_ticket_at_once(self):
        for door in (False, True):
            with self.subTest(door=door):
                self.setUp()
                self.on_start = lambda number: self.taken.add(20) if number == 20 else None
                before = monotonic()
                self.mine(door=door)
                self.assertEqual((self.started, self.published), ([20, 21], [21]))
                self.assertLess(monotonic() - before, 1.2, "the first ticket was computed to its end")
                self.assertEqual(self.notes.count(TICKET_TAKEN), 1)
                self.assertEqual(self.left, [20] if door else [])

    def test_the_first_miner_finishes_its_ticket(self):
        self.mine(rounds=2, search=0.1)
        self.assertEqual((self.started, self.published), ([20, 21], [20, 21]))
        self.assertGreaterEqual(len(self.asked), 2)
        self.assertNotIn(TICKET_TAKEN, self.notes)

    def test_any_doubt_leaves_the_ticket_alone(self):
        for failure in (WorkServiceUnavailable("down"), WorkHeadChanged("moved"), OSError(), KeyError("head"),
                        AttributeError("an older client")):
            with self.subTest(type(failure).__name__):
                self.setUp()
                self.failure = failure
                self.taken.add(99)
                self.mine(search=0.1)
                self.assertEqual(self.published, [20])

    def test_never_more_than_two_stops_in_a_row(self):
        """Somebody signs an earlier reservation on every ticket this miner draws: it still mines."""
        def steal(number):
            if len(self.started) <= TAKEN_IN_A_ROW + 1:
                self.taken.add(number)
        self.on_start = steal
        self.mine(search=0.2)
        self.assertEqual(len(self.started), TAKEN_IN_A_ROW + 1)
        self.assertEqual(self.published, self.started[-1:])

    def test_a_rival_that_shows_up_late_costs_nothing(self):
        self.enterContext(mock.patch.object(cycle_module, "TAKEN_WATCH_SECONDS", 0.05))
        Thread(target=lambda: (sleep(0.15), self.taken.add(20)), daemon=True).start()
        self.mine(search=0.3)
        self.assertEqual((self.started, self.published), ([20], [20]))

    def test_a_slow_answer_that_comes_too_late_is_ignored(self):
        self.enterContext(mock.patch.object(cycle_module, "TAKEN_WATCH_SECONDS", 0.05))
        self.slow = 0.15
        self.taken.add(20)
        self.number, self.keep = 20, True
        self.mine(search=0.3)
        self.assertEqual((self.started, self.published), ([20], [20]))

    def test_a_ticket_resumed_after_a_restart_is_finished(self):
        """Its reservation is older than the watch and minutes of work exist: it is never dropped."""
        self.issued -= 55
        ticket = self.assignment(20)["ticket"]
        (self.home / "tickets" / ticket).mkdir(parents=True)
        self.taken.add(20)
        self.keep = True
        self.mine(search=0.1)
        self.assertEqual((self.started, self.published, self.asked), ([20], [20], []))

    def test_a_ticket_prepared_early_is_checked_when_it_starts(self):
        """Reserved 55 s ago, not started yet: a rival known by now costs nothing to honour."""
        self.issued -= 55
        self.on_start = lambda number: self.taken.add(20) if number == 20 else None
        self.mine()
        self.assertEqual((self.started, self.published), ([20, 21], [21]))

    def test_a_computed_report_is_published_without_asking(self):
        self.mine(search=0.0)
        cursor = next((self.home).rglob("planned-work-cursor-*.json"))
        saved = json.loads(cursor.read_bytes())
        cursor.write_bytes(json.dumps({**saved, "round": 0}).encode())
        self.asked.clear()
        self.published.clear()
        self.started.clear()
        self.number = 20
        self.taken.clear()
        self.mine(search=0.0)
        self.assertEqual((self.started, self.asked, self.published), ([], [], [20]))


if __name__ == "__main__":
    unittest.main()
