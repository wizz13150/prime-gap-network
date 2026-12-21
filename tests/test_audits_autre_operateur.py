"""17 Dec 2026, chain 551f12d3, Beta 130: the audits of a second operator were refused and never credited.

Its miner took three audits at the start of its ticket, computed them in seconds, then kept the signed answers
until the end of that ticket, 7 min 40 later. Meanwhile WIZZ took the same audits, answered first, and block 60
settled the three reports 33 seconds before the held answers left: "Unknown autonomous report at this head".
An answer now leaves as soon as it is computed, as before Beta 128 (ae023531).

A miner takes an audit only when its calculation is next: it used to take three at the start of each search and
compute them a whole ticket later. A taken audit is not handed to another miner for two minutes. And a draw
the node cannot read at a new block no longer makes it forget the answers it holds.
"""
from dataclasses import replace
from pathlib import Path
import sys
import tempfile
import threading
import time
from types import SimpleNamespace
import unittest
from unittest.mock import patch

SOURCE = Path(__file__).resolve().parent.parent
sys.path[:0] = [str(SOURCE / "src/engine/gold"), str(SOURCE / "src/engine/runtime_host"), str(SOURCE / "src/protocol"),
                str(SOURCE / "src/engine/cpu_auditor/shared_service")]
import autonomous_rounds  # noqa: E402
import test_expired_self_reports as exp  # noqa: E402
import test_opening_place as public  # noqa: E402
import test_prior_audits_shown as shown  # noqa: E402
from autonomous_deposit import Deposit  # noqa: E402
from compact_audit_worker import CompactAuditHandoff  # noqa: E402
from horizon_core_rpc import CoreRpcUnavailable  # noqa: E402
from light_ticket_cycle import LightTicketCycle  # noqa: E402
from test_d40_reprise import report  # noqa: E402

m = shown.m
RULES = replace(shown.RULES, universal_auditors_from=1)


class Node(shown.Node):
    unreadable = False

    def claim_draw(self, placed):
        return dict(super().claim_draw(placed), universal=True, audited=self.height > m.HEIGHT)

    def rpc(self, method, args):
        if self.unreadable and method == "getpgngoldauditdraw":
            raise CoreRpcUnavailable("Core read getpgngoldauditdraw failed")
        return super().rpc(method, args)


