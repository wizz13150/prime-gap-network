"""A node reads each block once: newest first, across restarts, reorganisations and an unreadable file."""
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest

import test_autonomous_audits as m
import witness_curve
from autonomous_audits import Placed
from autonomous_deposit import Deposit
from autonomous_index import CHUNK, DEPTH, ReportIndex
from unittest.mock import patch

FIRST = 100


class ReportIndexTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with patch.object(m, "key", witness_curve):
            cls.deposits = [Deposit.read(m.CHAIN, m.submit(number, False).script, witness_curve, m.verify)
                            for number in (1, 2, 3)]

    def setUp(self):
        folder = TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.path = Path(folder.name) / "reports"
        self.branch, self.reports, self.reads = {}, {}, []

    def hash(self, height):
        return "%064x" % (height * 1000 + self.branch.get(height, 0))

    def place(self, number, height):
        self.reports[height] = self.deposits[number]

    def read(self, height):
        self.reads.append(height)
        at, deposit = self.hash(height), self.reports.get(height)
        return at, self.hash(height - 1), () if deposit is None else (Placed(deposit, height, at, 1, ("ab" * 32,)),)

    def index(self):
        return ReportIndex(m.CHAIN, self.path)

    def advance(self, index, height):
        done = index.advance(FIRST, height, self.hash, self.read)
        index.keep()
        return done

    def heights(self, index):
        return [p.height for p in index.pending().values()]

    def test_the_newest_blocks_first_then_the_whole_chain_once(self):
        self.place(0, FIRST + 3)
        self.place(1, FIRST + 1000)
        index, tip = self.index(), FIRST + 1000
        self.assertFalse(self.advance(index, tip))
        self.assertEqual(self.reads, list(range(tip, tip - CHUNK, -1)))
        self.assertEqual(self.heights(index), [FIRST + 1000])
        index = self.index()  # a restart in the middle of the reading
        while not self.advance(index, tip):
            pass
        self.assertEqual(sorted(self.reads), list(range(FIRST, tip + 1)))
        self.assertEqual(self.heights(index), [FIRST + 3, FIRST + 1000])
        self.assertLessEqual(len(index.blocks), DEPTH + 1)
        self.reads.clear()
        index = self.index()
        self.assertTrue(self.advance(index, tip))
        self.assertTrue(self.advance(index, tip + 1))
        self.assertEqual(self.reads, [tip + 1])
        self.assertEqual(self.heights(index), [FIRST + 3, FIRST + 1000])

    def test_a_settled_report_is_forgotten_and_comes_back_with_a_reorganisation(self):
        self.place(0, FIRST + 5)
        self.place(1, FIRST + 8)
        index = self.index()
        self.assertTrue(self.advance(index, FIRST + 10))
        for subject in list(index.pending()):
            index.settle(subject)
        index.keep()
        index = self.index()
        self.assertTrue(self.advance(index, FIRST + 10))
        self.assertEqual(self.heights(index), [])
        self.reads.clear()
        for h in range(FIRST + 7, FIRST + 12):
            self.branch[h] = 1
        self.reports.pop(FIRST + 8)
        self.assertTrue(self.advance(index, FIRST + 11))
        self.assertEqual(self.reads, list(range(FIRST + 7, FIRST + 12)))
        self.assertEqual(self.heights(index), [FIRST + 5])  # asked again: what settled it may have left
        self.assertEqual(self.heights(self.index()), [FIRST + 5])

    def test_a_shorter_branch_is_followed(self):
        self.place(0, FIRST + 5)
        index = self.index()
        self.advance(index, FIRST + 10)
        self.assertTrue(self.advance(index, FIRST + 4))
        self.assertEqual(self.heights(index), [])
        self.assertTrue(self.advance(index, FIRST + 6))
        self.assertEqual(self.heights(index), [FIRST + 5])

    def test_a_branch_deeper_than_the_kept_blocks_is_read_again(self):
        self.place(0, FIRST + 2)
        index, tip = self.index(), FIRST + DEPTH + 40
        while not self.advance(index, tip):
            pass
        for h in range(FIRST, tip + 2):
            self.branch[h] = 1
        self.reads.clear()
        while not self.advance(index, tip + 1):
            pass
        self.assertEqual(sorted(self.reads), list(range(FIRST, tip + 2)))
        self.assertEqual([p.block for p in index.pending().values()], [self.hash(FIRST + 2)])

    def test_old_settled_blocks_leave_and_an_old_waiting_report_stays(self):
        self.place(0, FIRST + 1)
        self.place(1, FIRST + 2)
        index = self.index()
        self.advance(index, FIRST + 2)
        index.settle(next(p.subject for p in index.pending().values() if p.height == FIRST + 2))
        for tip in range(FIRST + 3, FIRST + DEPTH + 30):
            self.assertTrue(self.advance(index, tip))
        self.assertEqual(self.heights(index), [FIRST + 1])
        self.assertNotIn(FIRST + 2, index.blocks)
        self.assertFalse(index.settled)
        index = self.index()
        self.assertEqual(self.heights(index), [FIRST + 1])
        self.assertEqual(next(iter(index.pending().values())).deposit, self.deposits[0])

    def test_an_old_report_settled_late_comes_back_when_that_block_leaves(self):
        """Astra, 16 Dec 2026: a report of block 10 settled in block 300, then block 300 alone is replaced."""
        self.place(0, FIRST)
        index, late = self.index(), FIRST + DEPTH + 10
        while not self.advance(index, late):
            pass
        index.settle(next(iter(index.pending())))
        index.keep()
        self.assertNotIn(FIRST, index.blocks)
        index = self.index()
        self.reads.clear()
        self.branch[late] = 1
        self.assertTrue(self.advance(index, late))
        self.assertEqual(self.reads, [late, FIRST])
        self.assertEqual(self.heights(index), [FIRST])
        # Settled again, it is forgotten for good once no reorganisation can undo it.
        index.settle(next(iter(index.pending())))
        for tip in range(late, late + DEPTH + 2):
            self.assertTrue(self.advance(index, tip))
        self.assertFalse(index.dropped or index.again or index.settled)

    def test_a_block_read_again_on_a_passing_branch_is_not_kept(self):
        """Astra, 16 Dec 2026: while block 10 is read again, a branch without its report is active for a moment."""
        self.place(0, FIRST)
        index, late = self.index(), FIRST + DEPTH + 10
        while not self.advance(index, late):
            pass
        index.settle(next(iter(index.pending())))
        index.keep()
        self.branch[late] = 1

        def passing(height):
            if height != FIRST:
                return self.read(height)
            kept, self.branch[height] = self.reports.pop(height), 1
            found = self.read(height)
            self.reports[height] = kept
            del self.branch[height]
            return found

        self.assertFalse(index.advance(FIRST, late, self.hash, passing))
        index.keep()
        self.assertTrue(self.advance(index, late + 1))
        self.assertEqual(self.heights(index), [FIRST])

    def test_the_branch_changes_during_the_reading(self):
        """Astra, 16 Dec 2026: block 300 read on the old branch, then block 301 on the new one."""
        index, tip = self.index(), FIRST + 20
        self.assertTrue(self.advance(index, tip))
        self.place(0, tip + 1)  # the report of the true block tip + 1
        read, report = self.read, self.reports.pop(tip + 1)

        def switching(height):
            found = read(height)
            if height == tip + 1:  # the node changes branch just after this block was read
                self.branch[height], self.reports[height] = 1, report
            return found

        self.assertFalse(index.advance(FIRST, tip + 2, self.hash, switching))
        self.assertTrue(self.advance(index, tip + 2))
        self.assertEqual(self.heights(index), [tip + 1])
        self.assertEqual([index.blocks[h][0] for h in (tip, tip + 1, tip + 2)],
                         [self.hash(h) for h in (tip, tip + 1, tip + 2)])

    def test_the_branch_changes_while_the_old_blocks_are_read(self):
        index, tip, read = self.index(), FIRST + CHUNK + 10, self.read
        self.assertFalse(self.advance(index, tip))
        for h in range(FIRST, tip + 1):
            self.branch[h] = 1
        self.assertFalse(index._read(index.low - 1, read))
        while not self.advance(index, tip):
            pass
        self.assertEqual({h: at for h, (at, _) in index.blocks.items()},
                         {h: self.hash(h) for h in range(FIRST, tip + 1)})

    def test_a_late_node_keeps_no_settlement_of_a_block_it_has_not_read(self):
        """Astra, 16 Dec 2026: 65 blocks behind, the index is at 299 when the tip 300 says settled."""
        index, tip = self.index(), FIRST + 5
        self.assertTrue(self.advance(index, tip))
        self.assertTrue(index.stands_on(self.hash(tip)))
        self.assertFalse(self.advance(index, tip + CHUNK + 1))
        self.assertFalse(index.stands_on(self.hash(tip + CHUNK + 1)))
        self.assertTrue(self.advance(index, tip + CHUNK + 1))
        self.assertTrue(index.stands_on(self.hash(tip + CHUNK + 1)))

    def test_an_unreadable_or_foreign_file_costs_only_a_new_reading(self):
        self.place(0, FIRST + 1)
        for content in (b"not a database", b""):
            self.path.write_bytes(content)
            index = self.index()
            self.assertTrue(self.advance(index, FIRST + 3))
            self.assertEqual(self.heights(index), [FIRST + 1])
            self.path.unlink()
        self.advance(self.index(), FIRST + 3)
        self.assertEqual(ReportIndex("00" * 32, self.path).high, None)


if __name__ == "__main__":
    unittest.main()
