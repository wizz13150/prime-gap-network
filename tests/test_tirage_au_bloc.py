"""An audit begun one or two seconds after a block starts on the draw it keeps to its end.

Bench of Beta 144 (24 Dec 2026, node D, 7:32 and 7:46): a report reached D a moment before its block, D drew it on that
block, the other nodes held it on the block before. 2 audits of 664 were computed on one draw, then again on the other."""
from collections import Counter
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_audit_jamais_double as once
import test_oui_du_responsable as yes

m, ar = once.m, once.ar


class ADrawAtTheBlock(once.OneSearchPerAudit):
    """Two doors that say yes to the places they own; D is the right one."""

    def setUp(self):
        super().setUp()
        self.enterContext(patch.object(ar.AutonomousWorker, "_keep_ahead", lambda *args: None))
        doors = [("0014" + "1" * 40, "a"), ("0014" + "2" * 40, "b")]
        for node, me in ((self.left, doors[0]), (self.right, doors[1])):
            node.service.gateway.node_loads = SimpleNamespace(
                doors=lambda: list(doors), me=lambda me=me: me, heard=lambda door: 0, sign=yes.wallet_signature,
                verify_signature=lambda owner, sig, msg: yes.wallet_signature(owner, msg) == sig)
        self.doors = doors
        self.settle()

    def settle(self):
        for node in (self.left, self.right):
            with node.service.autonomous.lock:
                node.service.autonomous._owner_view()
        self.now += ar.LISTEN_SECONDS + 1

    def reads_the_block(self, node):
        self.blocks[m.HEIGHT] = m.BLOCK
        node.height = m.HEIGHT
        node.service.step()

    def d_draws_at_the_block(self):
        with self.right.service.autonomous.lock:
            self.right.service.autonomous.prior.clear()  # the reports reach D with the block
        self.reads_the_block(self.right)
        self.settle()

    def owned(self, tasks, door):
        """An audit of the list whose place that door owns."""
        return next(task for task in tasks if ar.AutonomousRounds._owner_of(
            self.doors, ar._report_key(task.job) + (task.slot,)) == self.doors[door])

    def every(self, worker, node):
        """All the audits that node offers now, a report at a time."""
        found = []
        for n in range(once.shown.TICKETS):
            with patch.object(ar, "select_slots", lambda remaining, limit: [r for r in remaining.items() if r[1]][n:n + 1]):
                found += self.takes(worker, node)
        return found

    def draw_of(self, node, task):
        return node.service.autonomous._find(*ar._report_key(task.job))[1].draw.beacon

    def test_a_node_that_reads_the_block_later_follows_the_draw_already_begun(self):
        """The yes names a block this node has not read: it kept its own draw for good, handed the other audit of the
        report on it, and the first one was computed again."""
        self.d_draws_at_the_block()
        a = self.right.miner(m.A)
        task = self.owned(self.every(a, self.right), 1)
        self.assertEqual(task.job.draw.beacon, m.BLOCK)
        self.assertTrue(a.autonomous.tell_taken(a, None, (task,), int(ar.time.time())))
        self.talk(self.left, self.right)
        self.assertNotEqual(self.draw_of(self.left, task), m.BLOCK, "it has not read the block")
        self.reads_the_block(self.left)
        self.assertEqual(self.draw_of(self.left, task), m.BLOCK, "the other audit begins on the same draw")
        self.assertEqual(self.draw_of(self.right, task), m.BLOCK)

    def test_a_card_starts_at_once_on_the_draw_the_other_audit_began_on(self):
        """The other audit has its yes on the block before; D's miner takes this one before that yes reaches D."""
        self.enterContext(patch.object(ar.AutonomousRounds, "_owner_of", staticmethod(lambda doors, place: self.doors[0])))
        self.reads_the_block(self.left)
        b = self.left.miner(m.B)
        first = self.every(b, self.left)[0]  # on the draw from before the block
        self.assertTrue(b.autonomous.tell_taken(b, None, (first,), int(ar.time.time())))
        self.d_draws_at_the_block()
        self.now += ar.OWNER_FALLBACK_SECONDS
        a, drawn = self.right.miner(m.A), Counter()
        samples = a.autonomous.samples

        def counted(worker, task):
            drawn[once.key(task), task.job.draw.beacon] += 1
            return samples(worker, task)
        a.autonomous.samples = counted
        mine = next(t for t in self.every(a, self.right) if once.key(t) == (first.job.draw.report.request, 1 - first.slot))
        self.assertEqual(mine.job.draw.beacon, m.BLOCK)
        self.waited = lambda: self.talk(self.left, self.right)
        self.assertTrue(a.compute(mine), self.events)
        self.assertEqual(drawn, {(once.key(mine), first.job.draw.beacon): 1}, "computed once, on the draw that stands")
        self.waited = lambda: None
        self.talk(self.left, self.right)
        for node in (self.left, self.right):
            found = node.service.autonomous._find(*ar._report_key(mine.job))
            self.assertIn(mine.slot, node.service.autonomous.answers[found[0]], "its answer counts")


def load_tests(loader, tests, pattern):
    return loader.loadTestsFromNames([f"ADrawAtTheBlock.{name}" for name in vars(ADrawAtTheBlock)
                                      if name.startswith("test_")], sys.modules[__name__])


if __name__ == "__main__":
    unittest.main()
