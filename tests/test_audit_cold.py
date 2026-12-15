"""One-record consultations keep progressing through cold versions across restarts."""
from hashlib import sha256
import json
from pathlib import Path
import sys
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_audit_superseded as u
import test_open_audit_rotation as q
import compact_audit_worker as w


class ResumeCold(unittest.TestCase):
    def setUp(self):
        fixture = u.Superseded()
        self.addCleanup(fixture.doCleanups)
        fixture.setUp()
        self.folder, self.cycle, self.state = fixture.folder, fixture.handoff.cycle, fixture.state
        self.cursor = self.folder / "open-scan.cursor"
        self.errors = []

    def store(self, index, marker, suffix=".settled", **changes):
        row = dict(self.state, request=q.key(1+index), range=index, assigned_ticket=marker.encode().hex())
        row.update(changes)
        data = w.canonical_bytes(row) + b"\n"
        if suffix == ".settled-":
            suffix += sha256(data).hexdigest()[:16]
        path = self.folder / (q.key(1+index)+".json"+suffix)
        path.write_bytes(data)
        return path

    def restart(self):
        return q.CompactAuditHandoff(self.cycle, None, None, self.errors.append)

    def visit(self, worker=None, *, reject=False):
        worker = worker or self.restart()
        seen = []
        def offer(head, action, body):
            self.assertEqual(action, "work")
            self.assertLessEqual(len(body["reports"]), 8)
            seen.extend(bytes.fromhex(r["ticket"]).decode() for r in body["reports"])
            if reject:
                raise q.WorkServiceUnavailable("moved")
            return {}
        worker._open_audit_exchange = offer
        self.assertEqual(worker.open_audit_round("head"), ())
        return seen

    def test_six_starts_three_turns(self):
        paths = [self.store(i, f"cold-{i:02}") for i in range(12)]
        paths.append(self.store(12, "cold-12", ".superseded-"+q.key(40)))
        paths += [self.store(i, f"hot-{i}", "") for i in range(13,22)]
        before = {path:path.read_bytes() for path in paths}
        visits = []
        with patch.object(w,"atomic_bytes",wraps=w.atomic_bytes) as save:
            for _ in range(6):
                worker = self.restart()
                for _ in range(3):
                    visits.extend(self.visit(worker))
            self.assertEqual(save.call_count,18)
        cold = [name for name in visits if name.startswith("cold")]
        self.assertEqual(cold, [f"cold-{i%13:02}" for i in range(18)])
        self.assertEqual(len(set(visits)),22)
        self.assertTrue(all(path.read_bytes()==data for path,data in before.items()))
        self.assertLess(self.cursor.stat().st_size,512)

    def test_archive_only_multiple_pages(self):
        for i in range(70):
            self.store(i, str(i))
        worker = self.restart()
        with patch.object(w,"scandir",wraps=w.scandir) as scans, patch.object(w,"read_state",wraps=w.read_state) as reads:
            self.assertEqual([self.visit(worker) for _ in range(70)], [[str(i)] for i in range(70)])
            self.assertEqual(reads.call_count,71)  # 70 bodies and one optional cursor read
            self.assertEqual(scans.call_count,2)
        self.assertEqual(self.visit(worker), [])
        self.assertEqual(self.visit(), ["0"])

    def test_versions_share_request_and_active(self):
        self.store(7,"current","")
        self.store(7,"A")
        self.store(7,"B",".settled-")
        self.store(7,"C",".superseded-"+q.key(8))
        # The first page alternates versions. M5 also presents the displaced
        # active proof on a separate page, never omitting it for a whole round.
        self.assertEqual([self.visit() for _ in range(6)],
                         [["A","current"],["current"],["B","current"],["current"],["C","current"],["current"]])

    def test_retry_changed_directory_and_older_cursor(self):
        first=self.store(7,"first")
        self.store(9,"last")
        self.cursor.write_text(json.dumps(dict(genesis=q.CHAIN,owner=self.cycle.script,after="",archive=None)))
        self.assertEqual(self.visit(),["first"])
        previous=self.cursor.read_bytes()
        first.unlink()
        self.store(6,"earlier")
        self.assertEqual(self.visit(reject=True),["last"])
        self.assertEqual(self.cursor.read_bytes(),previous)
        self.assertEqual(self.visit(),["last"])
        self.assertEqual(self.visit(),["earlier"])

    def test_invalid_page_cost_and_recovery(self):
        paths=[self.store(i,str(i)) for i in range(17)]
        original=paths[0].read_bytes()
        for p in paths[:-1]:
            p.write_bytes(b"{")
        with patch.object(w,"read_state",wraps=w.read_state) as reads:
            self.assertEqual(self.visit(),[])
            self.assertEqual(reads.call_count,9)
            self.assertEqual(self.visit(),[])
            self.assertEqual(reads.call_count,18)
            self.assertEqual(self.visit(),["16"])
        paths[0].write_bytes(original)
        self.assertEqual(self.visit(),["0"])
        self.assertTrue(self.errors)

    def test_cursor_data_never_selects_a_path(self):
        self.store(9,"safe")
        for cold in ("../outside", None, [], q.key(9)+".json.settled-other"):
            row=dict(genesis=q.CHAIN,owner=self.cycle.script,after="",archive=None,cold=cold)
            self.cursor.write_text(json.dumps(row))
            self.assertEqual(self.visit(),["safe"])
        self.assertEqual(len(self.errors),4)
