"""Astra's review of the two-thread relay before bench 43 (20 Dec 2026): what could still hold the network thread over
5 s, lose an audit take, or leave the rosettes of a ticket without a Gold behind."""
import os
import sqlite3
import threading
import time
import unittest
from types import SimpleNamespace
from unittest import mock

import test_compact_gold_rosettes as rosettes  # noqa: F401 (sets the engine path)
import test_self_reservations as reservations
import test_ticket_rosettes as tickets
import test_voie_des_reservations as lane
import test_work_relay as fx
from autonomous_rounds import TakenKind
import relay_self_reservations
from relay_self_reservations import ReservationKind, SelfReservationService
from work_relay import WorkRelay


class NetworkThread(unittest.TestCase):
    def test_control_pieces_are_published_by_the_network_thread_alone(self):
        core = lane.tn.FakeCore(answer=False)
        driver = lane.tn.NeighbourRelay(core, lane.tn.ReplyRouter(core), lambda: None)
        seen = []
        for name in ("reservation", "taken-audit", "rosette"):
            kind = driver.add_kind(lane.Kind(name))
            kind.pieces = lambda name=name: seen.append((name, threading.current_thread().name)) or []
        driver.start()
        self.addCleanup(driver.stop)
        time.sleep(.5)
        self.assertEqual(set(seen), {("reservation", "gold-neighbour-network"), ("taken-audit", "gold-neighbour-network"),
                                     ("rosette", "gold-neighbour-relay")})

    def test_a_slow_send_never_holds_the_other_thread(self):
        sim = fx.Sim([1, 2], fx.line(2))
        relay, inside, gate = sim.relays[1], threading.Event(), threading.Event()
        self.addCleanup(gate.set)
        relay.transport.send = lambda *args: inside.set() or gate.wait(10)
        relay._peer(2)
        threading.Thread(target=relay.publish, args=("report", fx.signed(b"slow")), daemon=True).start()
        self.assertTrue(inside.wait(3), "one thread is inside a slow Core call")
        free = threading.Event()
        threading.Thread(target=lambda: relay.snapshot() and free.set(), daemon=True).start()
        self.assertTrue(free.wait(2), "the other one goes on")

    def test_a_busy_database_is_not_waited_for_on_the_relay(self):
        case = reservations.SelfReservationTest("test_message_matches_core")
        case.setUp()
        self.addCleanup(case.doCleanups)
        path = os.path.join(case.folder.name, "busy.sqlite")
        store = reservations.SelfReservations(path, reservations.CHAIN, reservations.fake_verify,
                                              rules=reservations.SELF_RESERVATION_RULES, clock=lambda: reservations.NOW)
        store._judge_piece = store._judge_end_piece = lambda *args: True
        writer = sqlite3.connect(path, isolation_level=None)
        self.addCleanup(writer.close)
        writer.execute("BEGIN IMMEDIATE")
        piece = SimpleNamespace(deadline=reservations.NOW + 60, owner="o", range=1)
        service = SimpleNamespace(store=store, window=lambda: ("tip", "anchor", {1}), gateway=SimpleNamespace(genesis="g"),
                                  ledger_ready=lambda observed, number: True,
                                  admission_ranges=lambda observed, number: {1}, placed_ranges=lambda tip: frozenset())
        kind = ReservationKind(service)
        kind._piece = lambda data: piece
        began = time.monotonic()
        with self.assertRaises(sqlite3.OperationalError):
            kind.deliver(b"")
        self.assertLess(time.monotonic() - began, 2, "offered again by the relay, never waited for 30 s")


    def test_the_pages_of_the_settled_ledger_never_hold_the_network_thread(self):
        """At each new head the ledger is read again, and its pages grow with the chain."""
        gate, reads = threading.Event(), []
        self.addCleanup(gate.set)
        service = SelfReservationService(SimpleNamespace(
            genesis="g", ticket_assignments=SimpleNamespace(self_store=lambda genesis: SimpleNamespace(live_ranges=set))))

        def call(method, params):
            reads.append(method)
            gate.wait(10)
            return dict(schema="PGN_WORK_VIEW_V1", kind="tickets", offset=0, limit=100, state=dict(
                genesis="g", lease_offset=0, bestblockhash="t2", active_lease_count=0, leases=[]))
        service.gateway._call = call
        active = SimpleNamespace(report_audits_from=1)
        with mock.patch.object(relay_self_reservations, "rules_for", lambda genesis: active):
            service._settled = "t1", frozenset({7})
            began = time.monotonic()
            self.assertEqual([service.ledger_ready(("t2", "a", (1, 2)), 9) for _ in range(20)], [False] * 20)
            self.assertTrue(service.ledger_ready(("t2", "a", (1, 2)), 2), "a listed range needs no ledger")
            self.assertEqual(service._qualified("t1"), {7}, "nor does a tip already read wait for the next one")
            self.assertLess(time.monotonic() - began, 2, "twenty pieces, one short wait")
            gate.set()
            service._ledger_reader.join(3)
            self.assertTrue(service.ledger_ready(("t2", "a", (1, 2)), 9))
        self.assertEqual(len(reads), 1)


