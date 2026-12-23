"""Voie B, 20 Dec 2026 (bench zero-doublon7, E02): the two cards of one machine computed one audit. They claim it
in their shared folder before asking the door: the second card, even in the same second, moves to other work.
Astra's review: the claim is read through the real audit handoff (its client holds card_root), it is an operating
system lock (a card that dies releases it, the file is never removed), and a claim that cannot be taken defers
the audit, never computes it unclaimed."""
from pathlib import Path
import subprocess
import sys
import tempfile
from types import SimpleNamespace
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_incident_17dec_unsigned_offer  # noqa: F401  (puts the engine modules on the path, as the other audit tests)
import autonomous_rounds as ar
from compact_audit_worker import CompactAuditHandoff


def task(slot=0):
    report = SimpleNamespace(request="ab" * 32, identity=bytes(range(32)))
    return SimpleNamespace(job=SimpleNamespace(draw=SimpleNamespace(report=report, beacon="cd" * 32)), slot=slot)


def handoff(root, card):
    """What perform really gets: the audit handoff, whose client the desktop worker gave card_root and worker."""
    h = CompactAuditHandoff.__new__(CompactAuditHandoff)
    h.client = SimpleNamespace(card_root=root, worker=card)
    h.statuses = []
    h.status = h.statuses.append
    return h


class CardsClaimOneAudit(unittest.TestCase):
    def setUp(self):
        self.root = Path(tempfile.mkdtemp())
        self.card0, self.card1 = handoff(self.root, 0), handoff(self.root, 1)

    def test_the_second_card_never_begins_the_audit(self):
        claim = ar._card_claim(self.card1, task())
        self.assertNotIn(claim, (None, False))
        self.assertIs(ar._card_claim(self.card0, task()), False)
        other = ar._card_claim(self.card0, task(slot=1))
        self.assertNotIn(other, (None, False), "another audit is free")
        ar._release_claim(other)
        ar._release_claim(claim)
        again = ar._card_claim(self.card0, task())
        self.assertNotIn(again, (None, False), "free again once the first card is done")
        ar._release_claim(again)
        self.assertEqual(len(list((self.root / "audit-claims").iterdir())), 2, "claim files are never removed")

    def test_a_card_that_dies_releases_its_claim(self):
        name = ar._card_claim(self.card1, task())
        path = name.name
        ar._release_claim(name)
        code = ("import sys, time; sys.path[:0] = %r; import test_incident_17dec_unsigned_offer, autonomous_rounds as ar\n"
                "from types import SimpleNamespace as N\n"
                "w = N(client=N(card_root=%r, worker=1))\n"
                "r = N(request='ab' * 32, identity=bytes(range(32)))\n"
                "c = ar._card_claim(w, N(job=N(draw=N(report=r, beacon='cd' * 32)), slot=0))\n"
                "print('held' if c not in (None, False) else 'not', flush=True); time.sleep(30)\n"
                % ([str(Path(__file__).resolve().parent)], str(self.root)))
        card = subprocess.Popen([sys.executable, "-c", code], stdout=subprocess.PIPE, text=True)
        try:
            self.assertEqual(card.stdout.readline().strip(), "held")
            self.assertIs(ar._card_claim(self.card0, task()), False, "the other process holds it")
        finally:
            card.kill()
            card.wait()
        import time
        for _ in range(30):  # Windows releases a dead process's locks shortly after it ends: the audit only waits
            claim = ar._card_claim(self.card0, task())
            if claim not in (None, False):
                break
            time.sleep(0.1)
        self.assertNotIn(claim, (None, False), "a card that died gave it back: %s" % path)
        ar._release_claim(claim)

    def test_perform_moves_on_and_releases_its_claim(self):
        rounds = ar.AutonomousWorker.__new__(ar.AutonomousWorker)
        seen = []
        rounds._perform = lambda worker, t, submit, _: seen.append(worker.client.worker) or True
        held = ar._card_claim(self.card1, task())
        self.assertFalse(rounds.perform(self.card0, task(), None))
        self.assertEqual(seen, [])
        ar._release_claim(held)
        self.assertTrue(rounds.perform(self.card0, task(), None))
        self.assertEqual(seen, [0])
        claim = ar._card_claim(self.card1, task())
        self.assertNotIn(claim, (None, False), "released after the audit")
        ar._release_claim(claim)

    def test_the_claim_lasts_until_the_answer_is_sent(self):
        """Bench zero-doublon51 (WIZZ, 20 Dec 2026, E05): the claim was let go once the answer was queued; the second
        card took it, found the answer kept and unconfirmed, and sent it again. It lasts until the sending is over."""
        rounds = ar.AutonomousWorker.__new__(ar.AutonomousWorker)
        sent, queued = [], []
        rounds._perform = lambda worker, t, submit, _: submit(lambda: sent.append(worker.client.worker) or True) or True
        self.assertTrue(rounds.perform(self.card0, task(), queued.append))
        self.assertEqual((len(queued), sent), (1, []), "queued, not sent yet")
        self.assertIs(ar._card_claim(self.card1, task()), False, "the sibling waits while the answer is queued")
        self.assertTrue(queued[0]())
        self.assertEqual(sent, [0])
        claim = ar._card_claim(self.card1, task())
        self.assertNotIn(claim, (None, False), "released once sent")
        ar._release_claim(claim)

    def test_a_failed_sending_releases_the_claim_too(self):
        rounds = ar.AutonomousWorker.__new__(ar.AutonomousWorker)
        queued = []

        def boom():
            raise OSError("door gone")
        rounds._perform = lambda worker, t, submit, _: submit(boom) or True
        rounds.perform(self.card0, task(), queued.append)
        self.assertIs(ar._card_claim(self.card1, task()), False)
        with self.assertRaises(OSError):
            queued[0]()
        claim = ar._card_claim(self.card1, task())
        self.assertNotIn(claim, (None, False))
        ar._release_claim(claim)

    def test_a_claim_that_cannot_be_taken_defers_the_audit(self):
        blocked = handoff(self.root / "not-a-folder", 0)
        (self.root / "not-a-folder").write_text("a file where the folder should be")
        self.assertIs(ar._card_claim(blocked, task()), False)

    def test_a_miner_without_sibling_cards_claims_nothing(self):
        self.assertIsNone(ar._card_claim(SimpleNamespace(client=SimpleNamespace()), task()))


if __name__ == "__main__":
    unittest.main()
