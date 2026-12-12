"""A displaced report must remain available when its original branch returns."""
import json
from pathlib import Path
import sys
import tempfile
from threading import RLock
from types import SimpleNamespace
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_open_audit_rotation as q


class Superseded(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.folder = self.root / "compact-audits"
        self.folder.mkdir()
        self.owner = "0014" + "12"*20
        self.request = q.key(32)
        cycle = SimpleNamespace(client=SimpleNamespace(genesis=q.CHAIN), script=self.owner,
                                outbox=SimpleNamespace(root=self.root), _report_state_lock=RLock())
        self.handoff = q.CompactAuditHandoff(cycle,None,None,lambda msg:None)
        self.state = dict(genesis=q.CHAIN, owner=self.owner, request=self.request, range=2,
                          round=0, count_root=q.key(8), scientific_root=q.key(9), ticket=q.key(10),
                          report_root=q.key(11), early_proof=True, assigned_ticket="01")
        self.active = self.folder / (self.request + ".json")

    def test_exact_record_reappears_for_a_draw_only(self):
        self.active.write_bytes(json.dumps(self.state).encode())
        path, state, report = next(self.handoff._active())
        other = SimpleNamespace(confirmed=dict(height=20, block=q.key(99)), head_height=26)
        self.handoff._set_aside(path, state, report, other)
        self.assertFalse(self.active.exists())
        kept = self.folder / (self.active.name+".superseded-"+q.key(99))
        self.assertTrue(kept.is_file())
        original = kept.read_bytes()
        self.assertEqual(list(self.handoff._archives(self.root)), [(kept, state, report)])
        requested = []
        def check(head, action, body):
            requested.append((action, [r["request"] for r in body["reports"]]))
            return {}
        self.handoff._open_audit_exchange = check
        self.assertEqual(self.handoff.open_audit_round("head"), ())
        self.assertEqual(requested, [("work", [self.request])])
        self.assertEqual(kept.read_bytes(), original)
        self.assertFalse(self.active.exists())

    def test_invalid_archive_ignored(self):
        for suffix, changes in (("x"*64, {}), (q.key(7)+".pending", {}),
                                (q.key(7), dict(owner="11")), (q.key(7), dict(request=q.key(9))),
                                (q.key(7), dict(early_proof=None)), (q.key(7), dict(genesis=q.key(8)))):
            target = self.folder / (self.active.name+".superseded-"+suffix)
            target.write_bytes(json.dumps(dict(self.state,**changes)).encode())
            self.assertEqual(list(self.handoff._archives(self.root)), [])
