"""ReportSlice: any slice of an owned report batch, with its frontier, gives the batch root and the same paths."""
import os
import random
import sys
import unittest
from hashlib import sha256

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "src", "engine", "gold"))
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "src", "engine", "runtime_host"))
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "src", "protocol"))

from gold_audit_proof import ReportBatch, ReportSlice  # noqa: E402


class Leaf:
    """The parts of a GoldReport a ReportBatch reads."""

    def __init__(self, n):
        self.chain = "11" * 32
        self.request = sha256(b"request %d" % n).hexdigest()
        self.identity = sha256(b"identity %d" % n).digest()
        self.owned_leaf = sha256(b"owned %d" % n).digest()


def _order(leaves):
    """The batch's own order: request ids compared as PGN identities (bytes reversed), not as hex text."""
    return sorted(leaves, key=lambda leaf: bytes.fromhex(leaf.request)[::-1])


def _slice(batch, leaves, first, end, total):
    ordered = _order(leaves)[first:end]
    return ReportSlice([leaf.request for leaf in ordered], [leaf.owned_leaf for leaf in ordered], first, total,
                       batch.frontier(first, end))


class ReportSliceTest(unittest.TestCase):
    def test_every_slice_rebuilds_the_root_and_the_paths(self):
        rng = random.Random(7)
        for total in list(range(1, 40)) + [127, 128, 129, 190, 191, 255, 256, 257, 1000, 4097]:
            leaves = [Leaf(n) for n in range(total)]
            batch = ReportBatch(leaves, owned=True)
            for _ in range(6):
                first = rng.randrange(total)
                end = rng.randrange(first + 1, total + 1)
                part = _slice(batch, leaves, first, end, total)
                self.assertEqual(part.root, batch.root, (total, first, end))
                for request in part.positions:
                    self.assertEqual(part.path_for(request), batch.path_for(request))

    def test_the_whole_batch_as_slices_covers_every_report_once(self):
        total = 1000
        leaves = [Leaf(n) for n in range(total)]
        batch = ReportBatch(leaves, owned=True)
        seen = {}
        for first in range(0, total, 150):
            part = _slice(batch, leaves, first, min(first + 150, total), total)
            self.assertEqual(part.root, batch.root)
            seen.update(part.positions)
        self.assertEqual(seen, batch.positions)

    def test_a_forged_leaf_or_frontier_gives_another_root(self):
        leaves = [Leaf(n) for n in range(300)]
        batch = ReportBatch(leaves, owned=True)
        ordered = _order(leaves)
        frontier = batch.frontier(100, 200)
        forged = [leaf.owned_leaf for leaf in ordered[100:200]]
        forged[5] = sha256(b"forged").digest()
        requests = [leaf.request for leaf in ordered[100:200]]
        self.assertNotEqual(ReportSlice(requests, forged, 100, 300, frontier).root, batch.root)
        honest = [leaf.owned_leaf for leaf in ordered[100:200]]
        bent = list(frontier)
        bent[0] = "00" * 32
        self.assertNotEqual(ReportSlice(requests, honest, 100, 300, bent).root, batch.root)
        with self.assertRaises(ValueError):
            ReportSlice(requests, honest, 101, 300, frontier)  # moved by one: the frontier no longer fits

    def test_malformed_slices_are_refused(self):
        leaves = [Leaf(n) for n in range(10)]
        batch = ReportBatch(leaves, owned=True)
        ordered = _order(leaves)
        requests = [leaf.request for leaf in ordered[2:5]]
        hashes = [leaf.owned_leaf for leaf in ordered[2:5]]
        frontier = batch.frontier(2, 5)
        for args in ((requests, hashes, 2, 4, frontier),            # past the total
                     (requests, hashes, -1, 10, frontier),          # negative first
                     (requests, hashes, 2, 10, frontier + [None]),
                     (requests, hashes, 2, 10, frontier[:-1]),      # frontier too short
                     (requests, hashes, 2, 10, frontier + ["00" * 32]),  # frontier too long
                     (requests, hashes, 2, 10, [f.upper() for f in frontier]),  # not canonical hex
                     (requests[:2], hashes, 2, 10, frontier),       # requests and leaves differ
                     ([requests[0]] * 3, hashes, 2, 10, frontier)):  # a repeated report
            with self.assertRaises(ValueError):
                ReportSlice(*args)


if __name__ == "__main__":
    unittest.main(verbosity=1)
