"""Voie B, 20 Dec 2026 (bench zero-doublon7, E02): the two cards of one machine computed one audit. They claim it
in their shared folder before asking the door: the second card, even in the same second, moves to other work."""
import os
from pathlib import Path
import sys
import tempfile
import time
from types import SimpleNamespace
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_incident_17dec_unsigned_offer  # noqa: F401  (puts the engine modules on the path, as the other audit tests)
import autonomous_rounds as ar


def task(slot=0):
    report = SimpleNamespace(request="ab" * 32, identity=bytes(range(32)))
    return SimpleNamespace(job=SimpleNamespace(draw=SimpleNamespace(report=report, beacon="cd" * 32)), slot=slot)


class CardsClaimOneAudit(unittest.TestCase):
    def setUp(self):
        self.root = Path(tempfile.mkdtemp())
        self.card0 = SimpleNamespace(card_root=self.root, worker=0, statuses=[])
        self.card1 = SimpleNamespace(card_root=self.root, worker=1, statuses=[])

    def test_the_second_card_never_begins_the_audit(self):
        claim = ar._card_claim(self.card1, task())
        self.assertIsInstance(claim, Path)
        self.assertIs(ar._card_claim(self.card0, task()), False)
        self.assertIsInstance(ar._card_claim(self.card0, task(slot=1)), Path, "another audit is free")
        claim.unlink()
        self.assertIsInstance(ar._card_claim(self.card0, task()), Path, "free again once the first card is done")

    def test_a_claim_left_by_a_card_that_died_lapses_with_the_lease(self):
        claim = ar._card_claim(self.card1, task())
        old = time.time() - ar.SEARCH_HOLD_SECONDS - 5
        os.utime(claim, (old, old))
        self.assertIsInstance(ar._card_claim(self.card0, task()), Path)

    def test_perform_moves_on_and_releases_its_claim(self):
        rounds = ar.AutonomousWorker.__new__(ar.AutonomousWorker)
        seen = []
        rounds._perform = lambda worker, t, submit: seen.append(worker.worker) or True
        held = ar._card_claim(self.card1, task())
        self.card0.status = self.card0.statuses.append
        self.assertFalse(rounds.perform(self.card0, task(), None))
        self.assertEqual(seen, [])
        held.unlink()
        self.assertTrue(rounds.perform(self.card0, task(), None))
        self.assertEqual(seen, [0])
        self.assertEqual(list((self.root / "audit-claims").iterdir()), [], "released after the audit")

    def test_a_miner_without_sibling_cards_claims_nothing(self):
        self.assertIsNone(ar._card_claim(SimpleNamespace(), task()))


if __name__ == "__main__":
    unittest.main()
