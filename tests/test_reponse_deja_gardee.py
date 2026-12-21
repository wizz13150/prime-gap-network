"""An answer sent again after its block placed it is told "accepted" again (idempotent submission).

Bench 52 (21 Dec 2026, ticket 97, report request 06576f82): E05's answer on slot 0 reached node A, which kept it; it
was placed in block 10 with E22's answer on slot 1. A replied too late (25 miners on a saturated machine), so E05 sent
it again; after block 10 the report had left A's audits, and A answered "Unknown autonomous report at this head". E05
counted it refused and lost, and the bench stopped. Nothing was lost: the node now tells the very same answer
"accepted", as it did the first time. Any other answer to a report it no longer knows is still refused.
"""

from pathlib import Path
from types import SimpleNamespace
import sys
import threading
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_audit_jamais_double  # noqa: F401  (the engine path, as the other audit tests)
import autonomous_rounds as ar
from autonomous_witness_proto import Answer
from light_gateway import InvalidScope

REQUEST, TIP, SUBJECT = "06" * 32, "aa" * 32, "block-10:0"
E05, E22 = "0014" + "05" * 20, "0014" + "22" * 20
PROOFS = "ab" * 256


def rounds():
    r = ar.AutonomousRounds.__new__(ar.AutonomousRounds)
    r.lock, r.head, r.jobs, r.prior, r.answers = threading.RLock(), TIP, {}, {}, {}
    r.service = SimpleNamespace(stats={"audit_twice": 0})
    job = SimpleNamespace(draw=SimpleNamespace(report=SimpleNamespace(request=REQUEST)))
    r.jobs[SUBJECT] = (job, None)
    return r


def item(slot=0, proofs=PROOFS):
    return {"slot": slot, "proofs": proofs, "block": "bb" * 32, "beacon": "cc" * 32, "signature": "dd" * 64}


class AnswerKeptBefore(unittest.TestCase):

    def setUp(self):
        self.rounds = rounds()
        self.rounds._keep(SUBJECT, E05, Answer(E05, 0, bytes.fromhex(PROOFS), b"\xdd" * 64), None, item())
        del self.rounds.jobs[SUBJECT]  # block 10 placed the report and both its audits

    def test_the_same_answer_sent_again_is_accepted(self):
        reply = self.rounds.receive(E05, TIP, REQUEST, item())
        self.assertEqual(reply, dict(request=REQUEST, slot=0, accepted=True))

    def test_another_answer_is_still_refused(self):
        for actor, answer in ((E22, item()), (E05, item(slot=1)), (E05, item(proofs="ef" * 256))):
            with self.assertRaises(InvalidScope):
                self.rounds.receive(actor, TIP, REQUEST, answer)

    def test_a_malformed_answer_is_refused(self):
        with self.assertRaises(InvalidScope):
            self.rounds.receive(E05, TIP, REQUEST, {"slot": 0})

    def test_an_answer_another_miner_holds_is_not_remembered_for_this_one(self):
        r = rounds()
        r._keep(SUBJECT, E22, Answer(E22, 0, bytes.fromhex(PROOFS), b""), None, item())
        r._keep(SUBJECT, E05, Answer(E05, 0, bytes.fromhex(PROOFS), b""), None, item())
        del r.jobs[SUBJECT]
        with self.assertRaises(InvalidScope):
            r.receive(E05, TIP, REQUEST, item())
        self.assertEqual(r.receive(E22, TIP, REQUEST, item())["accepted"], True)

    def test_the_memory_is_bounded(self):
        r = rounds()
        for n in range(ar.MAX_KEPT_ANSWERS + 10):
            r._remember_kept(SUBJECT, E05, Answer(E05, 0, n.to_bytes(4, "big"), b""))
        self.assertEqual(len(r.kept_answers), ar.MAX_KEPT_ANSWERS)


if __name__ == "__main__":
    unittest.main()
