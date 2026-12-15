"""Real Horizon discovery journal, with offline proof builder and Core RPC boundary."""
import json
from pathlib import Path
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

import test_gold_publication_retry as fixture

COIN = 10_000_000_000  # pgn/currency_constants.h, PGN atomic units, not historical RIC


class Publications(unittest.TestCase):
    def setUp(self):
        self.root = Path(self.enterContext(tempfile.TemporaryDirectory()))
        self.templates, self.blocks, self.heights = {}, {}, {}
        self.height, self.target = 1, 28
        self.crash = None
        self.reject = None
        self.starts = []
        self.enterContext(patch.object(fixture.nw, "build_gap_proof", self.build))
        self.enterContext(patch.object(fixture.nw, "assemble_gold_proof",
                                       lambda work, proof, sig: proof["lower_prime"]))

    def ticket(self, number, count=3, genesis="ab" * 32):
        self.request = f"{number:064x}"
        start = 150_000_000_000_000_000_001 + (number - 1) * 250_000_000_000_000
        self.records = [dict(gap=2000 - 2*i, lower_prime=str(start + 10_000*i)) for i in range(count)]
        ticket = f"{number + 100000:064x}"
        self.sealed = dict(report_root=f"{number+200000:064x}", body=dict(
            ticket=ticket, target_numerator=28, target_denominator=1, computed=dict(best=self.records)))
        self.genesis = genesis
        self.folder = self.root / "tickets" / ticket
        self.folder.mkdir(parents=True)
        self.restart()

    def restart(self):
        self.worker = fixture.nw.NetworkWorker.__new__(fixture.nw.NetworkWorker)
        self.worker.root = self.root
        self.worker.address = lambda: "miner"
        self.worker.args = SimpleNamespace(genesis=self.genesis, proof_builder="offline")
        self.worker.rpc = self

    def publish(self):
        return self.worker.submit_gold(self.request, self.sealed, "dd" * 32)

    def build(self, builder, work, computed, lower):
        self.starts.append(lower)
        return dict(details_root="dd" * 32, lower_prime=lower)

    def call(self, method, parameters, **kwargs):
        if method == "getpgnscientificwork":
            self.assertEqual(parameters, [self.request, "dd" * 32])
            return dict(target_numerator=self.target, target_denominator=1, challenge="offline")
        if method == "signmessage":
            return "signature"
        if method == "getpgnscientifictemplate":
            block = f"{len(self.templates) + 1:064x}"
            self.templates[block] = parameters[0]
            return dict(work_verified=True, winner_atomic=str(171 * COIN), block=block, hash=block)
        if method == "submitblock":
            block, = parameters
            if self.reject:
                return self.reject
            self.blocks[block] = self.templates[block]
            self.heights[self.height] = block
            self.height += 1
            return None
        if method == "getblockheader":
            if self.crash == len(self.blocks) and parameters[0] in self.blocks:
                self.crash = False
                raise OSError("interruption after acceptance")
            return dict(confirmations=1 if parameters[0] in self.heights.values() else -1)
        raise AssertionError(method)

    def active_receipts(self):
        heights = {h: n for n, h in self.heights.items()}
        receipts = {}
        for file in (self.folder / "gold-publications").glob("*.json"):
            row = json.loads(file.read_bytes())
            if row["block"] in heights:
                self.assertEqual(row["request_id"], self.request)
                self.assertEqual(row["genesis"], self.genesis)
                self.assertEqual(self.blocks[row["block"]], row["lower_prime"])
                receipts[heights[row["block"]]] = row
        return receipts

    def verify_catalogue(self):
        receipts = self.active_receipts()
        self.assertCountEqual([(x["lower_prime"], x["gap"]) for x in receipts.values()],
                              [(x["lower_prime"], x["gap"]) for x in self.records])
        self.assertEqual(len({x["block"] for x in receipts.values()}), len(self.records))
        self.assertEqual([int(x["winner_atomic"]) for x in receipts.values()],
                         [171 * COIN] * len(self.records))
