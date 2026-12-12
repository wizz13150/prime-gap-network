"""A valid active report must remain visible alongside an unreadable neighbour."""
from pathlib import Path
import json
import sys
import tempfile
from types import SimpleNamespace
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_open_audit_rotation as q


class LocalRead(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        root = Path(tmp.name)
        self.folder = root / "compact-audits"
        self.folder.mkdir()
        self.owner = "0014" + "ab"*20
        self.cycle = SimpleNamespace(client=SimpleNamespace(genesis=q.CHAIN), script=self.owner,
                                     outbox=SimpleNamespace(root=root), _report_state_lock=None)
        self.notices = []
        self.worker = q.CompactAuditHandoff(self.cycle, None, None, self.notices.append)
        def exchange(head, action, body):
            self.assertEqual(action, "work")
            self.seen = [r["range"] for r in body["reports"]]
            return {}
        self.worker._open_audit_exchange = exchange
        self.file(2).write_bytes(self.record(2))

    def file(self, i):
        return self.folder / (q.key(i)+".json")

    def record(self, i, **changes):
        row = dict(genesis=q.CHAIN, owner=self.owner, request=q.key(i), range=i, round=0,
                   count_root=q.key(8), scientific_root=q.key(9), early_proof=True, assigned_ticket="01")
        return json.dumps(dict(row, **changes)).encode()

    def ask(self):
        self.seen = None
        self.assertEqual(self.worker.open_audit_round("head"), ())
        return self.seen

    def test_partial_both_sides_then_repair(self):
        self.file(1).write_bytes(b"{")
        self.file(3).write_bytes(b"x"*16385)
        self.assertEqual(self.ask(), [2])
        self.assertEqual(self.file(1).read_bytes(), b"{")
        self.assertEqual(self.file(3).stat().st_size, 16385)
        self.assertEqual(len(self.notices), 1)
        self.file(1).write_bytes(self.record(1))
        self.file(3).write_bytes(self.record(3))
        self.assertEqual(set(self.ask()), {1,2,3})
        self.assertEqual(len(self.notices), 1)

    def test_unrelated_records_never_served(self):
        for invalid in (self.record(1, owner="0014"+"cd"*20), self.record(1, genesis=q.key(11)),
                        self.record(9), self.record(1, count_root="00"*32), b"[]", b"{}"):
            self.file(1).write_bytes(invalid)
            self.assertEqual(self.ask(), [2])
            self.assertEqual(self.file(1).read_bytes(), invalid)

    def test_legacy_scan_still_fails_closed(self):
        self.cycle.client.genesis = q.key(1)
        self.file(1).write_bytes(b"{")
        with self.assertRaises(ValueError):
            list(self.worker._active())
