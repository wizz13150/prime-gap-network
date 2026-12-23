"""Bench zero-doublon40 (20 Dec 2026), the two stops.

ALEX, 09:20: report 23 of node A (ticket 24) was placed in block 10. Door D held it on the report's own block (10),
the doors A, B and C on the block before (9), drawn before the block. D's miner answered audit 0 on block 10 (accepted
09:12:12), E07 answered audit 1 on block 9 (09:12:46). Each door judged the other's answer "not yet", for good; D
then chose the draw of block 9 and set its own answer aside. D's search kept audit 0 held for its hour on every door:
nobody computed it again and the report never reached a block.

1. An answer to a placed report on another draw a door accepts is kept beside its own, never ignored: the draw that
   has the answers is chosen alike on every door (_choose), and the answers set aside travel to the neighbours.
2. A take whose answer is set aside or dropped is given back at once: its slot goes to another miner. A take its miner
   signed since on the chosen draw stays.

WIZZ, 09:11: a reservation reached node B 9 s late. Reports were staged on the relay's own thread (2 to 3 s each)
since the writer thread was removed: it is back.
"""
from pathlib import Path
from threading import RLock
from types import SimpleNamespace
import sys
import threading
import time
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_audit_jamais_double  # noqa: F401  (sets the engine's import path)
import autonomous_rounds as ar
from self_reservations import HOUR
from relay_gold import decode_piece

GENESIS = "7f" * 32
SUBJECT = "19" * 32          # report 23 in block 10 (the miner's "request")
REQUEST = "ca" * 32          # its ticket
B9, B10 = "10" * 32, "ff" * 32  # block 9 (drawn before the block) and block 10 (the report's own block)
HEIGHTS = {B9: 9, B10: 10}
D, E07, E01, X = ("0014" + c * 20 for c in ("d0", "e7", "e1", "aa"))  # miner identities


def job(beacon, prior=False):
    report = SimpleNamespace(request=REQUEST, identity=bytes(range(32)))
    draw = SimpleNamespace(universal=False, solo=False, report=report, beacon=beacon, ranked=(D, E07, X),
                           allowed=lambda actor: True)
    return SimpleNamespace(draw=draw, placed=SimpleNamespace(deposit="d", height=10, block=B10), prior=prior)


def wire(beacon, slot, tag):
    return dict(block=B10, beacon=beacon, slot=slot, proofs=tag * 512, signature=tag * 8)


def answer(actor, beacon, slot, tag):
    return ar._answer(job(beacon), actor, wire(beacon, slot, tag))[0]


def door(beacon, answers=None, prior=False):
    """A door holding report 23 on this draw, with these answers."""
    r = ar.AutonomousRounds.__new__(ar.AutonomousRounds)
    r.lock = RLock()
    r.answers, r.offered, r.held, r.touched, r.prior, r.disputes = {}, {}, {}, set(), {}, {}
    r.rivals, r.adopted, r.refused, r.drawn_takes, r.takes, r.searches = {}, set(), set(), {}, {}, {}
    r.grants = {}
    r.given = set()
    r.curve, r.qualified = None, []
    r.service = SimpleNamespace(genesis=GENESIS, stats={"errors": 0, "audit_twice": 0}, receipt_pieces={},
                                settled=set(), qualify_placed=lambda j, curve, pair: r.qualified.append(pair))
    r.jobs, r.anchors = {SUBJECT: (job(beacon, prior), {})}, {SUBJECT: HEIGHTS[beacon]}
    r.answers[SUBJECT] = dict(answers or {})
    # Core's verdicts on the two anchors, and the draw of either block (as _drawn_on gives it)
    r._anchor_verdict = lambda j, beacon: HEIGHTS.get(beacon)
    r._drawn_on = lambda j, draw, beacon, height: (job(beacon, prior=True), draw)
    r._judge = lambda j, actor, item: ar._answer(j, actor, item)
    return r


def hold(r, actor, slot, signature, beacon, since=None):
    """A take (since None, 120 s) or a search (an hour) of this miner, signed on that draw, as _hold keeps it."""
    report = ar._report_key(job(B10))
    end = time.monotonic() + (ar.TAKE_HOLD_SECONDS if since is None else HOUR)
    r.held.setdefault(report, {}).setdefault(slot, {})[signature] = actor, end, since
    r.drawn_takes[(report, slot, signature)] = beacon


