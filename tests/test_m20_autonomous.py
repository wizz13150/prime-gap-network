"""Signed work -> real centiles -> signed answer -> preview -> receipt, no live peer."""
from dataclasses import replace
from pathlib import Path
from tempfile import TemporaryDirectory
from types import SimpleNamespace
import unittest
from unittest.mock import patch

import test_autonomous_audits as m
from autonomous_audits import AuditJob
from autonomous_rounds import AutonomousWorker, select_slots
from compact_audit_worker import CompactAuditHandoff
from light_ticket_cycle import LightTicketCycle
from light_work_client import LightWorkClient
from relay_open_audits import OpenAuditService, open_audit_route


class BlockAuditTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        sent = tuple(m.submit(i, i == 1) for i in range(3))
        args = m.report_template(["proof"], m.RULES, m.HEIGHT, m.CHAIN, m.PARENT, sent,
                                 m.key, m.verify, m.admitted)
        cls.block = m.coinbase(args[4], args[5], tuple(bytes.fromhex(s) for s in args[14]))
        cls.placed = {p.deposit.report.range_number: p for p in m.recover(cls.block)}
        assert len(cls.placed) == 3

    def setUp(self):
        self.rules = replace(m.RULES, universal_auditors_from=m.HEIGHT + 2)
        self.enterContext(patch("gold_chain_rules.RULE_TABLE", ((m.CHAIN, self.rules),)))
        self.height, self.n = m.HEIGHT + 1, 68
        self.finished = set()
        self.calls, self.checked, self.events = [], [], []
        self.universal = True
        self.preview = True
        self.restart()

    def head(self):
        return dict(ready=True, head_hash=m.vectors.beacon(self.n), head_height=self.height)

    def restart(self):
        def ready(tip, why):
            self.assertEqual(self.head()["head_hash"], tip)
            return self.head()

        signer = SimpleNamespace(script=m.B, verify=m.verify, sign=m.no_owner)
        self.gateway = SimpleNamespace(genesis=m.CHAIN, work_signer=signer, light_door=object(),
                                       rpc=SimpleNamespace(call=self.rpc), _head=self.head, _ready_head=ready)
        self.service = self.gateway.open_audits = OpenAuditService(
            self.gateway, handoff=True, autonomous_curve=m.key,
            autonomous_admits=lambda parent, height, report, lease:
            parent == m.PARENT and height == m.HEIGHT and m.admitted(report, lease))
        self.addCleanup(self.service.stop)

    def draw(self, p):
        # The local machine is NOT in the historical draw, even when it is the sole participant.
        return dict(m.draw_for(p, self.n), universal=self.universal, audited=p.subject in self.finished,
                    ranked=[s for s in m.vectors.SCRIPTS if s != m.A],
                    window=self.rules.draw.window(self.height - m.HEIGHT - 1))

    def rpc(self, method, args):
        if method == "getblockhash":
            return m.BLOCK if args[0] == m.HEIGHT else m.vectors.beacon(self.n)
        if method == "getblock":
            if args != [m.BLOCK, 2]:  # the later blocks of this branch carry no report
                self.assertEqual(args, [self.head()["head_hash"], 2])
                return dict(height=self.height, hash=args[0], previousblockhash=m.BLOCK, tx=[dict(vout=[])])
            return self.block
        if method == "getpgngoldauditdraw":
            self.assertEqual(args[1], self.head()["head_hash"])
            return self.draw(self.placed[args[0]])
        self.assertEqual(method, "pgnpreviewearlyaudit")
        self.assertEqual(args[:7], [None] * 7)
        if not self.preview:
            return {}
        for p in self.placed.values():
            if p.subject in self.finished:
                continue
            job = AuditJob.from_draw(self.rules, p, self.height, self.draw(p))
            try:
                valid = job.verify(m.key, bytes.fromhex(args[7]), m.verify)
            except ValueError:
                continue
            self.assertTrue(valid)
            self.checked.append(p.subject)
            r = p.deposit.report
            return dict(answers_verified=True, autonomous_opening_verified=True, request_id=r.request,
                        report_id=r.identity[::-1].hex(), challenge_anchor=job.draw.beacon, receipt_hex=args[7])
        self.fail("No valid report")

    def miner(self, actor):
        def transport(endpoint, verb, route, schema, body):
            self.assertEqual(verb, "POST")
            self.assertEqual(body["actor"], actor)
            self.assertNotEqual(route, "/v1/open-audit-open")
            return open_audit_route(self.gateway, route.split("-")[-1], body)

        def science(start, end, index):
            self.calls.append((start, end, index))
            return m.compute_centile(start, end, index)

        client = SimpleNamespace(genesis=m.CHAIN, _owned_work=None, _preferred=None, _exchange_at=transport,
                                 status=self.head)
        client.exchange_open_audit = LightWorkClient.exchange_open_audit.__get__(client)
        cycle = LightTicketCycle(client, actor=actor, actor_script=actor,
                                 sign=lambda msg: m.vectors.sign_text(actor, msg),
                                 state=Path(self.enterContext(TemporaryDirectory())))
        return CompactAuditHandoff(cycle, None, lambda a, msg, sig: m.verify(a, sig, msg), self.events.append,
                                   autonomous=AutonomousWorker(m.key, science, m.interval))

    def jobs(self, worker, count):
        self.service.step()
        self.assertEqual(self.service.stats["errors"], 0, self.events)
        work = worker.open_audit_round(self.head()["head_hash"])
        self.assertEqual(len(work), count, self.events)
        return work

    def exercise(self, actor):
        worker = self.miner(actor)
        a, b, c = self.jobs(worker, 3)
        self.assertEqual((a.slot, b.slot, c.slot), (0, 1, 0))
        self.assertEqual(a.job, b.job)
        self.assertNotEqual(a.job, c.job)
        self.assertTrue(worker.compute(a), self.events)
        self.assertFalse(self.service.collect())
        self.assertTrue(worker.compute(b), self.events)
        self.assertTrue(worker.compute(c), self.events)
        self.assertEqual(self.checked, [a.job.placed.subject])
        self.assertTrue(self.service.collect())
        d, e, f = self.jobs(worker, 3)
        self.assertEqual(d.job, e.job)
        self.assertEqual((f.job, f.slot), (c.job, 1))
        for task in d, e, f:
            self.assertTrue(worker.compute(task), self.events)
        self.assertCountEqual(self.checked, [p.subject for p in self.placed.values()])
        self.assertEqual(len(self.calls), 24)
        self.assertEqual(len(set(self.calls)), 24)
        self.assertTrue(self.service.collect())
        self.finished.update(self.checked)
        self.n += 1
        self.jobs(worker, 0)
        self.assertFalse(self.service.collect())

    def test_owner_offline_unranked_peer_alone(self):
        self.exercise(m.A)

    def test_sole_miner_is_owner(self):
        self.exercise(m.OWNER)

    def test_partial_survives_change_of_actor_and_duplicate(self):
        # The second miner comes after the two minutes the first one's takes are held for.
        self.enterContext(patch("autonomous_rounds.TAKE_HOLD_SECONDS", 0))
        first, other = self.miner(m.A), self.miner(m.B)
        a, b, _ = self.jobs(first, 3)
        self.assertTrue(first.compute(a))
        self.assertFalse(first.compute(a), "already answered")
        self.assertFalse(self.service.collect())
        *_, last = self.jobs(other, 3)
        self.assertEqual(last, b)
        self.assertTrue(other.compute(last))
        self.assertEqual(self.checked, [a.job.placed.subject])
        self.assertTrue(self.service.collect())

    def test_restart_after_one_slot_another_node_can_rebuild_both(self):
        first = self.miner(m.A)
        a, _, _ = self.jobs(first, 3)
        self.assertTrue(first.compute(a))
        self.restart()
        other = self.miner(m.B)
        x, y, _ = self.jobs(other, 3)
        self.assertEqual(x, a)
        for task in x, y:
            self.assertTrue(other.compute(task))
        self.assertEqual(self.checked, [a.job.placed.subject])

    def test_changed_beacon_discards_receipt_and_partial(self):
        from light_gateway import InvalidScope
        worker = self.miner(m.A)
        tasks = self.jobs(worker, 3)
        for task in tasks:
            self.assertTrue(worker.compute(task))
        self.assertTrue(self.service.collect())
        self.n += 1
        fresh = self.jobs(worker, 3)
        self.assertNotEqual(fresh[0].job.draw.beacon, tasks[0].job.draw.beacon)
        self.assertFalse(self.service.collect())
        self.assertFalse(self.service.autonomous.answers)
        with self.assertRaises(InvalidScope):
            self.service.autonomous.receive(m.A, self.head()["head_hash"], tasks[0].job.placed.subject,
                                           dict(block=m.BLOCK, beacon=tasks[0].job.draw.beacon, slot=0,
                                                proofs="00"*256, signature="00"))
        for task in fresh[:2]:
            self.assertTrue(worker.compute(task))
        self.assertTrue(self.service.collect())

    def test_no_mixed_rules_or_before_beacon(self):
        worker = self.miner(m.A)
        self.height = m.HEIGHT
        self.jobs(worker, 0)
        self.height += 1
        self.universal = False
        self.jobs(worker, 0)
        self.assertFalse(self.calls)
        self.assertFalse(self.service.collect())

    def test_refused_preview_keeps_both_answers_for_retry(self):
        self.preview = False
        worker = self.miner(m.A)
        a, b, _ = self.jobs(worker, 3)
        for task in a, b:
            self.assertTrue(worker.compute(task))
        self.assertFalse(self.service.collect())
        self.preview = True
        self.service.step()
        self.assertTrue(self.service.collect())
        self.assertEqual(len(self.calls), 8)

    def test_incorrect_calculation_never_marks_a_slot_as_done(self):
        worker = self.miner(m.A)
        a, _, _ = self.jobs(worker, 3)
        worker.autonomous.compute = lambda *_: (0, bytes(32))
        self.assertTrue(worker.compute(a))  # delivered as a failed audit, never as an answer
        self.assertFalse(self.service.autonomous.answers)
        self.assertEqual(len(self.service.autonomous.disputes), 1)
        self.assertFalse(self.service.collect())

    def test_peer_receives_only_complete_verified_receipt(self):
        from relay_open_audits import ReceiptKind
        worker = self.miner(m.A)
        a, b, _ = self.jobs(worker, 3)
        self.assertTrue(worker.compute(a))
        self.assertFalse(ReceiptKind(self.service).pieces())
        self.assertTrue(worker.compute(b))
        piece, = ReceiptKind(self.service).pieces()
        original = self.service.collect()
        self.restart()
        kind = ReceiptKind(self.service)
        with patch.object(self.service.rpc, "call", side_effect=lambda method, args:
                          dict(self.rpc(method, args), autonomous_opening_verified=False)
                          if method == "pgnpreviewearlyaudit" else self.rpc(method, args)):
            self.assertIs(kind.verify(piece), False)
        self.assertTrue(kind.verify(piece))
        kind.deliver(piece)
        self.assertEqual(self.service.collect(), original)
        self.assertTrue(all(t.job.placed != a.job.placed for t in self.jobs(worker, 3)))

    def test_rollback_below_activation_drops_qualified_and_partial(self):
        worker = self.miner(m.A)
        for task in self.jobs(worker, 3):
            self.assertTrue(worker.compute(task))
        self.assertTrue(self.service.collect())
        self.height = m.HEIGHT
        self.n = 67
        self.jobs(worker, 0)
        self.assertFalse(self.service.receipt_pieces)
        self.assertFalse(self.service.autonomous.answers)

    def test_pending_deposits_before_universal_permission_keep_draw(self):
        from light_gateway import InvalidScope
        from autonomous_rounds import _answer_wire
        self.rules = replace(self.rules, universal_auditors_from=m.HEIGHT + 3)
        self.enterContext(patch("gold_chain_rules.RULE_TABLE", ((m.CHAIN, self.rules),)))
        self.universal = False
        self.jobs(self.miner(m.OWNER), 0)
        self.jobs(self.miner(m.A), 0)
        actor = next(s for s in m.vectors.SCRIPTS if s != m.A)
        worker = self.miner(actor)
        a, b, c = self.jobs(worker, 3)
        self.assertEqual(len({t.job.placed.subject for t in (a, b, c)}), 3)
        self.assertTrue(worker.compute(a))
        other = a.job.answer(m.key, actor, 1, m.vectors.sign_text)
        with self.assertRaises(InvalidScope):
            self.service.autonomous.receive(actor, self.head()["head_hash"], a.job.placed.subject,
                                            _answer_wire(a.job, other))
        self.assertFalse(self.service.collect())

    def test_partial_report_has_catchup_priority_and_only_one_slot(self):
        remaining = {"a": [0, 1], "b": [0, 1], "c": [1]}
        self.assertEqual(select_slots(remaining), [("a", [0, 1]), ("c", [1])])
        self.assertEqual(select_slots(remaining, 1), [("c", [1])])
        self.assertEqual(select_slots({"a": [0, 1]}), [("a", [0, 1])])


if __name__ == "__main__":
    unittest.main()
