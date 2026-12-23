"""Off menu, "Stop after this ticket" (Alex, 19 Dec 2026).

The worker finishes and publishes the ticket in hand, takes no new ticket and no new audit, then the
ticket loop returns by itself. A next ticket asked for before the request is already reserved: it is
computed and published too, so no reservation is left waiting for its hour.

Run: python tests/test_arret_apres_ticket.py
"""
from contextlib import contextmanager
from pathlib import Path
import sys
import tempfile
from threading import Event, Timer
from time import monotonic
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_audit_lookup_before_ticket as lookup  # noqa: E402
from test_audit_lookup_before_ticket import ANCHOR, HEAD, LEAD, SEARCH, Miner  # noqa: E402
from light_work_client import WorkConnectionError  # noqa: E402


class Draining(Miner):
    """The shared two-ticket miner, with the drain switch and a count of the tickets asked for."""

    def __init__(self, folder, *, drain_at, rounds=5):
        super().__init__(folder)
        self.rounds, self.drain_at = rounds, drain_at
        self.draining = Event()
        self.miner.draining = self.draining.is_set
        self.asked, self.published = [], []
        observe = self.miner.client.observe_planned_work

        def counted(anchor, script, number, **options):
            self.asked.append(number)
            return observe(anchor, script, number, **options)

        self.miner.client.observe_planned_work = counted
        original = self.search

        def search(assignment, run_job, on_native_finished=None):
            if assignment["number"] == 0 and self.drain_at is not None:
                Timer(self.drain_at, self.draining.set).start()
            return original(assignment, run_job, on_native_finished)

        self.miner.compute_planned = search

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
        self.published.append(number)

    def run(self):
        stop = Event()
        Timer(4 * SEARCH, stop.set).start()  # safety net: a loop that never ends fails the test, not the suite
        self.miner.stream_planned(ANCHOR, 0, None, stop.is_set, audit_handoff=self.handoff,
                                  publish_report=self.publish, follow_gold_plan=True, round_limit=self.rounds,
                                  prepare_during_search=self.progress)
        self.stopped_by_net = stop.is_set()
        stop.set()
        return self


