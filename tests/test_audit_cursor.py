"""Keep the waiting scan moving across restarts without assuming settlement."""
from pathlib import Path
import json
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_open_audit_rotation as q


class Resume(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        (self.root / "compact-audits").mkdir()
        self.file = self.root / "compact-audits" / "open-scan.cursor"
        self.signals = []

    def node(self, size=17, *, owner="owner", archive=None):
        cycle = SimpleNamespace(client=SimpleNamespace(genesis=q.CHAIN), script=owner,
                                outbox=SimpleNamespace(root=self.root), _report_state_lock=None)
        handoff = q.CompactAuditHandoff(cycle, None, None, self.signals.append)
        handoff._active = lambda: iter(q.record(i) for i in range(size))
        handoff._archive_candidate = lambda head: archive
        def exchange(head, action, body):
            self.assertEqual(action, "work")
            page = [r["range"] for r in body["reports"]]
            self.assertLessEqual(len(page), 8)
            if self.first is None:  # Only the first work page advances the rotation.
                self.first = page
            return {}
        handoff._open_audit_exchange = exchange
        return handoff

    def ask(self, node):
        self.first = None
        self.assertEqual(node.open_audit_round("head"), ())
        self.assertIsNotNone(self.first)
        return self.first

    def test_restart_each_page(self):
        ids = [n for _ in range(24) for n in self.ask(self.node(168, archive=q.record(999))) if n != 999]
        self.assertEqual(ids, list(range(168)))
        self.assertEqual(self.ask(self.node(168)), list(range(8)))

    def test_incomplete_exchange_no_advance(self):
        self.ask(self.node())
        before = self.file.read_bytes()
        node = self.node()
        with patch.object(node, "_open_audit_exchange", side_effect=q.WorkServiceUnavailable("moved")):
            self.assertEqual(node.open_audit_round("head"), ())
        self.assertEqual(self.file.read_bytes(), before)
        self.assertEqual(self.ask(self.node()), list(range(8,16)))

    def test_archive_collision_does_not_skip_waiting_copy(self):
        self.assertIn(0, self.ask(self.node(archive=q.record(0, "archive"))))
        self.assertIn(0, self.ask(self.node()))

    def test_same_archive_and_restart_before_every_page(self):
        visited = set()
        for _ in range(7):
            visited.update(self.ask(self.node(35, archive=q.record(0, "archive"))))
        self.assertEqual(visited, set(range(35)))

    def test_invalid_or_foreign_cursor(self):
        for row in (b"{", json.dumps(dict(genesis=q.CHAIN, owner="other", after=q.key(8))).encode(),
                    json.dumps(dict(genesis="ab"*32, owner="owner", after=q.key(8))).encode()):
            self.file.write_bytes(row)
            self.assertEqual(self.ask(self.node()), list(range(8)))

    def test_disk_unavailable_preserves_in_memory_progress(self):
        node = self.node()
        with patch("compact_audit_worker.atomic_bytes", side_effect=OSError("busy")):
            self.assertEqual(self.ask(node), list(range(8)))
            self.assertFalse(self.file.exists())
        self.assertEqual(self.ask(node), list(range(8,16)))
        self.assertTrue(self.signals)
        self.assertEqual(self.ask(self.node())[0], 16)

    def test_no_write_when_every_active_record_fits(self):
        self.assertEqual(self.ask(self.node(8)), list(range(8)))
        self.assertFalse(self.file.exists())
