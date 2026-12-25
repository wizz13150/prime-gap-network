"""Ownership-specific acknowledgements. No network or real profile."""
from pathlib import Path
import sys
import unittest
from threading import Lock
from types import SimpleNamespace

SOURCE = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(SOURCE / name) for name in ("src/engine/gold", "src/engine/runtime_host", "src/protocol")]

from compact_audit_worker import CompactAuditHandoff, OpenAuditJob
from light_work_client import WorkServiceUnavailable, WorkConnectionError


class AnswerAck(unittest.TestCase):
    def exercise(self, replies, queued=False):
        subject = "12" * 32
        job = OpenAuditJob(SimpleNamespace(subject=subject, audit=SimpleNamespace(report=SimpleNamespace(range_number=219))), {})
        heads = iter(("21" * 32, "22" * 32))
        events, calls, pending = [], [], []
        cycle = SimpleNamespace(client=SimpleNamespace(genesis="ab" * 32), _report_state_lock=Lock(),
                                note_completed_computation=lambda: None, _ready_head=lambda: next(heads))
        handoff = CompactAuditHandoff(cycle, None, None, events.append)
        handoff.answer_open_audit = lambda *a: [
            dict(slot=k, counts=[1, 2, 3, 4], signature="unused") for k in (0, 1)]

        def exchange(head, action, body):
            self.assertEqual((action, body["request"]), ("answer", subject))
            calls.append(head)
            item = replies[len(calls) - 1]
            if isinstance(item, Exception):
                raise item
            return item

        handoff._open_audit_exchange = exchange
        result = handoff.compute(job, submit=pending.append if queued else None)
        if queued:
            self.assertEqual(len(pending), 1)
            self.assertTrue(result)  # queued, no acknowledgement yet
            self.assertFalse(events)
            result = pending.pop()()
        self.assertEqual(len(calls), len(replies))
        return result, events

    def test_refused_or_wrong_reply(self):
        for queued in (False, True):
            for bad in (False, 1, None, "true"):
                with self.subTest(queued=queued, bad=bad):
                    ok, events = self.exercise([dict(request="12" * 32, accepted=bad)], queued)
                    self.assertIs(ok, False)
                    self.assertIn("declined" if bad is False else "unconfirmed", events[0])
            for bad in ({}, None, dict(request="23" * 32, accepted=True), WorkConnectionError("private text")):
                with self.subTest(queued=queued, bad=bad):
                    ok, events = self.exercise([bad], queued)
                    self.assertIs(ok, False)
                    self.assertIn("unconfirmed", events[0])
                    self.assertNotIn("private", events[0])
                    self.assertNotIn("retained", events[0])

    def test_only_one_head_retry(self):
        ack = dict(request="12" * 32, accepted=True)
        for queued in (False, True):
            for replies in ([ack], [WorkServiceUnavailable('head moved'), ack]):
                self.assertEqual(self.exercise(replies, queued), (True, []))
            ok, events = self.exercise([WorkServiceUnavailable('head moved'), WorkServiceUnavailable('head moved')], queued)
            self.assertIs(ok, False)
            self.assertIn("unconfirmed", events[0])


    def test_closed_status_does_not_change_delivery(self):
        import contextlib
        import io
        import desktop_light_worker
        closed = io.StringIO()
        closed.close()
        with contextlib.redirect_stdout(closed):
            desktop_light_worker.status("answer declined")
        circular = []
        circular.append(circular)
        with self.assertRaises(ValueError):
            desktop_light_worker.status("bad payload", data=circular)
        sink = io.StringIO()
        with contextlib.redirect_stdout(sink):
            desktop_light_worker.status("status restored")
        self.assertIn("status restored", sink.getvalue())
