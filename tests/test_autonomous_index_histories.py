"""Random chain histories: whatever branch changes, delays and restarts a node met, its index ends with exactly
the reports that a full reading of the final chain finds. Three losses found by Astra on 16 Dec 2026 were one of these."""
from pathlib import Path
import random
from tempfile import TemporaryDirectory
from types import SimpleNamespace
import unittest
from unittest.mock import patch

import autonomous_index
from autonomous_audits import Placed
from autonomous_index import ReportIndex

FIRST, DEPTH, CHUNK = 10, 12, 2


class Stub:
    """A deposit reduced to its subject."""
    def __init__(self, number):
        self.report = SimpleNamespace(number=number)
        self.number = number

    def script(self):
        return self.number.to_bytes(4, "big")

    @staticmethod
    def read(_, script, *__):
        return Stub(int.from_bytes(script, "big"))


class Chain:
    """Blocks with the reports they carry and the reports they settle."""
    def __init__(self, rng):
        self.rng, self.blocks, self.count = rng, [], 0
        self.extend(FIRST + 1)

    def extend(self, number):
        for _ in range(number):
            self.count += 1
            height = len(self.blocks)
            waiting = sorted(self.waiting())
            settles = {s for s in waiting if self.rng.random() < .04}
            carries = ((self.count,) if height >= FIRST and self.rng.random() < .8 else ())
            self.blocks.append((f"{self.count:064x}", carries, settles))

    def waiting(self):
        carried = {s for _, carries, _ in self.blocks[FIRST:] for s in carries}
        return carried - {s for _, _, settles in self.blocks for s in settles}

    def leave(self, depth):
        keep = max(FIRST, len(self.blocks) - depth)
        lost = len(self.blocks) - keep
        del self.blocks[keep:]
        self.extend(lost + 1)

    def hash(self, height):
        return self.blocks[height][0]


class Histories(unittest.TestCase):
    def setUp(self):
        folder = TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.folder = Path(folder.name)
        for name, value in (("DEPTH", DEPTH), ("CHUNK", CHUNK), ("Deposit", Stub)):
            change = patch.object(autonomous_index, name, value)
            change.start()
            self.addCleanup(change.stop)
        change = patch.object(Placed, "subject", property(lambda placed: placed.deposit.number), create=True)
        change.start()
        self.addCleanup(change.stop)

    def turn(self, index, chain, shake=None):
        """One refresh of the service (autonomous_rounds.refresh): read, ask the chain about each report, keep."""
        tip, height = chain.hash(len(chain.blocks) - 1), len(chain.blocks) - 1

        def read(h):
            if shake is not None and shake.random() < .15:
                chain.leave(shake.randint(1, 2 * DEPTH))
            at, carries, _ = chain.blocks[h]
            return at, chain.hash(h - 1), tuple(Placed(Stub(s), h, at, 1, ()) for s in carries)

        done = index.advance(FIRST, height, chain.hash, read)
        if chain.blocks[-1][0] != tip:
            return False  # the head moved: the service starts again without keeping anything
        waiting = chain.waiting()
        for subject in list(index.pending()):
            if subject not in waiting and index.stands_on(tip):
                index.settle(subject)
        index.keep()
        return done

    def test_the_index_always_ends_with_the_reports_of_a_full_reading(self):
        for seed in range(40):
            rng = random.Random(seed)
            chain, path = Chain(rng), None if seed % 25 else self.folder / str(seed)
            index = ReportIndex("chain", path)
            for _ in range(60):
                event = rng.random()
                if event < .2:
                    chain.extend(1)
                elif event < .3:
                    chain.extend(rng.randint(2, 2 * DEPTH))  # the node was off or late
                elif event < .55:
                    chain.leave(rng.randint(1, 2 * DEPTH))
                elif event < .6 and path is not None:
                    index = ReportIndex("chain", path)
                elif event < .75:  # a quiet time: the node reads all it can
                    for _ in range(len(chain.blocks) // CHUNK):
                        chain.extend(rng.random() < .3)
                        self.turn(index, chain)
                if self.turn(index, chain, rng if rng.random() < .2 else None):
                    self.assertEqual(set(index.pending()), chain.waiting(), f"History {seed}")
            for _ in range(len(chain.blocks) // CHUNK + 5):
                if self.turn(index, chain):
                    break
            else:
                self.fail(f"History {seed}: the reading never ends")
            self.turn(index, chain)
            self.assertEqual(set(index.pending()), chain.waiting(), f"History {seed}")


if __name__ == "__main__":
    unittest.main()
