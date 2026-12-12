"""Retention of open audit receipts across equal-height and unobserved forks."""
from unittest import TestCase
from unittest.mock import patch
import test_relay_open_audits as f
import relay_open_audits as relay


class ReceiptDepth(TestCase):
    def setUp(self):
        for module in (f.open_gold_audits, f.gold_audit_proof, relay):
            p = patch.object(module, "rules_for", f.self_rules)
            p.start()
            self.addCleanup(p.stop)
        self.core = f.FakeCore()
        self.service, _, _, self.receipt = f.node(self.core, f.OWNER, f.HeightGateway, handoff=True)
        self.addCleanup(self.service.stop)
        self.receipt.deliver(self.receipt.encode(f.CHAIN, f.REQUEST, 7, "ab" * 200))

    def observe(self):
        self.core.mine(audited=7)
        self.service.step()
        for _ in range(relay.SETTLE_DEPTH):
            self.core.mine()

    def test_another_branch_cannot_use_the_old_depth(self):
        self.observe()
        self.core.branch[1] = "ba" * 32
        self.service.step()
        self.assertIn(f.REQUEST, self.service.receipt_pieces)
        self.core.head = self.core.branch[self.core.height] = "ca" * 32
        self.core.audited.clear()
        self.service.step()
        self.assertEqual(self.service.collect(), "ab" * 200)

    def test_replacement_branch_must_earn_its_depth(self):
        self.observe()
        self.core.branch[1] = "bd" * 32
        self.service.step()
        for _ in range(relay.SETTLE_DEPTH - 1):
            self.core.mine()
        self.service.step()
        self.assertIn(f.REQUEST, self.service.receipt_pieces)
        self.core.mine()
        self.service.step()
        self.assertNotIn(f.REQUEST, self.service.receipt_pieces)

    def test_unknown_ancestor_keeps_the_only_copy(self):
        self.observe()
        call = self.core.call
        def unavailable(method, args):
            if method == "getblockhash":
                raise TimeoutError("busy")
            return call(method, args)
        with patch.object(self.core, "call", unavailable):
            self.service.step()
        self.assertIn(f.REQUEST, self.service.receipt_pieces)
        self.service.step()
        self.assertNotIn(f.REQUEST, self.service.receipt_pieces)

    def test_head_moves_during_ancestry_lookup(self):
        self.observe()
        call = self.core.call
        def mine(method, args):
            answer = call(method, args)
            if method == "getblockhash":
                self.core.mine()
            return answer
        with patch.object(self.core, "call", mine):
            self.service.step()
        self.assertIn(f.REQUEST, self.service.receipt_pieces)
        self.service.step()
        self.assertNotIn(f.REQUEST, self.service.receipt_pieces)

    def test_unrelated_draw_cannot_relabel_an_observation(self):
        self.core.mine(audited=7)
        draw = self.service.draw
        def switch(number, *args, **kwargs):
            result = draw(number, *args, **kwargs)
            if number == 7:
                self.core.head = self.core.branch[1] = "b1" * 32
                self.core.audited.clear()
                draw(9)
            return result
        with patch.object(self.service, "draw", switch):
            self.service.step()
        for _ in range(relay.SETTLE_DEPTH):
            self.core.mine()
        self.core.audited.add(7)
        self.service.step()
        self.assertIn(f.REQUEST, self.service.receipt_pieces)

    def test_receipts_share_one_ancestry_lookup(self):
        self.receipt.deliver(self.receipt.encode(f.CHAIN, f.REQUEST2, 9, "cd" * 200))
        self.core.audited.add(9)
        self.observe()
        self.service.step()
        self.assertEqual(self.service.receipt_pieces, {})
        self.assertEqual([p for m, p in self.core.calls if m == "getblockhash"], [[1]])
