"""Shared incident harness. Only the RPC chain and the native proof/signing boundary are fixtures."""
import unittest
from unittest.mock import patch

import test_open_audit_recovery as f
import test_chain_gold_claims as claims

relay, worker, data = f.relay, f.worker, f.f


class AuditFork(unittest.TestCase):
    # Reuse the production service + relay fixture, not its test methods.
    setUp = f.Recovery.setUp
    miner = f.Recovery.miner
    saved = f.Recovery.saved

    def change_tip(self, digest, *, beacon=None):
        self.core.head = self.core.branch[self.core.height] = digest
        if beacon is not None:
            self.core.beacon = beacon

    def mine_until(self, height):
        while self.core.height < height:
            self.core.mine()


class ClaimsView(unittest.TestCase):
    def setUp(self):
        self.core = claims.FakeCore()
        self.view = claims.ChainGoldClaims(self.core.call)

    def above(self, height):
        while len(self.core.blocks) < height:
            self.core.add(5000 + len(self.core.blocks))

    def pending(self, only):
        head = dict(head_height=len(self.core.blocks), head_hash=self.core.blocks[-1][0])
        return [row['range'] + 1 for row in self.view.pending(head) if row['range'] + 1 in only]
