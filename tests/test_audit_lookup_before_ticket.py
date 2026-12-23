"""Before a ticket search, the miner asks the relays for audits; the GPU does not sit idle for it.

A ticket never starts on a stale "no audit": the background audit lookup backs off up to a minute,
so the ticket loop asks the relays again before each ticket. That relay round trip used to run
while the GPU waited (up to 20 s). The lookup is now asked for near the end of the previous search,
together with the next ticket, so its answer is in when the ticket is ready.

Run against another copy of the engine: PGN_GOLD_SOURCE=<folder> python test_audit_lookup_before_ticket.py
"""
from contextlib import contextmanager
import os
from pathlib import Path
import sys
import tempfile
from threading import Event, Lock, Thread, Timer
from time import monotonic, sleep
from types import SimpleNamespace
import unittest
from unittest import mock

SOURCE = Path(os.environ.get("PGN_GOLD_SOURCE") or Path(__file__).resolve().parents[1] / "src/engine/gold")
sys.path[:0] = [str(SOURCE), str(SOURCE.parents[1] / "protocol"), str(SOURCE.parent / "runtime_host")]

import compact_audit_worker  # noqa: E402
from compact_audit_worker import CompactAuditHandoff  # noqa: E402
import light_ticket_cycle as cycle  # noqa: E402
import light_work_client as client  # noqa: E402

GENESIS = client.PRIVATE_FRESH_GOLD_GENESIS
ANCHOR, HEAD = GENESIS, "a" * 64
ACTOR = "5120" + "1" * 64
# One relay lookup. Production relays answer in 0.1 s to 20 s.
LOOK = 1.0
# Longer than the 5 s between two forced lookups, so that the throttle does not hide the wait.
SEARCH = 5.5
# The progress hook prepares the next ticket this long before the search ends (12 s in production).
LEAD = 2.0


class Miner:
    """Two tickets on a real ticket loop and a real audit handoff; only the network and the GPU are fakes."""

    def __init__(self, folder, *, audit_from=None, progress=True):
        self.events, self.looks, self.lock = [], [], Lock()
        self.audit_from, self.audit_given = audit_from, False
        self.done = Event()
        work = mock.Mock(genesis=GENESIS)
        work.observe_planned_work = lambda anchor, script, number, **ignored: (
            HEAD, {"ticket": f"{number}" * 64, "number": number})
        work.status = lambda *args, **kwargs: {"ready": True, "ticket_plan": {"anchor": ANCHOR}, "head_hash": HEAD}
        work.confirm_work_head = lambda head: True
        self.miner = cycle.LightTicketCycle(work, actor="actor", actor_script=ACTOR, sign=None, state=Path(folder))
        self.miner._ready_head = lambda: HEAD
        self.miner._planned_report_path = lambda ticket: mock.Mock(is_file=lambda: True)
        self.miner.compute_planned = self.search
        self.handoff = CompactAuditHandoff(self.miner, None, None, lambda message: None)
        self.handoff.prepare_gold_candidates = self.look
        self.handoff.take_gold_batch = self.take
        self.handoff.replay_pending_replies = lambda stopping: None
        self.handoff.compute = lambda audit, submit=None: self.note("audit")
        self.progress = self.prepare_before_end if progress else None

    def note(self, what):
        with self.lock:
            self.events.append((what, monotonic()))

    def at(self, what):
        return next(moment for name, moment in self.events if name == what)

    def order(self, what):
        # The Windows clock ticks every 15.6 ms: compare the order of events, not their times.
        return next(index for index, (name, _) in enumerate(self.events) if name == what)

    def look(self, cancelled, *, expected_head=None):
        started = monotonic()
        sleep(LOOK)
        self.looks.append((started, monotonic()))
        return None

    def take(self, cancelled, limit, prepared, *, expected_head=None):
        started = self.looks[-1][0]
        if self.audit_from is not None and not self.audit_given and started >= self.audit_from():
            self.audit_given = True
            return (SimpleNamespace(expires_at=None),)
        return ()

    def search(self, assignment, run_job, on_native_finished=None):
        self.note(f"search {assignment['number']}")
        sleep(SEARCH)
        self.note(f"ready {assignment['number'] + 1}")
        return assignment, "root"

    @contextmanager
    def prepare_before_end(self, prepare, check, take_audits):
        take_audits()  # less than AUDITS_AHEAD_SECONDS left as this short ticket starts
        timer = Timer(SEARCH - LEAD, prepare)
        timer.start()
        try:
            yield
        finally:
            timer.cancel()

    def publish(self, anchor, number, work, root, announce=True):
        if number == 1:
            self.done.set()

    def run(self):
        self.miner.stream_planned(ANCHOR, 0, None, self.done.is_set, audit_handoff=self.handoff,
                                  publish_report=self.publish, follow_gold_plan=True, round_limit=2,
                                  prepare_during_search=self.progress)
        return self


