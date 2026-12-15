"""D41 · Le gagnant B fait entrer le rapport de A. La preuve reçue doit conserver son Gold."""
import sqlite3
import unittest

import test_expired_self_reports as f
from relay_gold import PlacedBatchKind


class D41(unittest.TestCase):
    # Reuse M11's URI-backed store plus a distinct in-memory database for the winner.
    restart = f.Expiry.restart
    payload = f.Expiry.payload

    def setUp(self):
        f.Expiry.setUp(self)
        source = "file:m15-winning-peer?mode=memory&cache=shared"
        peer_db = sqlite3.connect(source)
        self.addCleanup(peer_db.close)
        self.assertEqual(peer_db.execute("PRAGMA database_list").fetchone()[2], "")
        winner = f.Gateway(source, lambda: self.now)
        claimant, carrier = f.reservation(26), f.reservation(59, f.BOB)
        winning_store = winner.gold_settlement
        for piece in (claimant, carrier):
            self.assertTrue(winning_store.stage_report(self.payload(piece))["report_staged"])
        self.assertFalse(self.settlement.stage_report(self.payload(claimant))["report_included"])
        batches = winning_store.batches
        first, second = [batches.prepare(dict(head_hash=f.PARENT, request_id=row.request))
                         for row in (claimant, carrier)]
        self.assertEqual(first["commitment"], second["commitment"])
        self.assertNotEqual(first["position"], second["position"])
        with peer_db:
            batches.accept(peer_db, (f.CHAIN, f.PARENT, carrier.request), first["commitment"], f.BLOCK, 22)
        for g in (self.g, winner):
            g.tip = f.BLOCK
            g.roots[f.BLOCK] = first["commitment"]
            def read(op, args, previous=g._call):
                if op == "getblockheader" and args == [f.BLOCK]:
                    return dict(hash=f.BLOCK, height=22, previousblockhash=f.PARENT, confirmations=1)
                return previous(op, args)
            g._call = read
        packet, = PlacedBatchKind(winner).pieces()
        receiver = PlacedBatchKind(self.g)
        self.assertIs(receiver.verify(packet), True)
        receiver.deliver(packet)
        position = self.settlement.batches.report_place(claimant.request, f.ALICE, 22)
        self.assertEqual((position['block'], position['path']), (f.BLOCK, first['path']))
        self.assertEqual(self.db.execute("SELECT count(*) FROM compact_gold_batches").fetchone()[0], 0)
        self.assertEqual(self.db.execute("SELECT count(*) FROM compact_gold_reports").fetchone()[0], 1)
        self.observed = self.settlement.stage_report(self.payload(claimant))

    @unittest.expectedFailure
    def test_defaut_ouvert_preuve_du_pair_sans_reprise_du_gold(self):
        # The verified commitment must be used instead of staging A a second time.
        self.assertEqual((self.observed['report_included'], self.observed.get('initial_gold_retry')),
                         (True, True), 'D41 · preuve vérifiée, reprise du premier Gold absente')