class OtherOperator(shown.Bench):
    def setUp(self):
        super().setUp()
        self.enterContext(patch("gold_chain_rules.RULE_TABLE", ((m.CHAIN, RULES),)))
        self.enterContext(patch.object(shown, "RULES", RULES))
        self.enterContext(patch.object(autonomous_rounds, "ANSWER_RETRY_SECONDS", 0))
        self.enterContext(patch.object(autonomous_rounds, "HEAD_WAIT_SECONDS", 0))

    def node(self, name, finished=True):
        node = Node().open(self, name)
        if finished:
            node.finish(*self.placed)
        return node

    def authors(self, node):
        return {(job.draw.report.request, slot): answer.actor
                for subject, (job, _) in node.service.autonomous.jobs.items()
                for slot, answer in node.service.autonomous.answers.get(subject, {}).items()}

    def mine_one_ticket(self, worker, tasks, search):
        """The real loop of a miner: its audits, then the search of its own ticket."""
        home = Path(self.enterContext(tempfile.TemporaryDirectory(ignore_cleanup_errors=True)))
        width = 250_000_000_000_000
        start = 150_000_000_000_000_000_000 + 20 * width
        piece = exp.reservation(20, public.OTHER, issued=int(time.time()))
        assignment = dict(start=str(start), end=str(start + width), target_numerator="29", target_denominator="1",
                          ticket=piece.ticket_hex(), request_id=piece.request, assigned_ticket=piece.lease_wire(),
                          range=20, issued_round=0)
        status = dict(ready=True, head_hash=public.TIP, head_height=18, ticket_plan={"anchor": exp.ANCHOR})

        def observe(*args, check_head, **kwargs):
            check_head(status)
            return public.TIP, assignment

        client = SimpleNamespace(door_dialogue=True, genesis=public.CHAIN, status=lambda: status,
                                 observe_planned_work=observe)
        cycle = LightTicketCycle(client, actor="offline", actor_script=public.OTHER,
                                 sign=lambda msg: public.stand_in(public.OTHER, msg), state=home,
                                 verify=lambda actor, msg, sig: public.stand_in(actor, msg) == sig)
        audit = CompactAuditHandoff(cycle, lambda partitions: [], cycle.verify, lambda note: None)
        audit.request_lookup = lambda **k: SimpleNamespace(asked_at=time.monotonic(), finished=threading.Event())
        prepared = iter([tasks])
        audit.prepare_audits = lambda *args: next(prepared, [])
        audit.replay_pending_replies = lambda stopping: None
        audit.compute = lambda task, submit=None, following=None: worker.compute(task, submit=submit)

        def searched(ticket):
            search()
            return report(ticket)

        cycle.stream_planned(exp.ANCHOR, 0, searched, lambda: False, audit_handoff=audit,
                             publish_report=lambda *a, **k: None, follow_gold_plan=True, round_limit=1)

    def test_an_audit_is_credited_to_the_miner_that_took_it_first(self):
        self.net.link(1, 2)
        second, wizz = self.node(1), self.node(2)
        second.service.step(), wizz.service.step()
        worker = second.miner(m.A)
        tasks = worker.open_audit_round(second.head()["head_hash"])
        self.assertEqual(len(tasks), 3)
        taken = {(task.job.draw.report.request, task.slot) for task in tasks}
        credited = {}

        def during_the_search():
            limit = time.monotonic() + 3
            while time.monotonic() < limit and sum(map(len, second.service.autonomous.answers.values())) < 3:
                time.sleep(.01)
            self.talk(second, wizz)
            self.work(wizz)  # the faster miner, on its own node
            self.talk(second, wizz)
            self.blocks[m.HEIGHT] = m.BLOCK  # the reports are placed
            second.height = wizz.height = m.HEIGHT
            second.service.step(), wizz.service.step()
            credited.update(self.authors(wizz))
            self.blocks[m.HEIGHT + 1] = m.vectors.beacon(70)  # their receipts are in a block
            second.height = wizz.height = m.HEIGHT + 1
            second.service.step(), wizz.service.step()

        self.mine_one_ticket(worker, tasks, during_the_search)
        self.assertNotIn("Autonomous audit answer not confirmed", self.events)
        self.assertEqual(len(credited), 2 * shown.TICKETS)
        self.assertEqual({key for key, actor in credited.items() if actor == m.A}, taken)
        self.assertEqual(len(self.calls), 8 * shown.TICKETS, "no audit is computed twice")

    def test_an_answer_computed_before_the_block_survives_an_unreadable_draw(self):
        node = self.node(1)
        worker, held = node.miner(m.A), []
        node.service.step()
        tasks = worker.open_audit_round(node.head()["head_hash"])
        for task in tasks:
            self.assertTrue(worker.compute(task, submit=held.append), self.events)
        self.blocks[m.HEIGHT] = m.BLOCK
        node.height, node.unreadable = m.HEIGHT, True
        node.service.step()
        node.unreadable = False
        node.service.step()
        self.assertEqual([send() for send in held], [True] * 3, self.events)
        self.assertEqual(self.authors(node), {(t.job.draw.report.request, t.slot): m.A for t in tasks})

    def test_two_miners_at_once_take_different_audits(self):
        self.net.link(1, 2)
        second, wizz = self.node(1), self.node(2)
        second.service.step(), wizz.service.step()
        mine, theirs = second.miner(m.A), wizz.miner(m.OWNER)
        tasks = mine.open_audit_round(second.head()["head_hash"])
        self.talk(second, wizz)  # taken, and not answered yet
        others = theirs.open_audit_round(wizz.head()["head_hash"])
        self.assertEqual((len(tasks), len(others)), (3, 3))
        for worker, jobs in ((theirs, others), (mine, tasks)):
            for task in jobs:
                self.assertTrue(worker.compute(task), self.events)
        self.talk(second, wizz)
        self.assertEqual(shown.states(wizz.page()), shown.BLUE)
        self.assertEqual(len(self.calls), 8 * shown.TICKETS, "no audit is computed twice")

    def test_audits_are_taken_when_their_calculation_is_next(self):
        node = self.node(1)
        node.service.step()
        worker, stop = node.miner(m.A), threading.Event()
        worker.prepare_gold_candidates = lambda *a, **k: None
        worker.take_gold_batch = lambda *a, **k: ()
        self.addCleanup(stop.set)

        def taken():
            return len(autonomous_rounds.TakenKind(node.service.autonomous).pieces())

        worker.request_lookup()  # the ticket loop, when a ticket is about to start
        self.assertEqual((len(worker.prepare_audits(stop.is_set, 3)), taken()), (3, 3))
        found = []
        looking = threading.Thread(target=lambda: found.extend(worker.prepare_audits(stop.is_set, 3)))
        looking.start()  # the same loop, as soon as these three are computed: its search begins
        time.sleep(1.5)
        self.assertEqual((found, taken()), ([], 3), "nothing is taken during the search")
        worker.request_lookup()  # twelve seconds before the search ends
        looking.join(10)
        self.assertEqual(len(found), 3)
        self.assertIsNotNone(worker.try_one(stop.is_set, node.head()["head_hash"]), "a miner without a ticket")

    def test_a_miner_that_stops_delays_an_audit_once(self):
        self.net.link(1, 2)
        second, wizz = self.node(1), self.node(2)
        second.service.step(), wizz.service.step()
        worker, now = second.miner(m.A), time.monotonic()
        tasks = worker.open_audit_round(second.head()["head_hash"])
        self.talk(second, wizz)
        rounds, tip = wizz.service.autonomous, wizz.head()["head_hash"]

        def free():
            return {(Deposit.read(m.CHAIN, bytes.fromhex(offer["deposit"]), m.key, lambda *_: True).report.request, i)
                    for limit in (1, 2, 3) for offer in rounds.offers(m.OWNER, tip, limit) for i in offer["slots"]}

        taken = {(task.job.draw.report.request, task.slot) for task in tasks}
        self.assertFalse(free() & taken)
        with patch.object(autonomous_rounds.time, "monotonic", lambda: now + autonomous_rounds.TAKE_HOLD_SECONDS + 5):
            for piece in autonomous_rounds.TakenKind(second.service.autonomous).pieces():  # announced again
                autonomous_rounds.TakenKind(rounds).deliver(piece)
            self.assertTrue(free() & taken, "open to every miner again")

    def test_answers_given_after_the_block_survive_an_unreadable_draw(self):
        node = self.node(1)
        self.blocks[m.HEIGHT] = m.BLOCK
        node.height = m.HEIGHT
        self.work(node, node.miner(m.A), rounds=1)
        node.service.autonomous.incomplete, node.unreadable = True, True  # the node reads this head again
        node.service._draws = (None, {})
        node.service.step()
        self.assertEqual(node.service.autonomous.offers(m.A, m.BLOCK), [], "nothing is handed on an unread draw")
        node.unreadable = False
        node.service.step()
        self.assertEqual(list(self.authors(node).values()), [m.A] * 3)
        self.work(node, node.miner(m.A))
        self.assertEqual(len(self.calls), 8 * shown.TICKETS, "no audit is computed twice")


if __name__ == "__main__":
    unittest.main()
