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

    def test_scan_pages_do_not_stride_over_unanswered_jobs(self):
        self.check_rotation(56, turns=14)

    def test_rotation_after_restart_and_larger_than_opening_cache(self):
        self.check_rotation(7 * f.relay_open_audits.MAX_OPEN_AUDITS, turns=7, restart=True)

    def check_rotation(self, count, turns, *, restart=False):
        # A multiple of seven requests per pass, seven jobs. Advancing on every
        # request hands out the same first job forever if delivery fails.
        from dataclasses import replace
        from types import SimpleNamespace
        import compact_audit_worker as worker

        retained = [replace(f.report(f"{i:064x}", i), owner=f.AUDITOR) for i in range(10, 10 + count)]
        self.core.ranges.update((r.range_number, r.request) for r in retained)
        cycle = SimpleNamespace(client=SimpleNamespace(genesis=f.CHAIN), script=f.AUDITOR, _report_state_lock=None)
        def new_worker():
            miner = worker.CompactAuditHandoff(cycle, None, None, self.fail)
            miner._active = lambda: iter((None, {"early_proof": True}, r) for r in retained)
            miner._archive_candidate = lambda head: None
            miner._open_audit_exchange = ask
            return miner
        pages = []
        def ask(head, action, body):
            self.assertEqual(action, "work")
            pages.append(len(body["reports"]))
            return self.service.miner_work(f.AUDITOR, body["reports"])
        with mock.patch.object(worker, "rules_for", f.self_rules):
            first = []
            miner = new_worker()
            for index in range(turns):
                if restart and index:
                    miner = new_worker()
                jobs = miner.open_audit_round(f.HEAD)
                first.append(jobs[0].opening.report.range_number)
        self.assertEqual(pages, [8] * (count // 8) * turns)
        self.assertEqual(first, [i % 7 for i in range(turns)])
        self.assertFalse(self.service.receipt_pieces or self.service.answers or self.service.settled)

    def test_displaced_proof_and_reordered_restart_do_not_skip_jobs(self):
        from dataclasses import replace
        a, b = [replace(f.report(f"{i:064x}", i), owner=f.AUDITOR) for i in (10, 11)]
        self.core.ranges.update({10: a.request, 11: b.request})
        old = replace(a, assigned_ticket="fe")
        def offered(*reports):
            rows = [f.relay_open_audits.report_wire(r) for r in reports]
            return self.service.miner_work(f.AUDITOR, rows)["answer"][0]["opening"]["range"]
        self.assertEqual(offered(old, b), 0)
        self.assertEqual(offered(a), 1)  # displaced proof, only its opening is used
        self.assertEqual(offered(b, a), 1)  # same owner after a restart
        self.assertEqual(offered(a, b), 2)
        self.assertEqual(self.offer(f.OTHER)[0], 0)
        self.assertEqual(offered(), 3)
        self.assertEqual(self.offer(f.OUTSIDER), [])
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
