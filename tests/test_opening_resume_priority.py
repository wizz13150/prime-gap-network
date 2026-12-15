"""Restart exactly between an accepted opening and the owner's next work exchange."""
from pathlib import Path
import json
import sys
import tempfile
from types import SimpleNamespace
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_open_audit_rotation as q


class Reopen(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        (self.root / "compact-audits").mkdir()
        self.file = self.root / "compact-audits" / "open-scan.cursor"
        self.signals = []
        self.rows = [q.record(i) for i in range(35)]
        self.archive = q.record(100, "archive")
        self.target = 34
        self.request_opening = True
        self.expected_report = None
        self.reject_work = self.reject_open = False
        self.open_calls = []
        self.restart()

    def restart(self):
        cycle = SimpleNamespace(client=SimpleNamespace(genesis=q.CHAIN), script="owner",
                                outbox=SimpleNamespace(root=self.root), _report_state_lock=None)
        handoff = q.CompactAuditHandoff(cycle, None, None, self.signals.append)
        handoff._active = lambda: iter(self.rows)
        handoff._archive_candidate = lambda head: self.archive

        def exchange(head, action, body):
            self.assertEqual(action, "work")
            reports = body["reports"]
            page = {r["range"]: r["ticket"] for r in reports}
            self.assertLessEqual(len(reports), 8)
            self.assertEqual(len(reports), len(page))
            self.pages.append(page)
            if self.reject_work:
                raise q.WorkServiceUnavailable("moved")
            if self.request_opening and self.target in page:
                # A draw is for one exact proof. M5 presents other versions of
                # that request too, including a displaced active copy.
                if self.expected_report is not None:
                    offered = next(r for r in reports if r["range"] == self.target)
                    expected = self.expected_report
                    if (offered["count_root"], offered["scientific_root"], offered["ticket"], offered["round"]) != (
                            expected.count_root, expected.scientific_root, expected.assigned_ticket, expected.round_index):
                        return {}
                return dict(challenger="c", open=[dict(request=q.key(self.target), beacon="b")])
            return {}

        def opened(head, state, report, beacon, challenger):
            self.assertEqual((beacon, challenger), ("b", "c"))
            if self.reject_open:
                raise q.WorkServiceUnavailable("not accepted")
            self.open_calls.append((head, report.request))

        handoff._open_audit_exchange = exchange
        handoff._open_own_gold = opened
        self.worker = handoff

    def turn(self, head="head"):
        self.pages = []
        self.assertEqual(self.worker.open_audit_round(head), ())
        self.assertTrue(self.pages)
        self.tickets = self.pages[0]
        return list(self.tickets)

    def before_stop(self):
        # Request 34 now reaches the node on the last page of the very first round.
        self.turn()
        self.assertEqual([x for page in self.pages for x in page if x != 100], list(range(35)))
        self.restart()

    def test_exact_active_report_reconsulted_once(self):
        self.before_stop()
        self.assertEqual(self.open_calls, [("head", q.key(34))])
        # Only the first page advanced the waiting cursor before shutdown.
        self.assertEqual(self.turn(), [34, *range(7, 13), 100])
        self.assertEqual(self.open_calls, [("head", q.key(34))]*2)
        self.request_opening = False  # The restarted service has retained this fresh opening.
        self.assertEqual(self.turn()[:6], list(range(13, 19)))
        self.assertNotIn("hint", json.loads(self.file.read_bytes()))

    def test_report_changed(self):
        self.expected_report = self.rows[34][2]
        self.before_stop()
        before = self.file.read_bytes()
        for field in ("count_root", "scientific_root", "assigned_ticket", "round_index"):
            with self.subTest(field=field):
                self.rows[34] = q.record(34)
                setattr(self.rows[34][2], field, "other")
                self.file.write_bytes(before)
                self.restart()
                self.assertEqual(self.turn(), [*range(7, 14), 100])
                self.assertIn(34, self.pages[-1])
                self.assertNotIn("hint", json.loads(self.file.read_bytes()))
                self.assertEqual(self.open_calls, [("head", q.key(34))])

    def test_new_head_needs_fresh_work(self):
        self.before_stop()
        self.assertIn(34, self.turn("later"))
        self.assertEqual(self.open_calls, [("head", q.key(34)), ("later", q.key(34))])

    def test_new_head_can_refuse(self):
        self.before_stop()
        self.request_opening = False
        self.assertIn(34, self.turn("branch"))
        self.assertEqual(self.open_calls, [("head", q.key(34))])
        self.assertNotIn("hint", json.loads(self.file.read_bytes()))

    def test_no_service_authorization_no_opening(self):
        self.before_stop()
        self.request_opening = False
        self.assertIn(34, self.turn())
        self.assertEqual(self.open_calls, [("head", q.key(34))])
        self.assertNotIn("hint", json.loads(self.file.read_bytes()))

    def test_lost_work_keeps_hint(self):
        self.before_stop()
        before = self.file.read_bytes()
        self.reject_work = True
        self.assertIn(34, self.turn())
        self.assertEqual(self.file.read_bytes(), before)
        self.reject_work = False
        self.assertIn(34, self.turn())

    def test_disappeared_or_foreign_active_not_resurrected(self):
        self.before_stop()
        self.rows.pop()
        self.assertEqual(self.turn(), [*range(7, 14), 100])
        self.assertEqual(self.open_calls, [("head", q.key(34))])

    def test_rejected_opening_has_no_scheduling_effect(self):
        self.reject_open = True
        self.before_stop()
        self.assertEqual(self.turn(), [*range(7, 14), 100])
        self.assertFalse(self.open_calls)

    def test_archive_collision_defers_other_identity_once(self):
        self.before_stop()
        self.archive = q.record(34, "different")
        self.turn()
        self.assertEqual(self.tickets[34], "active")
        self.assertEqual(self.open_calls, [("head", q.key(34))]*2)
        self.assertNotIn("hint", json.loads(self.file.read_bytes()))
        self.restart()
        self.request_opening = False
        self.turn()
        self.assertEqual(self.tickets[34], "different")

    def test_archive_precedes_conflicting_active_after_archive_opened(self):
        self.archive = q.record(0, "archive")
        self.expected_report = self.archive[2]
        self.target = 0
        self.turn()
        self.assertEqual(self.tickets[0], "archive")
        self.restart()
        self.turn()
        self.assertEqual(self.tickets[0], "archive")
        self.assertEqual(self.pages[1][0], "active")
        self.assertEqual(self.open_calls, [("head", q.key(0))] * 2)
        self.assertNotIn("hint", json.loads(self.file.read_bytes()))
        self.restart()
        self.turn()
        self.assertEqual(self.tickets[0], "active")

    def test_altered_archive_loses_priority(self):
        self.archive = q.record(0, "old")
        self.target = 0
        self.turn()
        self.archive = q.record(0, "new")
        self.restart()
        self.request_opening = False
        self.turn()
        self.assertEqual(self.tickets[0], "active")

    def test_damaged_hint_is_ignored_without_losing_position(self):
        self.target = 6
        self.turn()
        cursor = json.loads(self.file.read_bytes())
        self.file.write_text(json.dumps(dict(cursor, hint=["wrong"])))
        self.restart()
        self.assertEqual(self.turn(), [*range(7, 14), 100])
        self.assertFalse(self.signals)

    def test_every_consultation_restarts_all_active_still_move(self):
        seen = set()
        self.target = 6
        for _ in range(8):
            self.restart()
            seen.update(self.turn())
        self.assertEqual(seen, {*range(35), 100})
