"""Défaillance disque, redémarrage, rangement et réouverture sur l'autre branche."""
import json
from incident_gold_reorg import AuditFork, data, worker, patch


class D36(AuditFork):
    def test_disk_fault_then_reopen_the_original_proof(self):
        state = self.saved()
        before = self.detail.read_bytes()
        miner = self.miner()
        miner._open_audit_exchange = lambda *a: dict(settled=[data.REQUEST])
        with patch.object(worker, "atomic_bytes", side_effect=OSError("disk full")):
            miner.open_audit_round(data.HEAD)
        self.assertEqual(json.loads(self.path.read_bytes()), state)
        again = self.miner()
        again._open_audit_exchange = miner._open_audit_exchange
        again.open_audit_round(data.HEAD)
        self.assertFalse(self.path.exists())
        self.assertEqual(json.loads(self.path.with_suffix(".json.settled").read_bytes()), state)
        self.core.mine(beacon="ac" * 32)
        restored = self.miner()
        def relay(head, verb, item):
            if verb == "work":
                return self.service.miner_work(data.OWNER, item["reports"])
            return self.service.miner_open(data.OWNER, item["opening"])
        restored._open_audit_exchange = relay
        with patch.object(worker.EarlyGoldCountProof, "create", return_value=data.FakeCountProof()) as proof:
            restored.open_audit_round(self.core.head)
            self.assertEqual(proof.call_args.kwargs["retained"], state["early_proof"])
        self.assertEqual(self.detail.read_bytes(), before)
        self.assertEqual(self.service.openings[data.REQUEST][0].beacon, self.core.beacon)
