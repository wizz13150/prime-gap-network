"""A Gold target that fell while a ticket ran: its gap just under the older target is a Gold (bench zero-doublon78).

23 Dec 2026, ticket 906: 29.618 found by a ticket that began at 29.7, its report taken by a block at 29.5. The miner
judged it with 29.7: paid neither as a Gold nor as a rosette. The node now tells its miners the next block's target.
"""
from pathlib import Path
from tempfile import TemporaryDirectory
from types import SimpleNamespace
import unittest

from incident_gold_refus import assignment, engine
from light_ticket_cycle import LightTicketCycle
import test_noeud_millisecondes as node
from light_work_client import LightWorkClient

CHAIN = "ab" * 32


def terms(work):
    return work["target_numerator"], work["target_denominator"]


class Sealing(unittest.TestCase):
    def setUp(self):
        self.root = Path(self.enterContext(TemporaryDirectory()))
        self.client = SimpleNamespace(genesis=CHAIN)
        self.job = dict(assignment(CHAIN, 7), target_numerator="297", target_denominator="10")

    def compute(self, during=None):
        cycle = LightTicketCycle(self.client, actor="owner", actor_script="owner", sign=None, state=self.root)

        def run(job):
            if during is not None:
                self.client.gold_target_q16 = during
            return engine(job)
        work, root = cycle.compute_planned(self.job, run)
        return terms(work), terms(cycle._retained_report(work["ticket"], root)[1])

    def test_the_target_that_fell_meanwhile_is_sealed_and_survives_a_restart(self):
        self.client.gold_target_q16 = 297 * 65536 // 10 + 1
        fallen = 295 * 65536 // 10  # 29.5
        first = self.compute(during=fallen)
        self.client.gold_target_q16 = None
        self.assertEqual(first, self.compute(), "the sealed report is read again")
        for numerator, denominator in first:
            self.assertEqual(int(numerator) * 65536, fallen * int(denominator))

    def test_a_target_that_rose_or_an_older_node_changes_nothing(self):
        self.client.gold_target_q16 = 31 * 65536
        self.assertEqual(self.compute(), (("297", "10"),) * 2)

    def test_an_older_node_tells_nothing(self):
        self.assertEqual(self.compute(), (("297", "10"),) * 2)

    def test_the_engine_is_given_the_target_of_the_start(self):
        for start in (3029 * 65536 // 100, 2950 * 65536 // 100):  # above and below the target of the present block
            with self.subTest(start=start):
                self.root = Path(self.enterContext(TemporaryDirectory()))
                cycle = LightTicketCycle(self.client, actor="owner", actor_script="owner", sign=None, state=self.root)
                cycle._start_target = lambda assignment: start
                jobs, said = [], []
                cycle._announce = lambda phase, work, root=None: said.append((phase, terms(work)))
                work, root = cycle.compute_planned(self.job, lambda job: jobs.append(job) or engine(job))
                self.assertEqual(jobs[0]["target_merit_q16"], start)
                counted = jobs[0]["gold_target"]
                self.assertEqual((counted["numerator"], counted["denominator"]), terms(work))
                self.assertEqual(said, [("computing", terms(work)), ("computed", terms(work))])
                self.assertEqual(terms(cycle._retained_report(work["ticket"], root)[1]), terms(work))


class Told(node.WatchedHead):
    def setUp(self):
        self.target = 29 * 65536
        call = node.Core.call

        def answering(core, method, args):
            if method == "getpgnstate":
                return dict(bestblockhash=node.tip(core.height), merit_target_q16=self.target)
            return call(core, method, args)
        node.Core.call = answering
        self.addCleanup(setattr, node.Core, "call", call)
        super().setUp()

    def told(self):
        for _ in range(200):
            status = self.gateway.status()
            if status.get("gold_target_q16") == self.target:
                return True
            node.time.sleep(0.005)
        return False

    def test_the_node_tells_the_target_of_the_next_block(self):
        self.assertTrue(self.told())
        self.target = 28 * 65536
        self.core.mine()
        self.assertTrue(self.told())

    def test_the_miner_keeps_the_last_one(self):
        client = LightWorkClient("https://offline.invalid", CHAIN, "1" * 64)
        client._head_seen(dict(ready=True, head_hash="cd" * 32, gold_target_q16=5))
        client._head_seen(dict(ready=True, head_hash="ce" * 32))
        self.assertEqual(client.gold_target_q16, 5)


for _name in [name for name in dir(node.WatchedHead) if name.startswith("test")]:
    setattr(Told, _name, None)  # those run in test_noeud_millisecondes


if __name__ == "__main__":
    unittest.main()
