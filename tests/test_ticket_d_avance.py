"""A card reserves its next ticket while it computes the present one (Alex, 23 Dec 2026: « si au tout début on réserve
le ticket suivant, toute attente sera complètement invisible »).

A node keeps one live ticket per worker number (voie B). A card has two numbers, its own and the one 32 above, and its
rounds alternate between them. Nothing changes for the nodes: these tests ask the real door over HTTP."""
from contextlib import contextmanager, nullcontext
import tempfile
import time
import unittest
from unittest import mock

import test_light_miner_door_client as base  # sets the engine path
import light_work_client  # noqa: E402
import self_reservations  # noqa: E402
import compact_audit_worker as cycle_worker  # noqa: E402
import light_ticket_cycle as cycle  # noqa: E402
import test_pause_entre_deux_tickets as pause  # noqa: E402
import test_self_ticket_planned_work as own  # noqa: E402
import test_fin_de_bail as lease_end  # noqa: E402
import test_relay_self_reservations as relay  # noqa: E402
from light_work_client import AHEAD_WORKERS  # noqa: E402


class NextTicket(base.ClientCase):
    def setUp(self):
        super().setUp()
        patched = mock.patch.dict(self_reservations.WORKER_TICKETS_FROM, {base.CHAIN: 1})
        patched.start()
        self.addCleanup(patched.stop)

    def test_the_next_ticket_is_reserved_before_the_report_of_the_present_one(self):
        door = self.door()
        client = self.client(door)
        _, present = self.ticket(client, 0)
        _, following = self.ticket(client, 1)
        self.assertNotEqual(following["request_id"], present["request_id"])
        self.assertNotEqual(following["range"], present["range"])
        live = door.self_reservations.store.live(base.NOW)
        self.assertEqual(sorted(piece.worker for piece in live.values()), [0, AHEAD_WORKERS])
        # Asked again, each round keeps its own ticket and its own hour: nothing more is signed.
        self.assertEqual(self.ticket(client, 0)[1]["assigned_ticket"], present["assigned_ticket"])
        self.assertEqual(self.ticket(client, 1)[1]["assigned_ticket"], following["assigned_ticket"])
        self.assertEqual(len(self.signed), 2)

    def test_never_more_than_two_tickets_for_a_card(self):
        door = self.door()
        client = self.client(door)
        _, first = self.ticket(client, 0)
        self.ticket(client, 1)
        _, third = self.ticket(client, 2)  # the report of round 0 has not left: its ticket is still the one held
        self.assertEqual(third["assigned_ticket"], first["assigned_ticket"])
        base.door_base.DoorCase.report(door, base.MINER, int(first["range"]))
        for tickets in client._door_stores.values():
            tickets.reported(first["request_id"])
        _, third = self.ticket(client, 2)
        self.assertNotEqual(third["range"], first["range"])
        self.assertEqual(len(door.self_reservations.store.live(base.NOW)), 2)

    def test_both_tickets_come_back_after_a_restart(self):
        door = self.door()
        before = self.client(door)
        tickets = [self.ticket(before, number)[1]["assigned_ticket"] for number in (0, 1)]
        after = self.client(door)
        self.assertEqual([self.ticket(after, number)[1]["assigned_ticket"] for number in (0, 1)], tickets)
        self.assertEqual(len(self.signed), 2)

    def test_two_cards_hold_four_different_tickets(self):
        door = self.door()
        ranges = []
        for card in (0, 1):
            client = self.client(door)
            client.worker, client.card_root = card, self.folder / "miner"
            state = self.folder / "miner" / (f"worker-{card}" if card else "") / "light" / "work-request-rounds"
            with mock.patch.object(self, "state", lambda state=state: state):
                ranges += [self.ticket(client, number)[1]["range"] for number in (0, 1)]
        self.assertEqual(len(set(ranges)), 4)

    def test_a_card_whose_second_number_is_another_card_keeps_one_ticket(self):
        door = self.door()
        client = self.client(door)
        client.card_root = self.folder / "miner"
        (client.card_root / f"worker-{AHEAD_WORKERS}").mkdir(parents=True)
        _, present = self.ticket(client, 0)
        self.assertEqual(self.ticket(client, 1)[1]["assigned_ticket"], present["assigned_ticket"])

    def test_a_new_card_never_takes_the_ticket_that_another_one_reserved_ahead(self):
        door = self.door()
        first, second = self.client(door), self.client(door)
        first.card_root = second.card_root = self.folder / "miner"
        light = self.folder / "miner" / "light" / "work-request-rounds"
        with mock.patch.object(self, "state", lambda: light):
            _, ahead = self.ticket(first, 1)
        second.worker = AHEAD_WORKERS
        other = self.folder / "miner" / f"worker-{AHEAD_WORKERS}" / "light" / "work-request-rounds"
        with mock.patch.object(self, "state", lambda: other), self.assertRaises(light_work_client.WorkServiceUnavailable):
            self.ticket(second, 0)
        self.assertEqual(door.self_reservations.store.live(base.NOW).popitem()[1].request, ahead["request_id"])

    def test_before_the_rule_of_the_tickets_per_card_one_ticket_at_a_time(self):
        self_reservations.WORKER_TICKETS_FROM.pop(base.CHAIN)
        door = self.door()
        client = self.client(door)
        _, present = self.ticket(client, 0)
        self.assertEqual(self.ticket(client, 1)[1]["assigned_ticket"], present["assigned_ticket"])


