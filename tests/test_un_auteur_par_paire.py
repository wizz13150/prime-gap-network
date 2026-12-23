"""Bench zero-doublon39 (WIZZ, 20 Dec 2026): miner E01 answered audit 0 of report 10 at 07:45:15, a block came at
07:45:17, the door handed audit 1 of the same report to E01 (07:45:22). Core qualifies a pair of two distinct authors
only ("Need distinct actors"): the pair was refused at every turn and the report never reached a block. Bench
zero-doublon-L10 (19 Dec 2026): node B computed both audits of ticket 1 the same way.

1. A pair never keeps two answers of one author (universal and solo draws excepted): the second is dropped and its
   slot goes to another miner at once.
2. An answer that reaches a report's prior key while refresh moves the report into its block follows the report."""
from pathlib import Path
from threading import RLock
from types import SimpleNamespace
import sys
import time
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_audit_jamais_double  # noqa: F401  (sets the engine's import path)
import autonomous_rounds as ar


def job(universal=False, solo=False, request="req", beacon="b8"):
    report = SimpleNamespace(request=request, identity=bytes(range(32)))
    return SimpleNamespace(draw=SimpleNamespace(universal=universal, solo=solo, report=report, beacon=beacon),
                           placed=SimpleNamespace(deposit="d", height=8))


def rounds():
    r = ar.AutonomousRounds.__new__(ar.AutonomousRounds)
    r.lock, r.answers, r.offered, r.held, r.touched, r.jobs, r.prior = RLock(), {}, {}, {}, set(), {}, {}
    r.curve, r.qualified = None, []
    r.service = SimpleNamespace(stats={"errors": 0}, receipt_pieces={},
                                qualify_placed=lambda j, curve, answers: r.qualified.append(answers))
    return r


def answer(actor, slot):
    return SimpleNamespace(actor=actor, slot=slot)


class APairHasTwoAuthors(unittest.TestCase):
    def setUp(self):
        self.r, self.job = rounds(), job()
        self.r.jobs = {"s": (self.job, None)}
        key = ar._report_key(self.job)
        far = time.monotonic() + 600
        self.r.held = {key: {1: {"sig-e01": ("E01", far, None), "sig-d": ("D", far, None)}}}
        self.r.answers = {"s": {0: answer("E01", 0), 1: answer("E01", 1)}}

    def test_a_pair_of_one_author_is_never_sent_to_core_and_its_second_slot_is_freed(self):
        self.r._qualify("s")
        self.assertEqual(self.r.qualified, [])
        self.assertEqual(sorted(self.r.answers["s"]), [0])
        takes = self.r.held[ar._report_key(self.job)][1]
        self.assertEqual(takes["sig-e01"][1], 0)          # E01's take on slot 1 ends now
        self.assertGreater(takes["sig-d"][1], time.monotonic())  # another miner's take stays
        # offers() never hands E01 the other audit of a report it answered: slot 1 goes to another miner
        self.assertTrue(any(a.actor == "E01" for a in self.r.answers["s"].values()))

    def test_two_authors_are_sent_to_core(self):
        self.r.answers = {"s": {0: answer("E01", 0), 1: answer("D", 1)}}
        self.r._qualify("s")
        self.assertEqual(len(self.r.qualified), 1)

    def test_a_universal_or_solo_draw_keeps_one_author(self):
        for kind in (dict(universal=True), dict(solo=True)):
            r, j = rounds(), job(**kind)
            r.jobs, r.answers = {"s": (j, None)}, {"s": {0: answer("E01", 0), 1: answer("E01", 1)}}
            r._qualify("s")
            self.assertEqual(len(r.qualified), 1, kind)

    def test_two_cards_take_both_places_only_when_one_author_is_allowed(self):
        # Bench 62, E02: both offers preceded the first answer. The second answer got HTTP 400 ten times.
        for kind in ({}, dict(universal=True), dict(solo=True)):
            with self.subTest(kind=kind), patch.object(ar, "HEAD_WAIT_STEPS", 0):
                r = ar.AutonomousRounds(SimpleNamespace(genesis="ab" * 32), None, None)
                j = job(request="12" * 32, beacon="34" * 32, **kind)
                request, report = ar._report_key(j)
                subject = ar.prior_key(request)
                r.prior[request] = j, None, 1
                miner, other = "0014" + "02" * 20, "0014" + "03" * 20
                r.offered[subject] = {(1, miner), (0, miner), (0, other)}

                def take(actor, slot):
                    return r.note_taken(actor, j.draw.beacon, actor + str(slot), request,
                                        [[request, report, j.draw.beacon, slot]], int(time.time()))["accepted"]

                self.assertTrue(take(miner, 1))
                self.assertEqual(take(miner, 0), bool(kind))
                if not kind:
                    self.assertTrue(take(other, 0))
                    r.held.clear()
                    r.answers[subject] = {1: answer(miner, 1)}
                    self.assertFalse(take(miner, 0), "an earlier offer outlived the first answer")


class AstraNoGo0814(unittest.TestCase):
    def test_a_valid_pair_is_never_broken_by_a_late_answer_of_one_of_its_authors(self):
        r, j = rounds(), job()
        r.jobs = {"s": (j, None)}
        merged = r._merge_pair(j, {0: answer("E01", 0), 1: answer("D", 1)}, {1: answer("E01", 1)})
        self.assertEqual({s: a.actor for s, a in merged.items()}, {0: "E01", 1: "D"})
        merged = r._merge_pair(j, {0: answer("E01", 0)}, {1: answer("E01", 1)}, {1: answer("D", 1)})
        self.assertEqual({s: a.actor for s, a in merged.items()}, {0: "E01", 1: "D"})
        merged = r._merge_pair(j, {1: answer("E01", 1)}, {0: answer("E01", 0)})
        self.assertEqual(len(merged), 1)

    def test_qualify_of_a_report_gone_meanwhile_returns(self):
        r = rounds()
        r.answers = {"s": {0: answer("E01", 0), 1: answer("D", 1)}}
        r._qualify("s")
        self.assertEqual(r.qualified, [])


class ALateAnswerFollowsItsReport(unittest.TestCase):
    def test_an_answer_left_on_the_prior_key_goes_to_the_block_job(self):
        r, prior_job, block_job = rounds(), job(), job()
        r.jobs = {"s": (block_job, None)}
        r.answers = {ar.prior_key("req"): {0: answer("E01", 0)}}
        r.offered = {ar.prior_key("req"): {(0, "E01")}}
        r._carry_prior("req", prior_job)
        self.assertEqual(r.answers["s"][0].actor, "E01")
        self.assertIn((0, "E01"), r.offered["s"])
        self.assertIn("req", r.touched)

    def test_an_answer_of_another_draw_is_not_carried(self):
        r = rounds()
        r.jobs = {"s": (job(beacon="b9"), None)}
        r.answers = {ar.prior_key("req"): {0: answer("E01", 0)}}
        r._carry_prior("req", job(beacon="b8"))
        self.assertNotIn("s", r.answers)


if __name__ == "__main__":
    unittest.main()
