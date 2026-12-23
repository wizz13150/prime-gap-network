"""18 Dec 2026, private bench lot131i-4h (Beta 131, lot d2117ee1): the GPU stopped up to 14 s between two tickets.

Alex: « 14 sec ? C'est énorme ! Il faut améliorer ça, ça ne doit jamais excéder une ou deux secondes. »

Measured in the passage (49 pauses of 2 s or more, three miners): the node keeps a miner's ticket until its report
is staged (one live ticket per miner, never two ahead), so the next ticket, asked about 12 s before the search ends,
is the very ticket being searched. The loop then replayed that ticket with nothing to compute, and the second replay
asked the relays for audits again and waited for a whole look (one exchange per retained report), before it could
ask for the real next ticket. That look grew with the retained reports: 0.6 s after a ticket in the first half
hour, 2.2 s after one hour, 14 s when a block arrived during it.

The ticket loop now waits for the report it has just handed over to be staged, asks once more for the next ticket,
and starts it with the relay look asked for during the search (3641b451, 7 Dec 2026). The node's rule is unchanged:
the next ticket is drawn only after the report of the previous one is staged.

Run against another copy of the engine: PGN_GOLD_SOURCE=<folder> python test_pause_entre_deux_tickets.py
"""
from contextlib import contextmanager
import os
from pathlib import Path
import sys
import tempfile
from threading import Event, Lock, Timer
from time import monotonic, sleep
from types import SimpleNamespace
import unittest
from unittest import mock

SOURCE = Path(os.environ.get("PGN_GOLD_SOURCE") or Path(__file__).resolve().parents[1] / "src/engine/gold")
sys.path[:0] = [str(SOURCE), str(SOURCE.parents[1] / "protocol"), str(SOURCE.parent / "runtime_host")]

from compact_audit_worker import CompactAuditHandoff  # noqa: E402
import light_ticket_cycle as cycle  # noqa: E402
import light_work_client as client  # noqa: E402

GENESIS = client.PRIVATE_FRESH_GOLD_GENESIS
ANCHOR, HEAD = GENESIS, "a" * 64
ACTOR = "5120" + "1" * 64
# One relay look (lot131i: about 1 to 2 s after an hour, one exchange per retained report).
LOOK = 1.5
# The node stages a report this long after it is handed over (lot131i: about 1 s).
STAGE = 0.5
# The next ticket is asked for this long before the search ends: 12 s in production, more than the 5 s between two
# forced relay looks, so that the throttle does not hide the wait.
LEAD = 6.0
SEARCH = 7.0


class Node:
    """The node's own store, as relay_self_reservations: the same ticket until its report is staged."""

    def __init__(self):
        self.lock, self.number, self.current = Lock(), -1, None
        self.staged, self.drawn = {}, {}

    def observe(self, anchor, script, number, **ignored):
        with self.lock:
            if self.current is None or self.current in self.staged:
                self.number += 1
                self.current = f"{self.number:064x}"
                self.drawn[self.current] = monotonic()
            return HEAD, {"ticket": self.current, "number": int(self.current, 16)}

    def stage(self, ticket):
        sleep(STAGE)
        with self.lock:
            self.staged.setdefault(ticket, monotonic())


