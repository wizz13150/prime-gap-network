"""An audit is taken right before its computation, never while the card computes another one.

Bench zero-doublon58 (WIZZ, 21 Dec 2026), report of range 115: E17 computed slot 0 from 05:25:54 and took slot 1 ahead
meanwhile. A began slot 1 at 05:25:59. At 05:26:15 E17 began it too, on a decision nobody asked again, and stopped
3 s later: one audit computed by two miners at once. Taking ahead (cf93bc5a) saved the door's 3 s wait; it is gone.
"""
import inspect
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
        time.sleep(0.9)  # longer than a take, as on the bench (20 s against 3 s)
        self.note(f"compute {name} ends")
        return None  # nothing sent: the order of takes and computations is what is checked

    def at(self, what):
        return next(t for t, w in self.events if w == what)

    def count(self, what):
        return sum(w == what for _, w in self.events)


def run(rounds, worker, audits, between=lambda number: None):
    """The ticket loop's run over its prepared audits (light_ticket_cycle.run_audits): the engine that took ahead was
    given the next audit with the current one."""
    ahead = "following" in inspect.signature(ar.AutonomousWorker.perform).parameters
    for index, task in enumerate(audits):
        extra = {"following": audits[index + 1]} if ahead and index + 1 < len(audits) else {}
        rounds.perform(worker, task, None, **extra)
        between(index)


class TakenRightBeforeItsComputation(unittest.TestCase):
    def setUp(self):
        self.root = Path(tempfile.mkdtemp())
        self.card0 = card(self.root, 0)

    def test_an_audit_a_rival_began_meanwhile_is_never_computed(self):
        rounds = Rounds()
        # A takes audit 2 while this card (E17) computes audit 1: the door refuses it from then on.
        run(rounds, self.card0, [audit(1), audit(2)], lambda index: rounds.refused.add("2"))
        self.assertEqual(rounds.count("compute 1 begins"), 1)
        self.assertEqual(rounds.count("compute 2 begins"), 0, "a rival computes it: this card never begins it")

    def test_each_take_follows_the_end_of_the_computation_before_it(self):
        rounds = Rounds()
        run(rounds, self.card0, [audit(1), audit(2), audit(3)])
        self.assertEqual([what for _, what in rounds.events],
                         [f"{act} {n} {edge}" for n in "123" for act in ("take", "compute") for edge in ("begins", "ends")])


if __name__ == "__main__":
    unittest.main()