class StopAfterThisTicket(unittest.TestCase):
    def test_drain_before_the_next_ticket_is_asked_ends_after_this_one(self):
        with tempfile.TemporaryDirectory() as folder:
            miner = Draining(folder, drain_at=0.5).run()
        self.assertFalse(miner.stopped_by_net, "the loop did not end by itself")
        self.assertEqual(miner.published, [0], "the ticket in hand was not published, or another was computed")
        self.assertNotIn(1, miner.asked, "a new ticket was asked for after the drain")
        names = [name for name, _ in miner.events]
        self.assertNotIn("search 1", names)

    def test_a_next_ticket_already_asked_for_is_computed_then_it_stops(self):
        # The next ticket is asked LEAD seconds before the search ends: drain after that, it is reserved.
        with tempfile.TemporaryDirectory() as folder:
            miner = Draining(folder, drain_at=SEARCH - LEAD + 1.0).run()
        self.assertFalse(miner.stopped_by_net, "the loop did not end by itself")
        self.assertEqual(miner.published, [0, 1], "the reserved next ticket was dropped, or a third was taken")
        self.assertNotIn(2, miner.asked, "a third ticket was asked for after the drain")

    def test_a_publication_that_fails_once_is_still_published(self):
        # Fable audit B1: the drain must never abandon the last report on its first failed attempt.
        with tempfile.TemporaryDirectory() as folder:
            miner = Draining(folder, drain_at=0.5)
            original, failures = miner.publish, []

            def flaky(anchor, number, work, root, announce=True):
                if not failures:
                    failures.append(number)
                    raise WorkConnectionError("relay unreachable once")
                return original(anchor, number, work, root, announce)

            miner.publish = flaky
            miner.run()
        self.assertEqual(failures, [0])
        self.assertFalse(miner.stopped_by_net, "the loop did not end by itself")
        self.assertEqual(miner.published, [0], "the last report was abandoned after one failed attempt")

    @mock.patch.object(lookup, "LOOK", 0.3)  # a look under way when the audits are asked for ends before the drain
    def test_an_audit_taken_before_the_drain_is_computed_before_leaving(self):
        with tempfile.TemporaryDirectory() as folder:
            box = {"from": float("inf")}
            # An audit is asked for LEAD seconds before the search ends, with the next ticket (bench zero-doublon44, 20
            # Dec 2026): taken one look later, and the drain comes after that.
            miner = Draining(folder, drain_at=SEARCH - 0.5)
            miner.audit_from = lambda: box["from"]
            inner = miner.miner.compute_planned

            def search(assignment, run_job, on_native_finished=None):
                if assignment["number"] == 0:
                    box["from"] = monotonic() - 5.0  # the relays hold an audit when the search starts
                return inner(assignment, run_job, on_native_finished)

            miner.miner.compute_planned = search
            miner.run()
        self.assertTrue(miner.audit_given, "the test did not take an audit before the drain")
        names = [name for name, _ in miner.events]
        self.assertIn("audit", names, "an audit taken before the drain was left to expire")
        self.assertLess(miner.order("audit"), miner.order("search 1"), "the audit waited behind the reserved ticket")
        self.assertEqual(miner.published, [0, 1], "the ticket reserved before the drain was dropped")
        self.assertNotIn(2, miner.asked)

    @mock.patch.object(lookup, "LOOK", 0.3)  # a look under way when the audits are asked for ends before the drain
    def test_an_audit_taken_survives_a_ticket_taken_by_another_miner(self):
        # Fable audit 2, finding 1: TicketTaken under drain must not drop the audits already taken.
        import light_ticket_cycle as cycle
        with tempfile.TemporaryDirectory() as folder:
            box = {"from": float("inf")}
            # An audit is asked for LEAD seconds before the search ends, with the next ticket (bench zero-doublon44, 20
            # Dec 2026): taken one look later, and the drain comes after that.
            miner = Draining(folder, drain_at=SEARCH - 0.5)
            miner.audit_from = lambda: box["from"]
            inner = miner.miner.compute_planned

            def search(assignment, run_job, on_native_finished=None):
                if assignment["number"] == 0:
                    box["from"] = monotonic() - 5.0
                inner(assignment, run_job, on_native_finished)
                raise cycle.TicketTaken("taken by another miner")

            miner.miner.compute_planned = search
            miner.run()
        names = [name for name, _ in miner.events]
        self.assertTrue(miner.audit_given, "the test did not take an audit before the drain")
        self.assertIn("audit", names, "an audit taken before the drain was dropped when the ticket was taken")
        self.assertNotIn(2, miner.asked, "a new ticket was asked for after the drain")

    def test_an_outage_at_the_handoff_keeps_the_reserved_ticket_owed(self):
        # Fable audit 3, finding 1: the drain arrives once the next ticket is reserved, then status and publication
        # fail for 3 s at the handoff. The loop re-enters, replays report 0, and still computes the reserved
        # ticket 1 before leaving; ticket 2 is never asked.
        import light_ticket_cycle as cycle
        with tempfile.TemporaryDirectory() as folder:
            miner = Draining(folder, drain_at=SEARCH - LEAD + 1.0)
            box = {"out_from": None, "searched": set()}

            def outage():
                return box["out_from"] is not None and box["out_from"] <= monotonic() < box["out_from"] + 3.0

            ok_status = miner.miner.client.status

            def status(*args, **kwargs):
                if outage():
                    raise cycle.WorkServiceUnavailable("outage")
                return ok_status()
            miner.miner.client.status = status
            inner = miner.miner.compute_planned

            def search(assignment, run_job, on_native_finished=None):
                number = assignment["number"]
                if number in box["searched"]:  # a retained report: the real compute_planned returns it at once
                    miner.note(f"replay {number}")
                    return assignment, "root"
                out = inner(assignment, run_job, on_native_finished)
                box["searched"].add(number)
                if number == 0:
                    box["out_from"] = monotonic()
                return out
            miner.miner.compute_planned = search

            def publish(anchor, number, work, root, announce=True):
                if outage():
                    raise WorkConnectionError("outage")
                miner.published.append(number)
            stop = Event()
            Timer(60, stop.set).start()
            miner.miner._stream_gold_plans(ANCHOR, 0, None, stop.is_set, audit_handoff=miner.handoff,
                                           publish_report=publish, observe_plan=None,
                                           submit_audit=lambda send: send(), prepare_during_search=miner.progress)
            ended_by_itself = not stop.is_set()
            stop.set()
        self.assertTrue(ended_by_itself)
        self.assertEqual(miner.published, [0, 1])
        self.assertNotIn(2, miner.asked)

    def test_a_drain_right_after_the_decision_still_publishes(self):
        # Fable audit 4, B1: the click lands between the decision after ticket 0 and the ask for ticket 1, while
        # report 0 is in a publication retry. Nothing new is asked and report 0 is still published.
        import threading
        with tempfile.TemporaryDirectory() as folder:
            miner = Draining(folder, drain_at=None)
            miner.progress = None  # the next ticket is not prepared during the search
            attempts = []

            def publish(anchor, number, work, root, announce=True):
                attempts.append(number)
                if len(attempts) == 1:
                    raise WorkConnectionError("relay unreachable once")
                miner.published.append(number)
            closed = miner.miner._drain_closed
            main = threading.current_thread()
            flipped = []

            def drain_closed():
                out = closed()
                if (not flipped and threading.current_thread() is main and miner.miner._cursor == (ANCHOR, 1)
                        and any(name == "ready 1" for name, _ in miner.events)):
                    flipped.append(1)
                    miner.draining.set()
                return out
            miner.miner._drain_closed = drain_closed
            stop = Event()
            Timer(60, stop.set).start()
            miner.miner._stream_gold_plans(ANCHOR, 0, None, stop.is_set, audit_handoff=miner.handoff,
                                           publish_report=publish, observe_plan=None,
                                           submit_audit=lambda send: send(), prepare_during_search=None)
            ended_by_itself = not stop.is_set()
            stop.set()
        self.assertEqual(flipped, [1])
        self.assertTrue(ended_by_itself)
        self.assertEqual(miner.published, [0])
        self.assertNotIn(1, miner.asked)

    def test_a_ticket_taken_under_drain_draws_no_new_ticket(self):
        # Fable audit 4, S1: ticket 0 is taken by another miner after the drain, while the ask for ticket 1 is
        # still on its way. The late answer must not make the worker draw a new ticket.
        import light_ticket_cycle as cycle
        from time import sleep
        with tempfile.TemporaryDirectory() as folder:
            miner = Draining(folder, drain_at=SEARCH - LEAD + 0.5)
            slow = miner.miner.client.observe_planned_work

            def observe(anchor, script, number, **options):
                if number == 1:
                    sleep(2.0)
                return slow(anchor, script, number, **options)
            miner.miner.client.observe_planned_work = observe
            box = {"taken": False}

            def search(assignment, run_job, on_native_finished=None):
                miner.note(f"search {assignment['number']}")
                if not box["taken"]:
                    Timer(SEARCH - LEAD + 0.5, miner.draining.set).start()
                    box["taken"] = True
                    sleep(SEARCH - LEAD + 1.0)
                    raise cycle.TicketTaken("taken")
                sleep(1.0)
                return assignment, "root"
            miner.miner.compute_planned = search
            stop = Event()
            Timer(60, stop.set).start()
            miner.miner._stream_gold_plans(ANCHOR, 0, None, stop.is_set, audit_handoff=miner.handoff,
                                           publish_report=miner.publish, observe_plan=None,
                                           submit_audit=lambda send: send(), prepare_during_search=miner.progress)
            ended_by_itself = not stop.is_set()
            stop.set()
        self.assertTrue(ended_by_itself)
        self.assertEqual([name for name, _ in miner.events if name.startswith("search")], ["search 0"])
        self.assertEqual(miner.published, [])
        self.assertEqual(miner.asked.count(0), 1)

    def test_the_ticket_in_hand_named_again_is_not_owed(self):
        # Fable audit 5, A: the node answers the early ask for round 1 with the ticket being searched (one live
        # ticket per miner, c09762ef). The drain lands after that ask: no new ticket may be drawn after it.
        from time import monotonic
        with tempfile.TemporaryDirectory() as folder:
            miner = Draining(folder, drain_at=SEARCH - LEAD + 1.0)
            log = []

            def node(anchor, script, number, **ignored):
                live = number - 1 if number > 0 and (number - 1) not in miner.published else number
                log.append((number, live, miner.draining.is_set()))
                return HEAD, {"ticket": f"{live}" * 64, "number": live}
            miner.miner.client.observe_planned_work = node
            stop = Event()
            Timer(40, stop.set).start()
            miner.miner._stream_gold_plans(ANCHOR, 0, None, stop.is_set, audit_handoff=miner.handoff,
                                           publish_report=miner.publish, observe_plan=None,
                                           submit_audit=lambda send: send(), prepare_during_search=miner.progress)
            ended_by_itself = not stop.is_set()
            stop.set()
        self.assertTrue(ended_by_itself)
        self.assertEqual([row for row in log if row[2] and row[1] != 0], [])  # no new ticket after the request
        self.assertEqual([name for name, _ in miner.events if name.startswith("search")], ["search 0"])
        self.assertEqual(miner.published, [0])

    # Fable audit 6, S3: a node that keeps one live ticket per miner whatever round is asked (the door's rule),
    # and draws a new one only once the live one is spent (its report staged).
    @staticmethod
    def identity_node(miner):
        node = {"live": None, "count": 0, "spent": set(), "log": [], "on_draw": None}

        def answer(anchor, script, number, **ignored):
            drawn = node["live"] is None or node["live"] in node["spent"]
            if drawn:
                node["live"], node["count"] = node["count"], node["count"] + 1
            node["log"].append((number, node["live"], drawn, miner.draining.is_set()))
            if drawn and node["on_draw"]:
                node["on_draw"](node["live"])
            return HEAD, {"ticket": f"{node['live']}" * 64, "number": node["live"]}
        return node, answer

    def run_identity(self, miner, publish, seconds=60):
        stop = Event()
        Timer(seconds, stop.set).start()
        miner.miner._stream_gold_plans(ANCHOR, 0, None, stop.is_set, audit_handoff=miner.handoff,
                                       publish_report=publish, observe_plan=None,
                                       submit_audit=lambda send: send(), prepare_during_search=miner.progress)
        ended_by_itself = not stop.is_set()
        stop.set()
        return ended_by_itself

    def test_a_reentry_behind_the_cursor_draws_no_new_ticket(self):
        # Fable audit 6, B1: report 0 is staged but its publication still retries (cursor file at round 0), ticket
        # 1 is genuinely drawn, a 2 s outage tears the stream down and the drain lands 1 s later. The re-entry asks
        # round 0 and is answered ticket 1: it is computed, and no ticket 2 is ever drawn.
        from light_ticket_cycle import WorkServiceUnavailable
        with tempfile.TemporaryDirectory() as folder:
            miner = Draining(folder, drain_at=None)
            node, answer = self.identity_node(miner)
            miner.miner.client.observe_planned_work = answer
            out, ok = {"at": None}, miner.miner.client.status

            def status(*args, **options):
                if out["at"] is not None and out["at"] <= monotonic() < out["at"] + 2.0:
                    raise WorkServiceUnavailable("outage")
                return ok()
            miner.miner.client.status = status

            def on_draw(ticket):
                if ticket == 1:
                    out["at"] = monotonic()
                    Timer(1.0, miner.draining.set).start()
            node["on_draw"] = on_draw

            def publish(anchor, number, work, root, announce=True):
                node["spent"].add(work["number"])
                miner.miner._report_staged(work["ticket"])
                if work["number"] == 0 and (out["at"] is None or monotonic() < out["at"] + 2.0):
                    raise WorkConnectionError("quote not ready")
                miner.published.append((number, work["number"]))
            ended_by_itself = self.run_identity(miner, publish)
        self.assertTrue(ended_by_itself)
        self.assertEqual([row for row in node["log"] if row[2] and row[3]], [])  # nothing drawn after the request
        self.assertIn(1, [ticket for _, ticket in miner.published])
        self.assertNotIn(2, [ticket for _, ticket in miner.published])

    def test_an_outage_before_the_request_still_publishes_the_ticket_in_hand(self):
        # Fable audit 6, B2: search 0 ends into a 6 s outage (status and publication), the stream is torn down with
        # report 0 unpublished, and the drain lands 1.5 s into the outage. Report 0 is published before leaving.
        from light_ticket_cycle import WorkServiceUnavailable
        with tempfile.TemporaryDirectory() as folder:
            miner = Draining(folder, drain_at=None)
            node, answer = self.identity_node(miner)
            miner.miner.client.observe_planned_work = answer
            out, ok = {"at": None}, miner.miner.client.status
            down = lambda: out["at"] is not None and out["at"] <= monotonic() < out["at"] + 6.0

            def status(*args, **options):
                if down():
                    raise WorkServiceUnavailable("outage")
                return ok()
            miner.miner.client.status = status
            inner = miner.miner.compute_planned

            def search(assignment, run_job, on_native_finished=None):
                result = inner(assignment, run_job, on_native_finished)
                if out["at"] is None:
                    out["at"] = monotonic()
                    Timer(1.5, miner.draining.set).start()
                return result
            miner.miner.compute_planned = search

            def publish(anchor, number, work, root, announce=True):
                if down():
                    raise WorkConnectionError("outage")
                node["spent"].add(work["number"])
                miner.published.append((number, work["number"]))
            ended_by_itself = self.run_identity(miner, publish)
        self.assertTrue(ended_by_itself)
        self.assertEqual([row for row in node["log"] if row[2] and row[3]], [])
        self.assertEqual([ticket for _, ticket in miner.published], [0])

    def outage(self, miner, seconds):
        """A network outage of the given length (node status and asks), started by calling the returned function."""
        from light_ticket_cycle import WorkServiceUnavailable
        box, ok = {"at": None}, miner.miner.client.status
        down = lambda: box["at"] is not None and box["at"] <= monotonic() < box["at"] + seconds

        def status(*args, **options):
            if down():
                raise WorkServiceUnavailable("outage")
            return ok()
        miner.miner.client.status = status

        def start():
            box["at"] = monotonic()
        return start, down, box

    def test_a_staged_report_then_an_outage_draws_no_new_ticket(self):
        # Fable audit 7, B1 (q2a): report 0 is staged (ticket 0 spent at the node) and a 2 s outage starts at that
        # instant, before ticket 1 is drawn; the drain lands 1 s later. The re-entry hands report 0 over from what
        # the miner holds (receipt handle), so the node is never asked again and draws nothing.
        from light_ticket_cycle import WorkServiceUnavailable
        with tempfile.TemporaryDirectory() as folder:
            miner = Draining(folder, drain_at=None)
            node, answer = self.identity_node(miner)
            start, down, box = self.outage(miner, 2.0)

            def ask(*args, **options):
                if down():
                    raise WorkServiceUnavailable("outage")
                return answer(*args, **options)
            miner.miner.client.observe_planned_work = ask

            def publish(anchor, number, work, root, announce=True):
                if down():
                    raise WorkConnectionError("outage")
                first = work["number"] not in node["spent"]
                node["spent"].add(work["number"])
                miner.miner._report_staged(work["ticket"])
                if work["number"] == 0 and first:
                    start()
                    Timer(1.0, miner.draining.set).start()
                    raise WorkConnectionError("outage right after staging")
                miner.published.append((number, work["number"]))
            ended_by_itself = self.run_identity(miner, publish)
        self.assertTrue(ended_by_itself)
        self.assertEqual([row for row in node["log"] if row[2] and row[3]], [])  # nothing drawn after the request
        self.assertNotIn(1, [ticket for _, ticket in miner.published])

    def test_two_unpublished_reports_draw_no_new_ticket(self):
        # Fable audit 7, B1 (q2b): report 0 staged and retrying, ticket 1 drawn and computed, a 2 s outage at the
        # end of search 1, the drain 1 s into it: two reports wait. Both are handed over; ticket 2 is never drawn.
        with tempfile.TemporaryDirectory() as folder:
            miner = Draining(folder, drain_at=None)
            node, answer = self.identity_node(miner)
            miner.miner.client.observe_planned_work = answer
            start, down, box = self.outage(miner, 2.0)
            inner = miner.miner.compute_planned

            def search(assignment, run_job, on_native_finished=None):
                result = inner(assignment, run_job, on_native_finished)
                if assignment["number"] == 1 and box["at"] is None:
                    start()
                    Timer(1.0, miner.draining.set).start()
                return result
            miner.miner.compute_planned = search

            def publish(anchor, number, work, root, announce=True):
                node["spent"].add(work["number"])
                miner.miner._report_staged(work["ticket"])
                if work["number"] == 0 and (box["at"] is None or monotonic() < box["at"] + 2.0):
                    raise WorkConnectionError("quote not ready")
                miner.published.append((number, work["number"]))
            ended_by_itself = self.run_identity(miner, publish)
        self.assertTrue(ended_by_itself)
        self.assertEqual([row for row in node["log"] if row[2] and row[3]], [])
        self.assertNotIn(2, [ticket for _, ticket in miner.published])
        self.assertIn(1, [ticket for _, ticket in miner.published])

    def test_a_ticket_whose_hour_ended_is_owed_no_more(self):
        # Fable audit 7, B2 (q2c), no outage: ticket 1 goes back to the pool after its hour (an ordinary event for a
        # slow miner), ticket 2 is computed normally and the drain lands 0.5 s into it. Ticket 1 is not owed any
        # more, so no ticket 3 is drawn after the request.
        from light_ticket_cycle import TicketHourOver
        with tempfile.TemporaryDirectory() as folder:
            miner = Draining(folder, drain_at=None)
            node, answer = self.identity_node(miner)
            miner.miner.client.observe_planned_work = answer
            inner = miner.miner.compute_planned

            def search(assignment, run_job, on_native_finished=None):
                if assignment["number"] == 1:
                    node["spent"].add(1)  # its hour is over at the node
                    raise TicketHourOver("The ticket went back to the pool after its hour")
                if assignment["number"] == 2:
                    Timer(0.5, miner.draining.set).start()
                return inner(assignment, run_job, on_native_finished)
            miner.miner.compute_planned = search

            def publish(anchor, number, work, root, announce=True):
                node["spent"].add(work["number"])
                miner.miner._report_staged(work["ticket"])
                miner.published.append((number, work["number"]))
            ended_by_itself = self.run_identity(miner, publish)
        self.assertTrue(ended_by_itself)
        self.assertEqual([row for row in node["log"] if row[2] and row[3]], [])
        self.assertEqual([ticket for _, ticket in miner.published], [0, 2])
        self.assertEqual(miner.miner._owed, {})

    def test_a_report_set_aside_is_published_before_leaving(self):
        # Fable audit 5, B: a publication outage sets report 0 aside; the drain lands during a later ticket.
        # The drained loop must wait for the set-aside report (bounded by its hour E) before it returns.
        import threading
        from time import monotonic
        from light_work_client import WorkConnectionError
        with tempfile.TemporaryDirectory() as folder:
            miner = Draining(folder, drain_at=None, rounds=9)
            miner.progress = None
            start = monotonic()

            def publish(anchor, number, work, root, announce=True):
                if monotonic() - start < 46.0:
                    raise WorkConnectionError("outage")
                miner.published.append(number)
            Timer(29.0, miner.draining.set).start()
            stop = Event()
            Timer(120, stop.set).start()
            miner.miner._stream_gold_plans(ANCHOR, 0, None, stop.is_set, audit_handoff=miner.handoff,
                                           publish_report=publish, observe_plan=None,
                                           submit_audit=lambda send: send(), prepare_during_search=None)
            ended_by_itself = not stop.is_set()
            alive = [t.name for t in threading.enumerate() if t.name.startswith("report-set-aside")]
            published = sorted(miner.published)
            stop.set()
        self.assertTrue(ended_by_itself)
        self.assertEqual(alive, [])
        self.assertIn(0, published)

    def test_the_legacy_path_leaves_cleanly(self):
        # Fable audit 5, C: stream_planned called directly (follow_gold_plan=False); the drain lands while the
        # ask for the next ticket fails. DrainComplete must not escape: ticket 0 is published, then it returns.
        import light_ticket_cycle as cycle
        from time import sleep
        with tempfile.TemporaryDirectory() as folder:
            miner = Draining(folder, drain_at=None)
            real = miner.miner.client.observe_planned_work

            def observe(anchor, script, number, **options):
                if number == 1:
                    miner.draining.set()
                    sleep(0.5)
                    raise cycle.WorkServiceUnavailable("door busy")
                return real(anchor, script, number, **options)
            miner.miner.client.observe_planned_work = observe
            stop = Event()
            Timer(30, stop.set).start()
            miner.miner.stream_planned(ANCHOR, 0, None, stop.is_set, audit_handoff=None, publish_report=miner.publish)
            ended_by_itself = not stop.is_set()
            stop.set()
        self.assertTrue(ended_by_itself)
        self.assertEqual(miner.published, [0])

    def test_without_drain_the_loop_goes_on(self):
        with tempfile.TemporaryDirectory() as folder:
            miner = Draining(folder, drain_at=None, rounds=2).run()
        self.assertEqual(miner.published, [0, 1])


if __name__ == "__main__":
    unittest.main(verbosity=2)