class Miner:
    """A real ticket loop and a real audit handoff; only the node, the relays and the GPU are fakes."""
    last = 1  # the loop ends as this ticket begins

    def __init__(self, folder, *, stage=None, audit_from=None):
        self.node, self.events, self.looks, self.lock = Node(), [], [], Lock()
        self.stage = stage or self.node.stage
        self.searched, self.done = set(), Event()
        self.audit_from, self.audit_given = audit_from, False
        work = mock.Mock(genesis=GENESIS)
        work.observe_planned_work = self.node.observe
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

    def note(self, what):
        with self.lock:
            self.events.append((what, monotonic()))

    def at(self, what):
        return next(moment for name, moment in self.events if name == what)

    def look(self, cancelled, *, expected_head=None):
        started = monotonic()
        sleep(LOOK)
        self.looks.append((started, monotonic()))
        return None

    def take(self, cancelled, limit, prepared, *, expected_head=None):
        if self.audit_from is not None and not self.audit_given and self.looks[-1][0] >= self.audit_from():
            self.audit_given = True
            return (SimpleNamespace(expires_at=None),)
        return ()

    def search(self, assignment, run_job, on_native_finished=None):
        number = assignment["number"]
        if assignment["ticket"] in self.searched:
            # Its report is retained: compute_planned seals nothing and runs no GPU.
            self.note(f"replay {number}")
            return assignment, "root"
        self.searched.add(assignment["ticket"])
        self.note(f"search {number}")
        if number == self.last:
            self.done.set()
            return assignment, "root"
        sleep(SEARCH)
        self.note(f"end {number}")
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
        self.stage(work["ticket"])

    def run(self):
        self.miner.stream_planned(ANCHOR, 0, None, self.done.is_set, audit_handoff=self.handoff,
                                  publish_report=self.publish, follow_gold_plan=True,
                                  prepare_during_search=self.prepare_before_end)
        return self


class NextTicketRightAfterTheReport(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with tempfile.TemporaryDirectory() as folder:
            cls.miner = Miner(folder).run()

    def test_the_gpu_waits_only_for_the_report_to_be_staged(self):
        idle = self.miner.at("search 1") - self.miner.at("end 0")
        print(f"\nGPU idle between two tickets (report staged in {STAGE} s, relay look {LOOK} s): {idle:.2f} s")
        self.assertLess(idle, STAGE + 0.4, "the GPU waited for a relay look behind the ticket it had just searched")

    def test_the_ticket_just_searched_is_not_replayed(self):
        self.assertEqual([name for name, _ in self.miner.events if name.startswith("replay")], [])

    def test_the_next_ticket_is_drawn_only_after_the_report_is_staged(self):
        # A card with one worker number holds one live ticket. Alex, 16 Dec 2026: one ticket reserved ahead, not two;
        # a card with two numbers does so (test_ticket_d_avance).
        first, second = sorted(self.miner.node.drawn, key=self.miner.node.drawn.get)[:2]
        self.assertGreaterEqual(self.miner.node.drawn[second], self.miner.node.staged[first])


class ReportNotStaged(unittest.TestCase):
    def test_a_report_the_node_does_not_stage_never_holds_the_loop(self):
        # The node keeps the ticket while it refuses the report: the loop goes on as before (it replays the
        # ticket and serves audits meanwhile) instead of waiting for a stage that does not come.
        with tempfile.TemporaryDirectory() as folder:
            slow = []

            def stage(ticket):
                if not slow:
                    slow.append(ticket)
                    sleep(3.0)  # the first report is staged only after 3 s
                miner.node.stage(ticket)

            miner = Miner(folder, stage=stage)
            with mock.patch.object(cycle, "STAGED_WAIT_SECONDS", 1.0, create=True):
                miner.run()
        self.assertTrue(any(name.startswith("replay") for name, _ in miner.events))
        self.assertGreaterEqual(miner.at("search 1"), miner.node.staged[f"{0:064x}"])


class AuditStillBeforeTheNextTicket(unittest.TestCase):
    def test_an_audit_found_during_the_search_runs_before_the_next_ticket(self):
        # 3641b451: an audit the relays hold runs before the next ticket, not a whole search later.
        with tempfile.TemporaryDirectory() as folder:
            box = {"from": float("inf")}
            miner = Miner(folder, audit_from=lambda: box["from"])
            original = miner.search

            def search(assignment, run_job, on_native_finished=None):
                if assignment["number"] == 0 and assignment["ticket"] not in miner.searched:
                    box["from"] = monotonic() + 0.5  # offered just before the look asked during the search
                return original(assignment, run_job, on_native_finished)

            miner.miner.compute_planned = search
            miner.run()
        names = [name for name, _ in miner.events]
        self.assertIn("audit", names)
        self.assertLess(names.index("audit"), names.index("search 1"), "the audit waited behind the next ticket")


if __name__ == "__main__":
    unittest.main(verbosity=2)