class OwnNodeMiner(unittest.TestCase):
    """The requests of a full node's miner: its real gateway, reservation service and store. Only Core's two answers
    and the signatures are simulated; the miner's loop is tested below."""
    setUp, node = relay.RelaySelfReservationTest.setUp, relay.RelaySelfReservationTest.node

    def test_two_tickets_from_its_own_node(self):
        owner = lease_end.OWNER_ONE
        self.enterContext(mock.patch.object(relay, "NOW", int(time.time())))
        self.enterContext(mock.patch.object(relay, "fake_sign", lease_end.fake_sign))
        self.enterContext(mock.patch.object(relay, "fake_verify", lease_end.fake_verify))
        self.enterContext(mock.patch.dict(self_reservations.WORKER_TICKETS_FROM, {own.CHAIN: 1}))
        for module in (own.planned_work_gateway, light_work_client):
            self.enterContext(mock.patch.object(module, "rules_for", lambda genesis: own.SELF_RESERVATION_RULES))
        core, service, _ = self.node("own", owner)
        node = own.gateway()
        node.ticket_assignments, node.self_reservations, given = core.ticket_assignments, service, []

        def lane(method, args):
            self.assertEqual(method, "pgnpreviewticketlane")
            given.append(max(service.store.live().values(), key=lambda piece: piece.lease_wire() == args[13]))
            self.assertEqual(given[-1].lease_wire(), args[13])
            return dict(verified_head=own.HEAD, verified_height=9, genesis=own.CHAIN, anchor=own.CHAIN, ticket_id="f6" * 32,
                        request_id=given[-1].request, range=str(given[-1].range), start="10", end="20")
        node._call = lane
        client = light_work_client.LightWorkClient("https://127.0.0.1:1", own.CHAIN, base.PIN)
        client._owned_work = "own node"
        status = dict(genesis=own.CHAIN, head_hash=own.HEAD, head_height=9, ready=True, early_gold_audits=True,
                      gold_lease_epoch=True, ticket_plan=dict(anchor=own.CHAIN, gold_plan_active=True))
        client._status_observation = lambda **options: (status, "own node")
        client.planned_work = lambda anchor, script, number, head, *, gateway=None, **options: node.planned_work(
            dict(anchor=anchor, actor_script=script, round=number, head_hash=head, **options))["work"]

        def ask(number):
            client.observe_planned_work(own.CHAIN, owner, number, engine_contract=True,
                                        ticket_signer=lambda challenge: lease_end.fake_sign(owner, challenge))
            return given[-1]
        first, second = ask(0), ask(1)
        self.assertEqual((first.worker, second.worker), (0, AHEAD_WORKERS))
        self.assertNotEqual(first.range, second.range)
        self.assertEqual([ask(0), ask(1)], [first, second], "asked again, each keeps its ticket and its hour")
        done = [first.range, second.range]
        for number, lease in ((2, first), (3, second)):  # each report frees its own number only
            lease_end.stage_report(service.store, lease)
            service.own_report_staged(lease.request, lease.range, owner, lease.lease_wire()).join(10)
            following = ask(number)
            self.assertEqual(following.worker, lease.worker)
            self.assertNotIn(following.range, done)
            done.append(following.range)
        self.assertEqual(ask(2).range, done[2], "the end of number 32 left the ticket of number 0")


