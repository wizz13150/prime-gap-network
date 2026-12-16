"""A11 — Redémarrer le mineur et le relais après la première réponse et un bail expiré."""
from pathlib import Path
from threading import Lock
from types import SimpleNamespace
from unittest.mock import patch

import test_compact_audit_take as fx
import test_audit_answer_retry as replies


class ReceiptAfterRestart(fx.RelayTest):
    endpoint = ("offline.invalid", 8443, "a" * 64)
    second = "c2Vjb25k"

    def exchange(self, head, action, payload, *, gateway):
        self.assertEqual((head, action, gateway), (fx.TIP, "reply", self.endpoint))
        self.sent.append(payload["lease"])
        return self.relay.reply(dict(head_hash=head, **payload))

    def miner(self, actor):
        client = SimpleNamespace(genesis=fx.GENESIS, status=lambda **options: self.head,
                                 exchange_compact_audit=self.exchange)
        folder = Path(self.database).parent / ("first" if actor == fx.AUDITOR else "second")
        cycle = SimpleNamespace(client=client, script=actor, outbox=SimpleNamespace(root=folder),
                                _report_state_lock=Lock(), sign=lambda challenge: fx.SIGNATURE)
        audit = replies.CompactAuditHandoff(cycle, None, None, self.messages.append)

        def calculate(report, work, slot, script, salts, deadline):
            self.assertEqual(script, actor)
            self.calculated.append(slot)
            return self.second if slot else fx.SIGNATURE

        audit._calculate_slot = calculate
        return audit

    def plan(self, grant):
        job = grant["job"]
        return replies.worker_module.RemoteCompactAudit(
            SimpleNamespace(seed_block=job["seed_block"]), grant["id"], grant["lease"], grant["expires_at"],
            job["slot"], job["salts"], grant["work"], self.endpoint)

    def test_only_the_unanswered_slot_is_redrawn_after_restart(self):
        self.enterContext(patch.object(replies.worker_module, "time", lambda: self.now))
        self.calculated, self.sent, self.messages = [], [], []
        accepted = self.job(0, fx.AUDITOR, reassign=True)
        remaining = self.job(1, fx.OTHER, reassign=True)
        self.offer(accepted)
        self.offer(remaining)
        [first] = self.take(fx.AUDITOR, paired=True)["assignments"]
        [interrupted] = self.take(fx.OTHER, worker=fx.SECOND_WORKER, paired=True)["assignments"]
        self.assertTrue(self.miner(fx.AUDITOR).compute(self.plan(first)))
        self.assertEqual(self.offer(accepted)["answer"], fx.SIGNATURE)

        # Kill the second miner after the durable write but before delivery.
        pending = []
        self.assertTrue(self.miner(fx.OTHER).compute(self.plan(interrupted), submit=pending.append))
        self.assertEqual(len(pending), 1)
        pending.clear()
        folder = Path(self.database).parent / "second" / "compact-audit-answers"
        [path] = folder.glob("*.json")
        before = path.read_bytes()
        self.now = interrupted["expires_at"]
        self.relay = fx.CompactAuditRelay(self.gateway, self.relay.settlement, self.database)
        self.miner(fx.AUDITOR).replay_pending_replies(lambda: False)
        miner = self.miner(fx.OTHER)
        miner.replay_pending_replies(lambda: False)
        self.assertFalse(path.exists())
        self.assertEqual(path.with_name(f"{path.name}.expired-{self.now}").read_bytes(), before)
        self.assertEqual(self.sent, [first["lease"]])
        self.assertEqual(self.offer(accepted)["answer"], fx.SIGNATURE)

        [resumed] = self.take(fx.OTHER, worker=fx.WORKER, limit=2, paired=True)["assignments"]
        self.assertEqual(resumed["job"], remaining)
        self.assertNotEqual(resumed["lease"], interrupted["lease"])
        with self.assertRaises(fx.compact_audit_relay.InvalidScope):
            self.relay.reply(dict(head_hash=fx.TIP, id=interrupted["id"], answer=self.second,
                                  signature=fx.SIGNATURE, lease=interrupted["lease"]))
        self.assertTrue(miner.compute(self.plan(resumed)))
        self.assertEqual(self.calculated, [0, 1, 1])
        self.assertEqual(self.sent, [first["lease"], resumed["lease"]])
        self.assertEqual(self.offer(accepted)["answer"], fx.SIGNATURE)
        self.assertEqual(self.offer(remaining)["answer"], self.second)
        for actor in (fx.AUDITOR, fx.OTHER):
            self.assertEqual(self.take(actor, paired=True, limit=2)["assignments"], [])