class TicketStartsAtOnce(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with tempfile.TemporaryDirectory() as folder:
            cls.miner = Miner(folder).run()

    def test_no_audit_pending_search_starts_when_the_ticket_is_ready(self):
        # Measured on 7 December with a 1 s relay lookup: 1.27 s before this change, under 0.02 s after.
        idle = self.miner.at("search 1") - self.miner.at("ready 1")
        print(f"\nGPU idle between ticket ready and search start, no audit pending: {idle:.3f} s")
        self.assertLess(idle, 0.3, "the GPU waited for a relay lookup that could run during the search")

    def test_first_ticket_still_waits_for_a_fresh_lookup(self):
        # Nothing could be asked during an earlier search: the first ticket waits for one look.
        self.assertGreaterEqual(self.miner.at("search 0"), self.miner.looks[0][1])

    def test_second_ticket_had_a_lookup_during_its_wait(self):
        # The look asked for near the end of the first search ended before the second search started.
        asked = self.miner.at("ready 1") - LEAD - 0.1
        self.assertTrue(any(asked <= end <= self.miner.at("search 1") for _, end in self.miner.looks))


class AuditBeforeTicket(unittest.TestCase):

    def test_lookup_without_progress_hook_is_still_waited_for(self):
        # Without a progress hook nothing can be asked before the ticket is ready: keep the old guarantee.
        with tempfile.TemporaryDirectory() as folder:
            miner = Miner(folder, progress=False).run()
        ready = miner.at("ready 1")
        self.assertTrue(any(ready <= end <= miner.at("search 1") for _, end in miner.looks),
                        "the second ticket started without a relay lookup")

    def test_audit_offered_during_the_search_runs_before_the_next_ticket(self):
        with tempfile.TemporaryDirectory() as folder:
            box = {}
            miner = Miner(folder, audit_from=lambda: box["from"])
            box["from"] = float("inf")
            original = miner.search

            def search(assignment, run_job, on_native_finished=None):
                if assignment["number"] == 0:
                    # An audit appears at the relays after the background lookup went back to sleep.
                    box["from"] = monotonic() + 3.0
                return original(assignment, run_job, on_native_finished)

            miner.miner.compute_planned = search
            miner.run()
        self.assertLess(miner.order("audit"), miner.order("search 1"), "the audit waited behind the next ticket")
        self.assertGreater(miner.order("audit"), miner.order("ready 1"))


class NoAuditTakenAsATicketBegins(unittest.TestCase):
    """Bench zero-doublon44 (WIZZ, 20 Dec 2026): E01 took three audits as it began a ticket, held them closed to the
    others, and asked for them a whole ticket later, when others had answered them."""

    def test_a_late_take_does_not_suspend_report_rebinding_for_a_whole_ticket(self):
        # Bench 122: a report staged just before a block missed its six-block window.
        with tempfile.TemporaryDirectory() as folder:
            miner = Miner(folder, progress=False)
            handoff = miner.handoff
            signing, release, searching, inspected = Event(), Event(), Event(), Event()
            withdraw = handoff.withdraw_lookup

            def opening(head):
                if not signing.is_set() and handoff._begin_take():
                    signing.set()
                    self.assertTrue(release.wait(3))
                    return (SimpleNamespace(expires_at=None),)
                return ()

            def closing():
                free = withdraw()
                if not free:
                    release.set()  # the owner answers just as the card stops waiting
                return free

            def inspect(head, *, rebind, **options):
                if rebind and searching.is_set():
                    inspected.set()
                return ()

            def search(assignment, run_job, on_native_finished=None):
                if assignment["number"] == 0:
                    miner.note("search")
                    searching.set()
                    handoff._head_moved("b" * 64)
                    inspected.wait(1)
                    searching.clear()
                return assignment, "root"

            handoff.open_audit_round = opening
            handoff.withdraw_lookup = closing
            del handoff.prepare_gold_candidates  # run the real scan on every head
            handoff._inspect = inspect
            handoff.take_gold_batch = lambda *a, **k: ()
            miner.miner.compute_planned = search
            with mock.patch.object(cycle, "CARD_WAIT_SECONDS", 0.2):
                miner.run()
            self.assertTrue(signing.is_set() and release.is_set())
            self.assertTrue(inspected.is_set(), "the old take stopped the scan on the next head")
            self.assertEqual([name for name, _ in miner.events], ["audit", "search"])

    def test_retained_answer_cannot_delay_a_new_heads_report(self):
        with tempfile.TemporaryDirectory() as folder:
            miner = Miner(folder, progress=False)
            handoff = miner.handoff
            handoff.autonomous = object()
            del handoff.replay_pending_replies
            handoff.request_lookup()
            self.assertTrue(handoff._begin_take())
            begin, held, released = Event(), Event(), Event()
            handoff._catch_up_tickets = lambda stop: (begin.set(), released.wait(4))
            handoff._inspect = lambda *a, **k: held.set() or iter(())
            with miner.miner._audit_sender(lambda: False, handoff):
                try:
                    self.assertTrue(begin.wait(1))
                    handoff._head_moved("e" * 64)
                    self.assertTrue(held.wait(1), "report blocked behind ticket catch-up")
                finally:
                    released.set()

    def test_open_and_compact_grants_keep_rebinding_during_a_ticket(self):
        for source in ("open", "compact"):
            with self.subTest(source=source), tempfile.TemporaryDirectory() as folder:
                miner = Miner(folder, progress=False)
                handoff = miner.handoff
                handoff.autonomous = object()
                del handoff.replay_pending_replies
                audit = SimpleNamespace(expires_at=None)
                handoff.open_audit_round = lambda head: (audit,) if source == "open" else ()
                handoff.prepare_gold_candidates = lambda cancelled: None
                handoff.take_gold_batch = lambda *a, **k: (audit,)
                heads = []
                handoff._inspect = lambda head, **kw: heads.append(head) or iter(())
                handoff.request_lookup()
                self.assertEqual(handoff.prepare_audits(lambda: False, 3), (audit,))
                for head in ("b" * 64, "c" * 64):
                    handoff._head_moved(head)
                    handoff.replay_pending_replies(lambda: False)
                    handoff.replay_pending_replies(lambda: False)
                self.assertEqual(heads, ["b" * 64, "c" * 64])

    def test_held_audit_keeps_report_current_during_the_ticket(self):
        # Ticket 122: a report must follow the next head even when the lookup already returned an audit.
        with tempfile.TemporaryDirectory() as folder:
            miner = Miner(folder, progress=False)
            handoff = miner.handoff
            handoff.autonomous = object()
            del handoff.replay_pending_replies
            held, scanned = [], []
            head = [HEAD]
            miner.miner._ready_head = lambda: head[0]

            def offering(current):
                # The next block can arrive while the owner answers the old request.
                if current == HEAD:
                    handoff._head_moved("b" * 64)
                if not held and handoff._begin_take():
                    held.append(current)
                    return (SimpleNamespace(expires_at=None),)
                return ()

            def inspect(current, *, rebind, cancelled=None, **options):
                self.assertTrue(rebind)
                self.assertFalse(cancelled())
                scanned.append(current)
                if len(scanned) == 1:
                    raise client.WorkServiceUnavailable("reply lost")
                return iter(())

            handoff.open_audit_round = offering
            handoff._inspect = inspect
            handoff.request_lookup()
            self.assertEqual(len(handoff.prepare_audits(lambda: False, 3)), 1)
            for _ in range(3):
                handoff.replay_pending_replies(lambda: False)
            handoff._head_moved("c" * 64)
            for _ in range(3):
                handoff.replay_pending_replies(lambda: False)
            self.assertEqual(scanned, ["b" * 64, "b" * 64, "c" * 64])
            self.assertEqual(held, [HEAD])
            # A second lookup may find another audit immediately, before the next replay.
            handoff._head_moved("d" * 64)
            handoff.replay_pending_replies(lambda: True)
            self.assertEqual(len(scanned), 3)
            held.clear()
            head[0] = "d" * 64
            handoff.request_lookup()
            self.assertEqual(len(handoff.prepare_audits(lambda: False, 3)), 1)
            handoff.replay_pending_replies(lambda: False)
            self.assertEqual(scanned[3:], ["d" * 64])

    def test_autonomous_audits_are_requested_while_the_card_still_searches(self):
        # A slow owner can reply while the card works: the request leaves with minutes of the ticket left, never before
        # (an audit taken as the ticket began was closed to every other miner until its end).
        with tempfile.TemporaryDirectory() as folder:
            miner = Miner(folder)
            miner.handoff.autonomous = mock.Mock()
            miner.handoff.open_audit_round = lambda head: ()
            miner.handoff.prepare_gold_candidates = lambda *a, **k: None
            calls, held = [], Event()
            ask = miner.handoff.request_lookup

            def lookup(**options):
                request = ask(**options)
                if request is not None:
                    calls.append(request)
                return request

            def take(*args, **kwargs):
                if len(calls) >= 2 and not miner.audit_given:
                    miner.audit_given = True
                    held.set()
                    return (SimpleNamespace(expires_at=None),)
                return ()

            @contextmanager
            def progress(prepare, check, take_audits):
                miner.prepare, miner.take_audits = prepare, take_audits
                yield

            def search(assignment, run_job, on_native_finished=None):
                if assignment["number"] == 0:
                    self.assertEqual(len(calls), 1, "audits asked for as the ticket began")
                    miner.take_audits()
                    self.assertEqual(len(calls), 2, "the card works on without asking for its next audits")
                    self.assertTrue(held.wait(2))
                    miner.prepare()
                else:
                    self.assertEqual([name for name, _ in miner.events], ["audit"])
                return assignment, "root"

            miner.handoff.request_lookup = lookup
            miner.handoff.take_gold_batch = take
            miner.miner.compute_planned = search
            miner.progress = progress
            miner.run()

    def test_a_second_request_never_takes_the_next_ones(self):
        with tempfile.TemporaryDirectory() as folder:
            miner, takes = Miner(folder), []

            def take(cancelled, limit, prepared, *, expected_head=None):
                takes.append(monotonic())
                return (SimpleNamespace(expires_at=None),)

            miner.handoff.take_gold_batch = take
            # A loaded machine: the request made near the end of the search is too old when the ticket ends.
            with mock.patch.object(cycle, "AUDIT_LOOKUP_WAIT_SECONDS", LEAD / 2), \
                    mock.patch.object(cycle, "AUDIT_LOOKUP_INTERVAL_SECONDS", 0.0):
                miner.run()
        begin, end = miner.at("search 1"), miner.at("ready 2")
        early = [t for t in takes if begin - 0.05 <= t < end - LEAD - 0.1]
        self.assertTrue(takes)
        self.assertEqual(early, [], "audits taken as the ticket began, a whole ticket before their calculation")

    def test_a_withdrawn_scan_never_marks_a_sibling_on_the_next_page(self):
        with tempfile.TemporaryDirectory() as folder:
            handoff = Miner(folder).handoff
            handoff.request_lookup()
            handoff._open_audit_exchange = mock.Mock(return_value={"answer": []})
            handoff._open_audit_work(HEAD, {})
            self.assertTrue(handoff.withdraw_lookup())
            self.assertIsNone(handoff._open_audit_work(HEAD, {}))
            handoff._open_audit_exchange.assert_called_once()

    def test_existing_job_in_flight_must_return_to_the_ticket_loop(self):
        with tempfile.TemporaryDirectory() as folder:
            handoff = Miner(folder).handoff
            handoff.request_lookup()
            withdrawals = []

            def deliver(head, action, body):
                withdrawals.append(handoff.withdraw_lookup())
                return {"answer": [{"opening": {}, "work": {}}]}

            handoff._open_audit_exchange = deliver
            self.assertTrue(handoff._open_audit_work(HEAD, {})["answer"])
            self.assertEqual(withdrawals, [False])
            self.assertFalse(handoff.withdraw_lookup())

    def test_an_empty_answer_releases_the_card_before_checking_offers(self):
        with tempfile.TemporaryDirectory() as folder:
            handoff = Miner(folder).handoff
            handoff.request_lookup()
            handoff._open_audit_exchange = lambda *args: {"autonomous": ["offer"]}
            self.assertIn("autonomous", handoff._open_audit_work(HEAD, {}))
            self.assertTrue(handoff.withdraw_lookup())

    def test_a_look_under_way_takes_nothing_once_the_ticket_has_begun(self):
        with tempfile.TemporaryDirectory() as folder:
            handoff = Miner(folder).handoff
            handoff.autonomous = mock.Mock()
            handoff.autonomous.assignments.return_value = ("audit",)
            handoff._open_resume = {}
            for name, value in (("_see_ticket_rosettes", None), ("_archive_candidate", None),
                                ("_open_audit_reports", {}), ("_apply_open_audit_work", ""),
                                ("_resume_open_scan", None), ("_save_open_scan", None)):
                setattr(handoff, name, mock.Mock(return_value=value))
            work = {"autonomous": ["offer"]}
            rules = SimpleNamespace(open_audits=True)
            with mock.patch.object(compact_audit_worker, "rules_for", lambda genesis: rules):
                handoff.request_lookup()
                handoff._open_audit_work = lambda head, held: work
                self.assertEqual(handoff.open_audit_round(HEAD), ("audit",))

                def slow(head, held):
                    handoff.withdraw_lookup()  # the ticket began while the node was answering
                    return work
                handoff._open_audit_work = slow
                self.assertEqual(handoff.open_audit_round(HEAD), ())
                self.assertEqual(handoff.autonomous.tell_taken.call_count, 1)

                handoff.request_lookup()
                handoff._open_audit_work = lambda head, held: work
                handoff.autonomous.assignments.side_effect = lambda *a: (handoff.withdraw_lookup(), ("audit",))[1]
                self.assertEqual(handoff.open_audit_round(HEAD), ())  # the ticket began while the deposit was checked
                self.assertEqual(handoff.autonomous.tell_taken.call_count, 1)

                handoff.request_lookup()
                handoff.autonomous.assignments.side_effect = None
                free = []
                handoff.autonomous.tell_taken.side_effect = lambda *a: free.append(handoff.withdraw_lookup())
                self.assertEqual(handoff.open_audit_round(HEAD), ("audit",))
                self.assertEqual(free, [False], "the loop left while the take was being signed")

    def test_a_request_made_during_a_pass_is_answered_by_the_next_pass(self):
        with tempfile.TemporaryDirectory() as folder:
            handoff = Miner(folder).handoff
            passes, requests, seen = [], [], []

            def look(head):
                passes.append(monotonic())
                seen.append(bool(requests) and requests[-1].finished.is_set())
                return ("audit",) if len(passes) == 2 else ()

            def take(cancelled, limit, prepared, *, expected_head=None):
                requests.append(handoff.request_lookup())
                return ()
            handoff.open_audit_round, handoff.take_gold_batch = look, take
            self.assertEqual(handoff.prepare_audits(lambda: len(passes) > 3, 3), ("audit",))
        self.assertEqual(seen, [False, False], "a request was answered by a pass that began before it")

    def test_the_same_refused_audits_never_hold_the_card(self):
        """Benches 72 and 73 (22 Dec 2026): refused and offered again every 0.25 s, for the 3 s a card may wait."""
        from autonomous_rounds import Slot

        def audit(n):
            report = SimpleNamespace(identity=bytes([n]) * 32)
            return Slot(SimpleNamespace(draw=SimpleNamespace(report=report, beacon="b" * 64)), 0)
        with tempfile.TemporaryDirectory() as folder:
            handoff = Miner(folder).handoff
            offers, passes, stop = [(audit(1),), (audit(1), audit(2)), (audit(2),)], [], Event()

            def look(head):
                passes.append(head)
                return offers[min(len(passes), len(offers)) - 1]
            handoff.autonomous = mock.Mock(take_ahead=lambda *a: False)
            handoff.open_audit_round, handoff.take_gold_batch = look, lambda *a, **k: ()
            handoff.prepare_gold_candidates = lambda cancelled: (HEAD, {}, [])
            request = handoff.request_lookup()
            looking = Thread(target=handoff.prepare_audits, args=(stop.is_set, 3))
            looking.start()
            try:
                self.assertTrue(request.finished.wait(1.5), "the ticket waits although nothing else is offered")
                self.assertGreaterEqual(len(passes), 3, "a new one is still asked for at once")
            finally:
                stop.set()
                handoff._lookup_wake.set()
                looking.join(5)

    def test_audits_taken_are_computed_when_the_ticket_ends_past_its_hour(self):
        for error in (cycle.TicketHourOver, cycle.WorkPlanChanged):
            with self.subTest(error=error.__name__), tempfile.TemporaryDirectory() as folder:
                box = {"from": float("inf")}
                miner = Miner(folder, audit_from=lambda: box["from"])

                def search(assignment, run_job, on_native_finished=None):
                    box["from"] = monotonic() + 1.0
                    sleep(SEARCH)
                    raise error("over")
                miner.miner.compute_planned = search
                with self.assertRaises(error):
                    miner.run()
                self.assertTrue(miner.audit_given)
                self.assertEqual([name for name, _ in miner.events], ["audit"])


class LookupRequest(unittest.TestCase):
    def test_request_wakes_the_sleeping_lookup(self):
        with tempfile.TemporaryDirectory() as folder:
            miner = Miner(folder)
            stop = Event()
            with mock.patch.object(compact_audit_worker, "uniform", lambda low, high: 30.0):
                looking = Thread(target=miner.handoff.prepare_audits, args=(stop.is_set, 3))
                looking.start()
                try:
                    while not miner.looks:
                        sleep(0.01)
                    sleep(0.3)  # now asleep for 30 s
                    request = miner.handoff.request_lookup()
                    self.assertTrue(request.finished.wait(LOOK + 1.0), "the request did not wake the lookup")
                    self.assertEqual(len(miner.looks), 2)
                    self.assertGreaterEqual(miner.looks[1][0], request.asked_at)
                    self.assertIsNone(miner.handoff.request_lookup(min_interval=5.0))
                    self.assertIsNotNone(miner.handoff.request_lookup())
                finally:
                    stop.set()
                    looking.join()


class NoTicketWithoutAnAuditWhileReportsWait(unittest.TestCase):
    """WIZZ, 21 December 2026: 62 tickets of 129 started without an audit while finished reports waited."""

    def test_third_take_cannot_overwrite_the_second_refusal(self):
        with tempfile.TemporaryDirectory() as folder:
            miner = Miner(folder, progress=False)
            handoff = miner.handoff
            slots = [SimpleNamespace(expires_at=None, slot=i) for i in range(4)]
            asked, computed = [], []
            batches = iter((slots[:3], slots[3:]))

            def batch(cancelled, limit, prepared, *, expected_head=None):
                asked.append(limit)
                return next(batches, ())

            def ahead(work):
                return () if work and work[0] is slots[1] else work

            handoff.open_audit_round = lambda head: ()
            handoff.prepare_gold_candidates = lambda *a, **k: None
            handoff.take_gold_batch = batch
            handoff.taken_ahead = ahead
            del handoff.compute  # use the real handoff and stub only its native calculation
            handoff._require_live_lease = lambda job: None
            handoff._compute = lambda job, **kw: computed.append(job.slot)
            miner.miner.compute_planned = lambda assignment, *a: (assignment, "root")
            miner.run()
            self.assertEqual(computed, [0, 2, 3])
            self.assertEqual(asked[:2], [3, 1])

    def ticket(self, *, reading=None, refused=0, waiting=20):
        """The audits computed and refused between two tickets. `reading`: seconds around the end of the search while
        the node has not read the new block; `refused`: the first audits that another miner had begun."""
        with tempfile.TemporaryDirectory() as folder:
            miner = Miner(folder)
            queue, left, ends, search = list(range(waiting)), [refused], [], miner.miner.compute_planned

            def searched(assignment, run_job, on_native_finished=None):
                if not ends:
                    ends.append(monotonic() + SEARCH)
                return search(assignment, run_job, on_native_finished)

            def round_(head):
                now = monotonic()
                miner.handoff._round_reached, miner.handoff._node_reading = True, False
                if not ends or now < ends[0] - LEAD or not miner.handoff._may_take():
                    return ()
                if reading and ends[0] + reading[0] <= now <= ends[0] + reading[1]:
                    miner.handoff._node_reading = True
                    return ()
                count = min(miner.handoff._take_audits, len(queue))
                return tuple(SimpleNamespace(expires_at=None, number=queue.pop(0)) for _ in range(count))

            def compute(audit, submit=None):
                if left[0]:
                    left[0] -= 1
                    miner.note("refused")
                    return False
                miner.note("audit")
                return True

            miner.miner.compute_planned = searched
            miner.handoff.open_audit_round, miner.handoff.compute = round_, compute
            miner.handoff._offer_rosettes_aside = lambda cancelled: None
            miner.run()
            between = [what for what, _ in miner.events[miner.order("ready 1"):miner.order("search 1")]]
            idle = miner.at("search 1") - miner.at("ready 1")
            return between.count("audit"), between.count("refused"), idle

    def test_three_audits_when_nothing_is_wrong(self):
        self.assertEqual(self.ticket()[:2], (3, 0))

    def test_a_node_still_reading_the_block_is_asked_again(self):
        self.assertEqual(self.ticket(reading=(-LEAD, 1.5))[:2], (3, 0))

    def test_a_node_that_stays_behind_does_not_hold_the_card(self):
        with mock.patch.object(compact_audit_worker, "NODE_READING_WAIT_SECONDS", 3.0):
            computed, _, idle = self.ticket(reading=(-LEAD, 60))
        self.assertEqual(computed, 0)
        self.assertLess(idle, 3.0)

    def test_audits_begun_by_another_miner_are_replaced(self):
        self.assertEqual(self.ticket(refused=3)[:2], (3, 3))
        self.assertEqual(self.ticket(refused=1)[:2], (3, 1), "never more than the audits of one ticket")

    def test_a_node_that_refuses_everything_does_not_hold_the_card(self):
        computed, refused, idle = self.ticket(refused=99, waiting=99)
        self.assertEqual((computed, refused), (0, 3 * (1 + cycle.AUDIT_REPLACEMENT_ROUNDS)))
        self.assertLess(idle, 10)


if __name__ == "__main__":
    unittest.main(verbosity=2)
