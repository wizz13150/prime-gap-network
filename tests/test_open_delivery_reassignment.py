"""AU. A fresh assignment must survive an old delivery marker and cache pressure."""
from hashlib import sha256
import sqlite3
from types import SimpleNamespace
import unittest
from unittest.mock import MagicMock, Mock, patch

from incident_audits_dialogue import Core, OpeningKind, f, report
from test_report_audits import WEEKLY_HOURLY_CHAIN as CHAIN
import compact_audit_worker as worker
from light_work_client import WorkConnectionError
from open_gold_audits import OpenGoldAuditOpening, open_audit
from report_commitment import canonical_bytes


class Reassignment(unittest.TestCase):
    def setUp(self):
        # One delivered pair can be evicted by the next. Use real SQLite with
        # independent in-memory stores for the auditor and each relay.
        self.enterContext(patch.object(worker, "OPEN_ANSWER_SLOTS", 2))
        self.root = MagicMock()
        path = self.root / "open-audit-answers.sqlite3"
        self.pins = {}
        connect = sqlite3.connect

        def memory(name, **kwargs):
            key = "worker" if name is path else name
            uri = f"file:au-{id(self)}-{key}?mode=memory&cache=shared"
            if key not in self.pins:
                self.pins[key] = connect(uri, uri=True)
                self.addCleanup(self.pins[key].close)
            return connect(uri, uri=True, **kwargs)

        self.enterContext(patch.object(sqlite3, "connect", memory))
        self.native = Mock(wraps=f.run_jobs)
        self.core = Core()
        self.core.move(78)
        self.first = self.relay("first", 220, 76)
        self.next_relay = self.relay("second", 220, 76)
        self.other = self.relay("other", 221, 77)
        self.a = self.assignment(self.first)
        self.b = self.assignment(self.other)
        self.assertTrue(self.compute(self.first, self.a))
        self.assertEqual(self.native.call_count, 2)
        self.assertEqual(self.pins["first"].execute("SELECT count(*) FROM open_audit_outbox").fetchone(), (1,))
        self.again = self.assignment(self.next_relay)
        self.assertEqual(self.a, self.again)

    def relay(self, name, ticket, height):
        item = report(ticket, chain=CHAIN)
        self.core.include(item, height)
        opening = open_audit(item, self.core.at(height + 1), f.CHALLENGER, f.sign, f.FakeCountProof(),
                             nonce="12" * 32)
        gateway = f.HeightGateway(self.core, f.AUDITOR, genesis=CHAIN)
        service = f.OpenAuditService(gateway, identity=f.AUDITOR, challenger=f.FakeChallenger(), handoff=True)
        self.addCleanup(service.stop)
        service._answer_store = name
        kind = OpeningKind(service)
        wire = kind.encode(CHAIN, opening)
        self.assertIs(kind.verify(wire), True)
        kind.deliver(wire)
        return service

    @staticmethod
    def assignment(service):
        item, = service.miner_work(f.AUDITOR, [])["answer"]
        return worker.OpenAuditJob(OpenGoldAuditOpening.from_wire(item["opening"]), item["work"])

    def compute(self, service, job, *, offline=False):
        cycle = SimpleNamespace(client=SimpleNamespace(genesis=CHAIN), script=f.AUDITOR, outbox=SimpleNamespace(root=self.root),
                                _report_state_lock=None, note_completed_computation=lambda: None,
                                _ready_head=lambda: self.core.head, sign=lambda msg: f.sign(f.AUDITOR, msg))
        miner = worker.CompactAuditHandoff(cycle, self.native, lambda a, m, s: f.verify(a, s, m), lambda _: None)

        def exchange(head, action, body):
            self.assertEqual((head, action), (self.core.head, "answer"))
            if offline:
                raise WorkConnectionError("offline")
            return service.miner_answers(f.AUDITOR, body["request"], body["answers"])

        miner._open_audit_exchange = exchange
        return miner._compute_open(job)

    def check_recovery(self):
        self.assertTrue(self.compute(self.other, self.b))
        count = self.native.call_count
        new = self.assignment(self.next_relay)
        self.assertEqual(new, self.a)
        self.assertTrue(self.compute(self.next_relay, new))
        self.assertEqual(self.native.call_count, count, "pending slots were recomputed after another delivery")
        self.assertEqual(self.pins["second"].execute("SELECT count(*) FROM open_audit_outbox").fetchone(), (1,))

    def test_disconnect_on_reassignment_after_another_relay_acknowledged(self):
        self.assertFalse(self.compute(self.next_relay, self.again, offline=True))
        self.assertEqual(self.native.call_count, 2)
        self.check_recovery()

    def legacy_write(self, job):
        # fb259b5 uses this key and rowid window. It knows nothing of later delivery markers.
        audit, actor = job.opening.audit, f.AUDITOR
        work = dict(job.work, display_audit_subject=job.opening.subject)
        draw = sha256(canonical_bytes([actor, vars(audit.report), audit.seed_block,
                                       audit.seed_material, audit.partitions, work])).digest()
        answers = worker.answer_open_audit(audit, work, actor, self.native, lambda msg: f.sign(actor, msg))
        db = self.pins["worker"]
        for answer in answers:
            slot = answer["slot"]
            payload = canonical_bytes([draw.hex(), slot, answer["counts"], answer["signature"]])
            with db:
                written = db.execute("INSERT OR REPLACE INTO slots VALUES (?,?,?)", (draw, slot, payload))
                db.execute("DELETE FROM slots WHERE rowid<=?", (written.lastrowid - worker.OPEN_ANSWER_SLOTS,))

    def test_legacy_reinsert_after_eviction_has_no_delivery_of_its_own(self):
        db = self.pins["worker"]
        original = list(db.execute("SELECT draw,slot,payload FROM slots ORDER BY slot"))
        self.assertEqual(len(original), 2)
        self.legacy_write(self.b)
        self.assertEqual(db.execute("SELECT count(*) FROM slots WHERE draw=?", (original[0][0],)).fetchone(), (0,))
        self.legacy_write(self.again)
        self.assertEqual(list(db.execute("SELECT draw,slot,payload FROM slots ORDER BY slot")), original)
        self.check_recovery()