class TwoNumbers(pause.Node):
    """One live ticket per worker number, as the nodes keep it (self_reservations)."""

    def __init__(self):
        super().__init__()
        self.slots = {}

    def observe(self, anchor, script, number, **ignored):
        with self.lock:
            held = self.slots.get(number & 1)
            if held is None or held in self.staged:
                self.number += 1
                held = self.slots[number & 1] = f"{self.number:064x}"
                self.drawn[held] = pause.monotonic()
            return pause.HEAD, {"ticket": held, "number": int(held, 16)}


class TheCardNeverWaits(unittest.TestCase):
    """The real ticket loop. The node answers after ANSWER seconds, a relay look takes 1.5 s, a report 3 s to stage."""
    ANSWER = 2.0

    def run_miner(self, *, last_ticket=pause.SEARCH, drain_at=None, audits=0, begun=(), refusals=0,
                  autonomous=None, given_from="search 0", taken=None):
        with tempfile.TemporaryDirectory() as folder:
            def stage(ticket):
                pause.sleep(3.0)
                miner.node.stage(ticket)
            miner = pause.Miner(folder, stage=stage)
            miner.node, miner.asked, miner.handoff.autonomous = TwoNumbers(), [], autonomous

            def slow(anchor, script, number, **options):
                miner.asked.append((number, pause.monotonic()))
                pause.sleep(self.ANSWER)
                if number == 1 and sum(asked == 1 for asked, _ in miner.asked) <= refusals:
                    raise light_work_client.WorkServiceUnavailable("The full node has no place left")
                return miner.node.observe(anchor, script, number, **options)
            miner.miner.client.observe_planned_work = slow
            miner.miner.client.ticket_worker = lambda number: AHEAD_WORKERS * (number & 1)
            if taken is not None:  # another miner reserved this one first: the node says it, and gives another
                miner.miner._reservation = lambda planned: planned["number"]
                miner.miner.client.ticket_taken = lambda number: number == taken
                miner.miner.client.leave_ticket = lambda number: miner.node.slots.pop(number & 1)
            miner.miner._planned_report_path = lambda ticket: mock.Mock(
                is_file=lambda: ticket in miner.searched and any(name == f"end {int(ticket, 16)}"
                                                                 for name, _ in miner.events))
            miner.miner._search_seconds = last_ticket
            head = miner.miner.client.status()

            def slow_status(*args, **options):
                pause.sleep(self.ANSWER)
                return head
            miner.miner.client.status = slow_status
            given = []

            def take(cancelled, limit, prepared, *, expected_head=None):
                if given and begun:
                    pause.sleep(self.ANSWER)  # the look for another audit in place of the one begun elsewhere
                if given or not any(name == given_from for name, _ in miner.events):
                    return ()
                miner.note("audits taken")
                given.extend(pause.SimpleNamespace(expires_at=None, number=number) for number in range(audits))
                return tuple(given)

            def compute(audit, submit=None):
                miner.note(f"audit {audit.number}")
                pause.sleep(1.5)  # longer than HANDOFF_HEAD_FRESH_SECONDS
                miner.note(f"audit end {audit.number}")
                return audit.number not in begun  # False: another miner had begun it
            miner.handoff.take_gold_batch, miner.handoff.compute = take, compute
            draining = pause.Event()
            miner.miner.draining = draining.is_set
            if drain_at is not None:
                pause.Timer(self.ANSWER + drain_at, draining.set).start()
            return miner.run()

    def test_a_slow_node_and_a_slow_report_never_stop_the_card(self):
        miner = self.run_miner()
        idle = miner.at("search 1") - miner.at("end 0")
        print(f"\nGPU idle between two tickets: {idle:.2f} s")
        self.assertLess(idle, 0.5)
        self.assertEqual([name for name, _ in miner.events if name.startswith("replay")], [])
        second = miner.node.drawn[f"{1:064x}"]
        self.assertLess(second - miner.at("search 0"), self.ANSWER + 1, "asked as the present ticket starts")
        # Alex, 16 Dec 2026: one ticket reserved before the end of the present one, not two.
        self.assertLessEqual(len(miner.node.drawn), 3)  # the one done, the one begun and the next

    def test_nothing_waits_between_a_ticket_its_audits_and_the_next_ticket(self):
        """Alex, 23 Dec 2026: nothing between a ticket and an audit, two audits, or an audit and a ticket."""
        miner = self.run_miner(audits=2)
        steps = ["end 0", "audit 0", "audit end 0", "audit 1", "audit end 1", "search 1"]
        times = [miner.at(step) for step in steps]
        gaps = {f"{steps[i]} -> {steps[i + 1]}": times[i + 1] - times[i] for i in (0, 2, 4)}
        print("\nGPU idle: " + ", ".join(f"{name} {1000 * gap:.0f} ms" for name, gap in gaps.items()))
        self.assertLess(max(gaps.values()), 0.3, gaps)
        self.assertGreaterEqual(min(gaps.values()), 0, gaps)

    def test_no_audit_is_taken_as_a_ticket_already_in_hand_begins(self):
        """A card with its next ticket in hand left its request open: a report that came then was closed to every
        other miner until the end of that ticket (Fable, 23 Dec 2026)."""
        with mock.patch.object(pause.Miner, "prepare_before_end", lambda *a: nullcontext()), \
                mock.patch.object(pause.Miner, "last", 2):
            miner = self.run_miner(audits=1, autonomous=mock.Mock(), given_from="search 1")
        begin, end = miner.at("search 1"), miner.at("end 1")
        taken = [round(at - begin, 1) for name, at in miner.events if name == "audits taken" and begin <= at < end]
        self.assertEqual(taken, [], "seconds after the ticket began")

    def test_no_audit_is_asked_for_before_the_time_left_says_so(self):
        """Ticket 412 of bench 76: a card kept a report's second audit during its whole ticket of 24 minutes."""
        asked = []
        ask = cycle_worker.CompactAuditHandoff.request_lookup

        def noted(handoff, **options):
            asked.append(pause.monotonic())
            return ask(handoff, **options)

        @contextmanager
        def late(miner, prepare, check, take_audits):
            timers = [pause.Timer(4.0, take_audits), pause.Timer(pause.SEARCH - 1, prepare)]
            for timer in timers:
                timer.start()
            try:
                yield
            finally:
                for timer in timers:
                    timer.cancel()
        with mock.patch.object(cycle_worker.CompactAuditHandoff, "request_lookup", noted), \
                mock.patch.object(pause.Miner, "prepare_before_end", late):
            miner = self.run_miner(audits=2, autonomous=mock.Mock())
        begin, end = miner.at("search 0"), miner.at("end 0")
        during = [round(at - begin, 1) for at in asked if begin - 0.3 < at < end]
        self.assertGreater(min(during), 3.5, during)
        self.assertLess(miner.at("audit 0") - end, 0.3)

    def test_a_slow_card_asks_near_the_end_so_that_its_hour_does_not_run_out(self):
        miner = self.run_miner(last_ticket=cycle.RESERVE_AT_START_SECONDS + 1)
        second = miner.node.drawn[f"{1:064x}"]
        self.assertGreater(second - miner.at("search 0"), pause.SEARCH - pause.LEAD)

    def test_a_slow_card_does_not_wait_for_an_audit_either(self):
        """Bench zero-doublon77: tickets of 15 minutes and a second, 8 s idle between the last audit and the ticket."""
        with mock.patch.object(cycle, "RESERVE_AT_START_SECONDS", 1):
            miner = self.run_miner(audits=1, begun=(0,), autonomous=mock.Mock())
        self.assertLess(miner.at("search 1") - miner.at("audit end 0"), 0.3)

    def test_the_very_first_ticket_reserves_the_next_one_as_it_starts(self):
        """Alex, 23 Dec 2026: every miner, from its first ticket (bench zero-doublon77: cards idle up to 9 s)."""
        miner = self.run_miner(last_ticket=None)
        second = miner.node.drawn[f"{1:064x}"]
        self.assertLess(second - miner.at("search 0"), self.ANSWER + 0.5)
        self.assertLess(miner.at("search 1") - miner.at("end 0"), 0.3)

    def test_a_ticket_held_ahead_that_another_miner_reserved_first_is_never_begun(self):
        """Bench zero-doublon77, ticket 1318: begun nine minutes after it was reserved, once the other had done it."""
        @contextmanager
        def late(miner, prepare, check, take_audits):
            timer = pause.Timer(pause.SEARCH - 3, prepare)  # as light_owned_progress does, seconds before the end
            timer.start()
            yield
            timer.cancel()
        with mock.patch.multiple(pause.Miner, prepare_before_end=late, last=2), \
                mock.patch.object(self, "ANSWER", 0.5):
            miner = self.run_miner(taken=1)
        searches = [name for name, _ in miner.events if name.startswith("search")]
        self.assertEqual(searches[:2], ["search 0", "search 2"])
        self.assertLess(miner.at("search 2") - miner.at("end 0"), 0.3)

    def test_a_refused_ask_is_made_again_during_the_same_ticket(self):
        with mock.patch.object(cycle, "RESERVE_AGAIN_SECONDS", 0.5):
            miner = self.run_miner(refusals=1)
        idle = miner.at("search 1") - miner.at("end 0")
        self.assertLess(idle, 0.5)

    def test_an_ask_refused_during_the_whole_ticket_is_made_afresh_at_its_end(self):
        with mock.patch.object(cycle, "RESERVE_AGAIN_SECONDS", 60):
            miner = self.run_miner(refusals=1)
        self.assertLess(miner.at("search 1") - miner.at("end 0"), 2 * self.ANSWER + 0.5)

    def test_stop_asked_while_the_audits_run_leaves_the_ticket_reserved_ahead(self):
        miner = self.run_miner(audits=2, drain_at=pause.SEARCH + 1)
        self.assertEqual([name for name, _ in miner.events if name.startswith(("search", "audit end"))],
                         ["search 0", "audit end 0", "audit end 1"])

    def test_stop_after_this_ticket_leaves_the_one_reserved_ahead(self):
        miner = self.run_miner(drain_at=4.0)
        self.assertEqual(len(miner.node.drawn), 2, "it was reserved before the request")
        self.assertEqual([name for name, _ in miner.events if name.startswith(("search", "end"))],
                         ["search 0", "end 0"])
        self.assertIn(f"{0:064x}", miner.node.staged, "the report of the present ticket has left")


if __name__ == "__main__":
    unittest.main()