def piece(actor, beacon, slot, tag):
    return ar.DepositAnswerKind.encode(GENESIS, SUBJECT, actor, wire(beacon, slot, tag))


class AnAnswerOnAnotherDrawIsNeverLost(unittest.TestCase):
    def test_door_d_keeps_the_answer_of_block_9_and_gives_back_the_audit_it_set_aside(self):
        d = door(B10, {0: answer(D, B10, 0, "a")})
        hold(d, D, 0, "search-d", B10, since=int(time.time()))
        kind = ar.DepositAnswerKind(d)
        e07 = piece(E07, B9, 1, "b")
        self.assertIs(kind.verify(e07), True, "an answer on the draw before the block is no longer 'not yet'")
        kind.deliver(e07)
        chosen, _ = d.jobs[SUBJECT]
        self.assertEqual(chosen.draw.beacon, B9, "one answer on each draw: the older draw, alike on every door")
        self.assertEqual({s: a.actor for s, a in d.answers[SUBJECT].items()}, {1: E07}, "E07's answer kept")
        aside = d.rivals[(REQUEST, bytes(range(32))[::-1].hex())][B10][1]
        self.assertEqual(aside[0].actor, D, "D's answer set aside, never dropped")
        self.assertTrue(d._free(SUBJECT, chosen, 0, X), "audit 0 of the chosen draw goes to another miner at once")
        self.assertFalse(d._free(SUBJECT, chosen, 1, X))
        self.assertEqual(d.service.stats["given_back"], 1)

    def test_door_b_keeps_d_answer_and_gives_back_d_search(self):
        b = door(B9, {1: answer(E07, B9, 1, "b")}, prior=True)
        hold(b, D, 0, "search-d", B10, since=int(time.time()))
        kind = ar.DepositAnswerKind(b)
        d = piece(D, B10, 0, "a")
        self.assertIs(kind.verify(d), True)
        kind.deliver(d)
        chosen, _ = b.jobs[SUBJECT]
        self.assertEqual(chosen.draw.beacon, B9)
        self.assertEqual(b.rivals[(REQUEST, bytes(range(32))[::-1].hex())][B10][1][0].actor, D)
        self.assertTrue(b._free(SUBJECT, chosen, 0, X), "D's search no longer holds audit 0 for an hour")
        self.assertFalse(b._free(SUBJECT, chosen, 1, X))

    def test_a_door_with_no_answer_takes_the_draw_that_has_one(self):
        b = door(B9, prior=True)
        ar.DepositAnswerKind(b).deliver(piece(D, B10, 0, "a"))
        self.assertEqual(b.jobs[SUBJECT][0].draw.beacon, B10)
        self.assertEqual({s: a.actor for s, a in b.answers[SUBJECT].items()}, {0: D})

    def test_a_take_signed_since_on_the_chosen_draw_stays(self):
        b = door(B9, {1: answer(E07, B9, 1, "b")}, prior=True)
        hold(b, D, 0, "search-old", B10, since=int(time.time()) - 60)
        hold(b, D, 0, "take-new", B9)
        ar.DepositAnswerKind(b).deliver(piece(D, B10, 0, "a"))
        takes = b.held[ar._report_key(job(B9))][0]
        self.assertEqual(takes["search-old"][1], 0)
        self.assertGreater(takes["take-new"][1], time.monotonic(), "D took audit 0 again on block 9: it stays")

    def test_the_answers_set_aside_travel_to_the_neighbours(self):
        d = door(B9, {1: answer(E07, B9, 1, "b")})
        d.rivals[(REQUEST, bytes(range(32))[::-1].hex())] = {B10: (10, {0: answer(D, B10, 0, "a")})}
        sent = [decode_piece(p, GENESIS, frozenset({"genesis", "request", "actor", "answer"}))
                for p in ar.DepositAnswerKind(d).pieces()]
        self.assertIn((SUBJECT, D, B10, 0), [(p["request"], p["actor"], p["answer"]["beacon"], p["answer"]["slot"])
                                               for p in sent])

    def test_an_answer_left_on_the_prior_key_of_another_draw_gives_its_take_back(self):
        r = door(B10)
        r.answers[ar.prior_key(REQUEST)] = {0: answer(E01, B9, 0, "c")}
        hold(r, E01, 0, "take-e01", B9)
        r._carry_prior(REQUEST, job(B9, prior=True))
        self.assertNotIn(0, r.answers[SUBJECT])
        self.assertTrue(r._free(SUBJECT, r.jobs[SUBJECT][0], 0, X), "the slot goes to another miner")


    def test_a_take_that_arrives_after_its_answer_was_set_aside_holds_nothing(self):
        """Astra NON-GO 13:50, point 1: the relay keeps no order between kinds."""
        b = door(B9, {1: answer(E07, B9, 1, "b")}, prior=True)
        ar.DepositAnswerKind(b).deliver(piece(D, B10, 0, "a"))
        b._hold(ar._report_key(job(B9)), 0, D, "search-d-late", int(time.time()) - 30, B10)
        self.assertTrue(b._free(SUBJECT, b.jobs[SUBJECT][0], 0, X), "the late search holds audit 0 for nobody")
        b._hold(ar._report_key(job(B9)), 0, D, "take-d-b9", None, B9)
        self.assertFalse(b._free(SUBJECT, b.jobs[SUBJECT][0], 0, X), "D's take on the chosen draw holds as usual")

    def test_a_take_whose_draw_is_unknown_is_never_given_back(self):
        """Astra NON-GO 13:50, point 2: after a restart, D's new search on block 9 must stay."""
        b = door(B9, {1: answer(E07, B9, 1, "b")}, prior=True)
        report = ar._report_key(job(B9))
        b.held = {report: {0: {"search-d-new": (D, time.monotonic() + 600, int(time.time()))}}}
        ar.DepositAnswerKind(b).deliver(piece(D, B10, 0, "a"))
        self.assertFalse(b._free(SUBJECT, b.jobs[SUBJECT][0], 0, X))

    def test_the_draws_of_the_takes_are_saved_and_read_back_with_them(self):
        r = door(B9)
        report = ar._report_key(job(B9))
        r.drawn_takes = {(report, 0, "take-d"): B10, (report, 1, "take-e07"): B9, (("other", "x"), 0, "t"): B9}
        rows = r._drawn_rows(report)
        self.assertEqual(rows, [[0, "take-d", B10], [1, "take-e07", B9]])
        self.assertEqual(ar.AutonomousRounds._read_drawn(report, rows + [["bad"]]),
                         {(report, 0, "take-d"): B10, (report, 1, "take-e07"): B9})

    def test_a_door_remembers_the_draw_each_take_was_signed_on(self):
        r = door(B9)
        report = ar._report_key(job(B9))
        r._hold(report, 0, D, "take-d", None, B10)
        self.assertEqual(r.drawn_takes[(report, 0, "take-d")], B10)
        r.jobs = {}
        r._forget()
        self.assertEqual(r.drawn_takes, {}, "forgotten with its report")


class TheRelayNeverWaitsForAReportWrite(unittest.TestCase):
    def test_a_reservation_is_delivered_while_a_report_is_written(self):
        import test_neighbour_relay as tn
        from work_relay import piece_id
        driver = tn.NeighbourRelay(tn.FakeCore(), tn.ReplyRouter(tn.FakeCore()), lambda: None)
        gate, order = threading.Event(), []

        class Kind:
            def __init__(self, name, slow):
                self.name, self.slow = name, slow

            def verify(self, data):
                return True

            def deliver(self, data):
                if self.slow:
                    gate.wait(2)
                order.append(self.name)

            def pieces(self):
                return []
        driver.add_kind(Kind("report", True))
        driver.add_kind(Kind("reservation", False))
        driver.start()
        driver.stop()
        report, reservation = b"report-23" + b"r" * 80, b"reservation-64" + b"s" * 80
        driver.relay._deliver([(piece_id("report", report), "report", report),
                               (piece_id("reservation", reservation), "reservation", reservation)])
        self.assertEqual(order, ["reservation"], "the reservation never waits behind a report's write")
        gate.set()
        driver.relay._writes.join()
        self.assertEqual(order, ["reservation", "report"])


if __name__ == "__main__":
    unittest.main()
