"""Rosettes après rangement du Gold. Réseau et vérificateur de preuve simulés."""
import sqlite3
from unittest.mock import patch

from incident_gold_reorg import AuditFork, worker, data
import test_compact_gold_rosettes as r


class RosetteFlow(AuditFork):
    def setUp(self):
        super().setUp()
        self.saved()
        self.sent = []
        self.prepared = self.path.with_suffix(".json.rosettes")
        # A retained native proof is the actual retry format. Bind it to this report.
        self.claim = r.Claim(42)
        self.claim.entry = bytes.fromhex(data.REQUEST)[::-1] + self.claim.entry[32:]
        self.claim.key = r.claim_wire_key(self.claim.entry)
        self.claim.request = data.REQUEST
        self.raw = r.script_of(self.claim)
        connect = sqlite3.connect
        self.enterContext(patch.object(sqlite3, "connect", lambda path, **kw: connect(path, uri=True, **kw)))
        self.db = 'file:m15-rosettes?mode=memory&cache=shared'
        handle = sqlite3.connect(self.db)
        self.addCleanup(handle.close)
        self.assertEqual(handle.execute("PRAGMA database_list").fetchone()[2], "")
        self.rpc = r.FakeCore()
        self.rpc.claims[self.claim.entry] = self.claim
        gate = r.FakeGateway(self.rpc)
        gate.genesis, gate.tip = data.CHAIN, self.core.head
        self.queue = r.CompactGoldRosettes(gate, self.db)
        self.client.stage_rosette_claims = self.stage
        self.down = True
        self.settle = True
        self.delivery = self.new_worker()
        self.delivery.open_audit_round(self.core.head)
        self.assertFalse(self.sent)
        self.assertTrue(self.path.with_suffix(".json.settled").is_file())
        self.assertFalse(self.path.exists())
        self.prepared.write_bytes(self.raw.encode("ascii"))
        self.settle = False

    def new_worker(self):
        miner = self.miner()
        miner.cycle._ready_head = lambda: self.core.head
        miner.rosette_builder = self.root / "offline-helper"
        miner._open_audit_exchange = lambda *a: dict(answer=[], open=[], settled=[data.REQUEST] if self.settle else [])
        return miner

    def stage(self, head, script):
        self.sent.append(script)
        if self.down:
            raise worker.WorkConnectionError("offline")
        answer = self.queue.stage(dict(head_hash=head, claims=script))
        return answer["verified"] + answer["early"] >= r.rosettes_in(script)  # as LightWorkClient answers

    def idle(self):
        self.delivery._offer_due_rosettes(lambda: False)

    def block(self):
        return self.queue.for_block(self.core.head, 100000)