class Takes(unittest.TestCase):
    def test_a_take_still_waits_for_a_report_that_comes_after_a_minute(self):
        here = []

        def judge(kind, data):
            return (True if here else None) if kind == "taken-audit" else fx.verify(kind, data)

        def keys(kind, data):
            return ({("report", 1)}, ()) if kind == "taken-audit" else ((), {("report", 1)})
        clock = fx.Clock()
        relay = WorkRelay(fx.Net(clock).core(1), judge, clock=clock, wake_keys=keys)
        take = b"\x07" * 32
        relay._hold(take, "taken-audit", fx.signed(b"take"), 2, 0, 0.0)
        for second in range(1, 100):
            relay._recheck_pending(float(second), control=True)
        here.append(1)
        relay.publish("report", fx.signed(b"report"))
        relay._recheck_pending(100.0, control=True)
        self.assertIn(take, relay._store, "woken by its report")

    def test_a_take_whose_report_left_the_view_is_offered_again(self):
        rounds = SimpleNamespace(lock=threading.RLock(), _find=lambda request, report: None)
        kind = TakenKind(rounds)
        kind._item = lambda data: (dict(actor="a"), "request", "report", "beacon", 0)
        with self.assertRaises(ValueError):
            kind.deliver(b"")


class FollowedAtOnce(tickets.FromTheHeight):
    def test_the_look_that_sees_the_height_already_follows_the_ticket(self):
        self.reach()
        miner = self.new_miner()
        miner.open_audit_round(self.core.head)
        self.assertIn(self.report.request, miner._open_audit_reports())
        # The handover may still be reading the report when the temporary directory closes.
        handover = miner._handover
        if handover is not None:
            handover.join(3)
            self.assertFalse(handover.is_alive())


    def catch_up(self, miner):
        """The loop that sends the answers again, every 2 s, while the miner computes one long ticket."""
        for _ in range(3):
            miner._catch_up_at = 0.0
            miner.replay_pending_replies(lambda: False)
            for thread in threading.enumerate():
                if thread.name in ("rosette-offers", "rosette-handover"):
                    thread.join()

    def test_a_settled_ticket_is_caught_up_during_a_long_ticket(self):
        miner = self.new_miner()
        self.settle(miner)
        miner.replay_pending_replies(lambda: False)
        self.assertEqual(len(self.sent), 1, "nothing before the height")
        self.reach()
        self.catch_up(miner)
        self.assertTrue(self.next_gold(), "the first Gold that may carry them does, without a look of the miner")
        self.assertIsNone(miner._catch_up_at, "then the loop asks nothing more")

    def test_an_audited_ticket_still_active_is_caught_up_too(self):
        miner = self.new_miner()
        self.core.mine(audited=7)
        self.reach()
        self.catch_up(miner)
        self.assertTrue(self.next_gold())


def load_tests(loader, _, __):
    suite = unittest.TestSuite()
    for case in (NetworkThread, Takes, FollowedAtOnce):
        suite.addTests(case(name) for name in sorted(vars(case)) if name.startswith("test_"))
    return suite


if __name__ == "__main__":
    unittest.main()
