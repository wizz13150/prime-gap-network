"""A card takes its next audit while it computes the current one (course zero-doublon52, WIZZ, 20 Dec 2026: each audit
began after a take that waited 3 s at the door for crossing takes, the card idle meanwhile; Alex: "supprime-moi toutes
ces attentes"). The same claim (voie B), the same take, the same door decision, only made earlier: a refused take is
never computed, a sibling card never begins an audit taken ahead, an audit taken ahead and not computed next is let go.
"""
from pathlib import Path
import sys
import tempfile
import threading
import time
from types import SimpleNamespace
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_incident_17dec_unsigned_offer  # noqa: F401  (puts the engine modules on the path, as the other audit tests)
import autonomous_rounds as ar
from compact_audit_worker import CompactAuditHandoff


def audit(number, slot=0):
    report = SimpleNamespace(request=f"{number:064x}", identity=bytes([number]) * 32)
    return ar.Slot(SimpleNamespace(draw=SimpleNamespace(report=report, beacon="cd" * 32)), slot)


def card(root, number):
    h = CompactAuditHandoff.__new__(CompactAuditHandoff)
    h.client = SimpleNamespace(card_root=root, worker=number)
    h.statuses = []
    h.status = h.statuses.append
    return h


class Rounds(ar.AutonomousWorker):
    """The door's take and the native search, timed; nothing else of the worker is used."""

    def __init__(self, refused=()):  # noqa: D107 - only what perform reads
        self.events, self.lock, self.refused = [], threading.Lock(), set(refused)

    def note(self, what):
        with self.lock:
            self.events.append((time.monotonic(), what))

    def _take(self, worker, task):
        name = task.job.draw.report.request[-1]
        self.note(f"take {name} begins")
        time.sleep(0.3)  # the door's wait for crossing takes
        self.note(f"take {name} ends")
        return None if name in self.refused else ("taken", 1000, None)

    def _search(self, worker, task, since):
        name = task.job.draw.report.request[-1]
        self.note(f"compute {name} begins")
        time.sleep(0.3)
        self.note(f"compute {name} ends")
        return None  # nothing sent: the order of takes and computations is what is checked

    def at(self, what):
        return next(t for t, w in self.events if w == what)

    def count(self, what):
        return sum(w == what for _, w in self.events)


class TakeAhead(unittest.TestCase):
    def setUp(self):
        self.root = Path(tempfile.mkdtemp())
        self.card0, self.card1 = card(self.root, 0), card(self.root, 1)

    def test_the_next_take_is_made_while_this_audit_computes(self):
        rounds, first, second = Rounds(), audit(1), audit(2)
        began = time.monotonic()
        rounds.perform(self.card0, first, None, following=second)
        rounds.perform(self.card0, second, None)
        self.assertLess(rounds.at("take 2 begins"), rounds.at("compute 1 ends"))
        self.assertEqual(rounds.count("take 2 begins"), 1, "taken once, never asked again")
        self.assertLess(rounds.at("take 2 ends"), rounds.at("compute 2 begins"), "computed only once taken")
        self.assertLess(time.monotonic() - began, 1.1, "three steps of 0.3 s, not four")

    def test_a_sibling_card_never_begins_an_audit_taken_ahead(self):
        rounds, first, second = Rounds(), audit(1), audit(2)
        rounds.perform(self.card0, first, None, following=second)
        self.assertIs(ar._card_claim(self.card1, second), False, "card 0 holds it")
        rounds.perform(self.card0, second, None)
        claim = ar._card_claim(self.card1, second)
        self.assertNotIn(claim, (None, False), "given back once card 0 is done")
        ar._release_claim(claim)

    def test_an_audit_taken_ahead_and_not_computed_next_is_let_go(self):
        rounds, first, second, third = Rounds(), audit(1), audit(2), audit(3)
        rounds.perform(self.card0, first, None, following=second)
        rounds.perform(self.card0, third, None)
        claim = ar._card_claim(self.card1, second)
        self.assertNotIn(claim, (None, False))
        ar._release_claim(claim)

    def test_a_refused_take_ahead_is_never_computed_nor_asked_again(self):
        rounds, first, second = Rounds(refused={"2"}), audit(1), audit(2)
        rounds.perform(self.card0, first, None, following=second)
        self.assertIs(rounds.perform(self.card0, second, None), False)
        self.assertEqual(rounds.count("take 2 begins"), 1)
        self.assertEqual(rounds.count("compute 2 begins"), 0)


if __name__ == "__main__":
    unittest.main()
