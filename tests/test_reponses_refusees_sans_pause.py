"""17 Dec 2026, a tester's full node on chain 551f12d3: the GPU stopped about two minutes between two tickets.

An audit answer the node refuses is sent again for a minute (autonomous_rounds, perform). Answers left one by one,
and with six of them waiting the ticket loop waited for the oldest before it drew the next ticket: nothing was
searched meanwhile. An answer, refused or slow, never holds the ticket loop nor the answers after it."""
from pathlib import Path
import sys
import tempfile
import threading
import time
from types import SimpleNamespace
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_opening_place as public  # noqa: E402
import test_expired_self_reports as exp  # noqa: E402
from compact_audit_worker import CompactAuditHandoff  # noqa: E402
from light_ticket_cycle import LightTicketCycle  # noqa: E402
from test_d40_reprise import report  # noqa: E402

TICKETS = 4
HELD = 8.0  # seconds an unanswered send lasts here (50 s for a refused answer)
WIDTH = 250_000_000_000_000


class RefusedAnswersNeverStopTheGpu(unittest.TestCase):
    def cycle(self, client=None):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        return LightTicketCycle(client, actor="offline", actor_script=public.OTHER,
                                sign=lambda m: public.stand_in(public.OTHER, m), state=Path(tmp.name),
                                verify=lambda *a: True)

    def test_a_waiting_answer_holds_neither_the_caller_nor_the_next_answers(self):
        release, fresh = threading.Event(), threading.Event()
        self.addCleanup(release.set)
        handoff = SimpleNamespace(replay_pending_replies=lambda stopping: None)
        with self.cycle()._audit_sender(lambda: False, handoff) as submit:
            started = time.monotonic()
            for _ in range(5):
                submit(lambda: release.wait(HELD))
            submit(fresh.set)
            self.assertTrue(fresh.wait(HELD / 2), "a new answer waits behind the refused ones")
            for _ in range(5):
                submit(lambda: release.wait(HELD))
            self.assertLess(time.monotonic() - started, HELD / 2, "the ticket loop waits for a refused answer")
            release.set()

    def test_four_tickets_are_searched_while_every_answer_is_refused(self):
        drawn, lock = SimpleNamespace(number=20, piece=None, staged=set()), threading.Lock()
        status = dict(ready=True, head_hash=public.TIP, head_height=18, ticket_plan={"anchor": exp.ANCHOR})
        searches, given_up, finished, released = [], [], threading.Event(), threading.Event()
        self.addCleanup(released.set)

        def observe(anchor, script, number, check_head, **ignored):
            """As the node's own store: the same reservation until its report is staged."""
            check_head(status)
            with lock:
                if drawn.piece is None or drawn.piece.range in drawn.staged:
                    drawn.number += 1
                    drawn.piece = exp.reservation(drawn.number, public.OTHER, issued=int(time.time()))
                piece = drawn.piece
            start = 150_000_000_000_000_000_000 + piece.range * WIDTH
            return public.TIP, dict(start=str(start), end=str(start + WIDTH), target_numerator="29",
                                    target_denominator="1", ticket=piece.ticket_hex(), request_id=piece.request,
                                    assigned_ticket=piece.lease_wire(), range=piece.range, issued_round=0)

        cycle = self.cycle(SimpleNamespace(door_dialogue=True, genesis=public.CHAIN, status=lambda: status,
                                           observe_planned_work=observe))
        audit = CompactAuditHandoff(cycle, lambda partitions: [], cycle.verify, lambda note: None)
        audit.request_lookup = lambda **k: None
        audit.prepare_audits = lambda *args: [SimpleNamespace(expires_at=None)] * 3
        audit.replay_pending_replies = lambda stopping: None

        def refused():
            if not released.wait(HELD):
                given_up.append(len(searches))

        audit.compute = lambda planned, submit=None, following=None: submit(refused)

        def search(ticket):
            time.sleep(0.2)  # the lookup for the next ticket's audits ends during the search
            searches.append(ticket["ticket_id"])
            if len(searches) == TICKETS:
                finished.set()
                released.set()
            return report(ticket)

        def publish(anchor, number, work, root, announce=True):
            with lock:
                drawn.staged.add(int(work["range"]))

        cycle.stream_planned(exp.ANCHOR, 0, search, finished.is_set, audit_handoff=audit, publish_report=publish,
                             follow_gold_plan=True)
        self.assertEqual(len(set(searches)), TICKETS)
        self.assertEqual(given_up, [], "the GPU stayed idle until a refused answer was given up")


if __name__ == "__main__":
    unittest.main()
