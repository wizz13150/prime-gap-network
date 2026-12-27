"""The beta 151 worker can archive and recover a report annotated by SOL-30."""

from hashlib import sha256
from pathlib import Path
import subprocess
import sys
import tempfile
from threading import Lock
from types import ModuleType, SimpleNamespace
import unittest

import compact_audit_worker as current


ROOT = Path(__file__).resolve().parents[1]
BETA_SOURCE = "c42c88bd:src/engine/gold/compact_audit_worker.py"
GENESIS = "551f12d3bf09cd5a48522b80be1846b2df42713422ef93602ceaf86aaa7437bd"
OWNER = "0014" + "7a" * 20
REQUEST = "ee" * 32
PAYMENT = {"block": "aa" * 32, "first_seen_height": 1401}


class Beta151Archives(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        source = subprocess.check_output(
            ["git", "show", BETA_SOURCE], cwd=ROOT,
            creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
        )
        cls.beta = ModuleType("compact_audit_worker_beta151")
        cls.beta.__file__ = BETA_SOURCE
        sys.modules[cls.beta.__name__] = cls.beta
        cls.addClassCleanup(sys.modules.pop, cls.beta.__name__, None)
        exec(compile(source, BETA_SOURCE, "exec"), cls.beta.__dict__)

    def setUp(self):
        self.root = Path(self.enterContext(tempfile.TemporaryDirectory()))
        self.path = current.compact_report_path(self.root, REQUEST)
        self.path.parent.mkdir()
        self.default_archive = self.path.with_name(f"{self.path.name}.settled")
        self.client = SimpleNamespace(genesis=GENESIS)
        self.cycle = SimpleNamespace(client=self.client, outbox=SimpleNamespace(root=self.root),
                                     script=OWNER, _report_state_lock=Lock())
        self.beta_worker = self.worker(self.beta)
        self.current_worker = self.worker(current)

    def worker(self, module):
        return module.CompactAuditHandoff(self.cycle, None, None, lambda _: None)

    def annotated_report(self, blind):
        state = dict(genesis=GENESIS, owner=OWNER, request=REQUEST, range=4, round=1,
                     count_root="cc" * 32, scientific_root="dd" * 32, ticket="ff" * 32,
                     assigned_ticket="0401", report_root="be" * 32, staged_parent="b0" * 32,
                     early_proof={"blind": blind})
        self.path.write_bytes(current.canonical_bytes(state) + b"\n")
        annotated = self.current_worker._record_payment(self.path, state, PAYMENT, None)
        self.assertEqual(annotated["retained_payment"], PAYMENT)
        self.assertGreater(annotated["pending_since_ms"], 0)
        return annotated

    def archive_version(self, state):
        digest = sha256(current.canonical_bytes(state) + b"\n").hexdigest()[:16]
        return self.default_archive.with_name(f"{self.default_archive.name}-{digest}")

    def test_beta151_reads_active_and_recovers_both_own_archive_versions(self):
        shallow, deep = "b1" * 32, "b2" * 32
        heights = {shallow: 1401, deep: 1400 + self.beta.OPEN_SETTLED_KEEP_DEPTH}

        def observe(head, report, *, early_anchor):
            self.assertEqual(report.request, REQUEST)
            return dict(head_hash=head, head_height=heights[head],
                        inclusion=dict(settlement={"block": PAYMENT["block"], "height": 1400}))

        self.client.observe_compact_report = observe
        expected = {}
        for blind in ("01" * 32, "02" * 32):
            state = self.annotated_report(blind)
            (path, read, report), = self.beta_worker._active()
            self.assertEqual((path, read, report.request), (self.path, state, REQUEST))
            self.assertEqual(list(self.beta_worker._inspect(shallow, rebind=False)), [])
            self.assertEqual(self.beta.read_state(self.path), state)
            self.assertEqual(list(self.beta_worker._inspect(deep, rebind=False)), [])
            self.assertFalse(self.path.exists())
            archived = self.archive_version(state) if expected else self.default_archive
            self.assertEqual(self.beta.read_state(archived), state)
            expected[archived] = state

        restarted = self.worker(self.beta)
        self.assertEqual({path: state for path, state, _ in restarted._archives(self.root)}, expected)
        archived = self.archive_version(state)
        # The suffix binds the entire canonical JSON, including new metadata if beta 151 writes it.
        del state["retained_payment"]
        archived.write_bytes(current.canonical_bytes(state) + b"\n")
        self.assertIsNone(restarted._archived_report(self.root, archived))

    def test_beta151_recovers_both_archive_versions_written_by_current_worker(self):
        expected = {}
        for blind in ("01" * 32, "02" * 32):
            state = self.annotated_report(blind)
            (path, _, report), = self.current_worker._active()
            self.assertTrue(self.current_worker._set_settled_aside(path, state, report))
            self.assertFalse(path.exists())
            payload = {key: value for key, value in state.items() if key not in ("retained_payment", "pending_since_ms")}
            archived = self.archive_version(payload) if expected else self.default_archive
            expected[archived] = payload

        self.assertEqual({path: state for path, state, _ in self.beta_worker._archives(self.root)}, expected)
