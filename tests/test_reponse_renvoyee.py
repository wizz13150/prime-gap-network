"""17 Dec 2026, ticket 2 on chain 551f12d3: WIZZ computed its two audits at the end of its own search, eleven
seconds after it found block 3. Its node had not read that block yet and refused both answers; the miner never
sent them again and the report stayed unaudited. An answer refused this way is sent again until accepted."""
from pathlib import Path
from types import SimpleNamespace
import sys
import unittest
from unittest import mock

SOURCE = Path(__file__).resolve().parent.parent
sys.path[:0] = [str(SOURCE / "src/engine/gold"), str(SOURCE / "src/engine/runtime_host"), str(SOURCE / "src/protocol"),
                str(SOURCE / "src/engine/cpu_auditor/shared_service")]
import autonomous_rounds  # noqa: E402
from autonomous_rounds import AutonomousWorker  # noqa: E402


class Node:
    """Refuses the first answers (the block it has not read yet), then accepts."""
    def __init__(self, refusals):
        self.refusals, self.sent = refusals, 0

    def __call__(self, head, action, body):
        if "taken" in body["answers"]:
            return dict(request=body["request"], accepted=True)
        self.sent += 1
        if self.sent <= self.refusals:
            raise ValueError("Unknown autonomous report at this head")
        return dict(request=body["request"], slot=body["answers"]["autonomous"]["slot"], accepted=True)


def answer_once(node):
    report = SimpleNamespace(request="aa" * 32, identity=bytes(32))
    job = SimpleNamespace(placed=SimpleNamespace(subject="aa" * 32, block="bb" * 32),
                          draw=SimpleNamespace(beacon="cc" * 32, report=report),
                          answer=lambda *a, **k: SimpleNamespace(slot=1, proofs=b"\1", signature=b"\2"),
                          committed=lambda slot: b"")
    statuses = []
    worker = SimpleNamespace(cycle=SimpleNamespace(script="0014" + "ee" * 20, sign=lambda m: b"", _ready_head=lambda: "dd" * 32,
                                                   note_completed_computation=lambda: None),
                             status=statuses.append, _open_audit_exchange=node)
    work = AutonomousWorker.__new__(AutonomousWorker)
    work.compute, work.curve = (lambda *a: None), None
    with mock.patch.object(autonomous_rounds.time, "sleep") as sleep:
        sent = work.perform(worker, SimpleNamespace(job=job, slot=1), None)
    answer_once.slept = sum(call.args[0] for call in sleep.call_args_list)
    return sent, statuses, sleep.call_count


class RefusedAnswerIsSentAgain(unittest.TestCase):
    def test_an_answer_refused_while_the_node_reads_the_block_is_accepted_next_time(self):
        node = Node(refusals=2)
        sent, statuses, waits = answer_once(node)
        self.assertTrue(sent)
        self.assertEqual((node.sent, waits, statuses), (3, 2, []))

    def test_it_stops_after_a_minute_and_says_so(self):
        node = Node(refusals=100)
        sent, statuses, waits = answer_once(node)
        self.assertFalse(sent)
        self.assertEqual(node.sent, autonomous_rounds.ANSWER_ATTEMPTS)
        self.assertEqual(waits, autonomous_rounds.ANSWER_ATTEMPTS - 1)
        self.assertGreaterEqual(answer_once.slept, 50, "sent again for about a minute")
        self.assertEqual(statuses, ["Autonomous audit answer not confirmed"])

    def test_the_first_sending_again_comes_within_a_second(self):
        node = Node(refusals=1)
        sent, _, waits = answer_once(node)
        self.assertTrue(sent)
        self.assertEqual(waits, 1)
        self.assertLessEqual(answer_once.slept, 1, "the node reads a block within a second: no blind 10 s")


if __name__ == "__main__":
    unittest.main()
