"""A failed handoff must not hide other drawn jobs from a one-job worker."""
from contextlib import ExitStack
from pathlib import Path
import sys
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_relay_open_audits as f


class Rotation(unittest.TestCase):
    def setUp(self):
        stack = ExitStack()
        self.addCleanup(stack.close)
        for module in (f.open_gold_audits, f.gold_audit_proof, f.relay_open_audits):
            stack.enter_context(mock.patch.object(module, "rules_for", f.self_rules))
        self.core = f.FakeCore()
        self.service, kind, _, _ = f.node(self.core, f.AUDITOR, handoff=True)
        self.service.gateway.light_door = object()
        self.addCleanup(self.service.stop)
        self.core.ranges = {i:f"{100+i:064x}" for i in range(7)}
        for number, request in self.core.ranges.items():
            opening = f.open_audit(f.report(request, number), f.BEACON, f.CHALLENGER,
                                   f.sign, f.FakeCountProof(), nonce="aa"*32)
            data = kind.encode(f.CHAIN, opening)
            self.assertIs(kind.verify(data), True)
            kind.deliver(data)

    def offer(self, actor=f.AUDITOR):
        todo = self.service.miner_work(actor, [])
        self.assertFalse(todo["open"] or todo["settled"])
        numbers = [j["opening"]["range"] for j in todo["answer"]]
        self.assertLessEqual(len(numbers), 4)
        self.assertEqual(len(numbers), len(set(numbers)))
        return numbers

    def test_limit_one_and_no_delivery(self):
        first = [self.offer()[0] for _ in range(14)]
        self.assertEqual(first, list(range(7))*2)
        self.assertFalse(self.service.receipt_pieces or self.service.answers or self.service.settled)

    def test_separate_actor_and_eligibility(self):
        self.offer()
        self.offer()
        self.assertEqual(self.offer(f.OTHER)[0], 0)
        self.assertEqual(self.offer(f.OWNER), [])
        self.assertEqual(self.offer(f.OUTSIDER), [])
        self.assertEqual(self.offer()[0], 2)
        self.core.audited.add(3)
        self.core.mine()
        self.assertEqual(self.offer(), [4, 5, 6, 0])

    def test_no_cursor_for_ineligible_actor_and_bounded_service(self):
        self.assertEqual(self.offer(f.OUTSIDER), [])
        self.assertNotIn(f.OUTSIDER, self.service._answer_after)
        self.core.bootstrap = self.core.solo = True
        self.core.mine()
        with mock.patch.object(f.relay_open_audits, "MAX_OPEN_AUDITS", 3):
            for i in range(9):
                actor = "0014" + f"{i+1:040x}"
                self.assertEqual(self.offer(actor)[0], 0)
                self.assertLessEqual(len(self.service._answer_after), 3)
