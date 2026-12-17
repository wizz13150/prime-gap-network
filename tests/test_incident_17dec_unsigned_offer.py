"""An offer in the background is not a signed take. Check the actual ticket page."""
from unittest.mock import patch
import threading
from pathlib import Path
import sys
sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_audits_autre_operateur as other
import autonomous_rounds as ar

m = other.m


class BackgroundOffer(other.shown.Bench):
    node = other.OtherOperator.node

    def setUp(self):
        super().setUp()
        self.enterContext(patch("gold_chain_rules.RULE_TABLE", ((m.CHAIN, other.RULES),)))
        self.enterContext(patch.object(other.shown, "RULES", other.RULES))
        self.enterContext(patch.object(ar, "ANSWER_RETRY_SECONDS", 0))
        self.enterContext(patch.object(ar, "HEAD_WAIT_SECONDS", 0))

    def shown(self, node):
        if node.height == m.HEIGHT:
            return [(actor, slot) for row in node.placed_rows() for slot, actor, state in row if state=="assigned"]
        return [(j['actor'], j['slot']) for row in node.page()['audits']
                for j in row['jobs'] if j['state']=='assigned']

    def check_lookup(self, placed):
        node = self.node(1, finished=not placed)
        if placed:
            self.blocks[m.HEIGHT] = m.BLOCK
            node.height = m.HEIGHT
        node.service.step()
        worker, stop = node.miner(m.A), threading.Event()
        worker.prepare_gold_candidates = lambda *a, **k: None
        worker.take_gold_batch = lambda *a, **k: ()
        worker.request_lookup()
        tasks = worker.prepare_audits(stop.is_set, 3)
        self.assertEqual(len(tasks), 3)
        for task in tasks:
            self.assertTrue(worker.compute(task), self.events)
        self.assertEqual(self.shown(node), [])
        with patch.object(worker, '_sleep_until_requested', side_effect=lambda *a: stop.set()):
            self.assertFalse(worker.prepare_audits(stop.is_set, 3))
        self.assertTrue(worker._left_audits)
        self.assertEqual(self.shown(node), [], "unanswered work query was painted violet")
        stop.clear()
        worker.request_lookup()
        tasks = worker.prepare_audits(stop.is_set, 3)
        self.assertEqual(len(tasks), 3)
        self.assertEqual(len(self.shown(node)), 3)

    def test_prefetch_during_search_is_not_a_take_before_inclusion(self):
        self.check_lookup(False)

    def test_prefetch_during_search_is_not_a_take_after_inclusion(self):
        self.check_lookup(True)

    def test_no_violet_when_notification_never_left(self):
        node = self.node(1)
        node.service.step()
        worker = node.miner(m.A)
        with patch.object(worker.autonomous,'tell_taken',return_value=None):
            taken = worker.open_audit_round(node.head()['head_hash'])
        self.assertEqual(len(taken), 3)
        self.assertFalse(ar.TakenKind(node.service.autonomous).pieces())
        self.assertEqual(self.shown(node), [])
        # The competing miner can really take these slots, and the reported authors agree.
        other_worker = node.miner(m.B)
        self.assertEqual(len(other_worker.open_audit_round(node.head()['head_hash'])), 3)
        self.assertEqual([a for a,_ in self.shown(node)], [m.B]*3)
        node.restart()
        self.assertEqual([a for a,_ in self.shown(node)], [m.B]*3)

    def test_second_work_page_does_not_replace_the_first_page_before_signature(self):
        node = self.node(1)
        node.service.step()
        worker = node.miner(m.A)
        tip = node.head()["head_hash"]
        with patch.object(worker.autonomous, "tell_taken", return_value=None):
            first = worker.open_audit_round(tip)
        self.assertEqual(len(first), 3)
        # A later work page has only a single free slot. The worker always uses page one.
        self.assertEqual(sum(len(x["slots"]) for x in node.service.autonomous.offers(m.A, tip, 1)), 1)
        worker.autonomous.tell_taken(worker, tip, first)
        self.assertEqual(len(ar.TakenKind(node.service.autonomous).pieces()), 3)
        self.assertEqual(len(self.shown(node)), 3)

    def test_second_miner_polling_before_confirmation_cannot_overwrite_the_first(self):
        node = self.node(1)
        node.service.step()
        first, other_worker = node.miner(m.A), node.miner(m.B)
        tip = node.head()["head_hash"]
        with patch.object(first.autonomous, "tell_taken", return_value=None):
            tasks = first.open_audit_round(tip)
        with patch.object(other_worker.autonomous, "tell_taken", return_value=None):
            other_worker.open_audit_round(tip)
        self.assertEqual(self.shown(node), [])
        first.autonomous.tell_taken(first, tip, tasks)
        self.assertEqual([a for a,_ in self.shown(node)], [m.A]*3)
        self.assertEqual(len(ar.TakenKind(node.service.autonomous).pieces()), 3)
