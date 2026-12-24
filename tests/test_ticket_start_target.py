"""One target for all the gaps of a ticket: the one of the moment its card started (Alex, 24 Dec 2026).

In the bench of 24 Dec 2026 the target rose from 27.5 to 29.7 while tickets were under way: 13 of their gaps were paid
neither as a Gold (below the target of the block) nor as a rosette (above the one of their ticket).
"""
from pathlib import Path
from tempfile import TemporaryDirectory
from types import SimpleNamespace
from unittest import mock
import unittest

from gold_chain_rules import ONE_HOUR, reserved_seconds_until
from incident_gold_refus import assignment, engine
import light_ticket_cycle
from light_ticket_cycle import LightTicketCycle
from light_work_client import LightWorkClient
from ticket_start_target import read_ticket_targets, ticket_target

CHAIN = "ab" * 32
Q = 65536
START = 1_800_000_000


def told(*rows):
    return [dict(time=time, merit_target_q16=int(target * Q)) for time, target in rows]


class Reading(unittest.TestCase):
    def test_the_target_after_the_last_block_not_later_than_the_start(self):
        targets = read_ticket_targets(told((900, 29.5), (600, 29.5), (300, 27.5), (100, 28)))
        self.assertEqual(targets, ((600, 1933312), (300, 1802240), (100, 1835008)))
        for start, target in ((1000, 29.5), (600, 29.5), (599, 27.5), (300, 27.5), (299, 28), (5, 28)):
            self.assertEqual(ticket_target(targets, start), target * Q, start)

    def test_a_block_dated_ahead_is_passed_over(self):
        targets = read_ticket_targets(told((700, 30), (900, 29), (500, 28)))
        self.assertEqual([ticket_target(targets, start) / Q for start in (950, 800, 700, 699, 500)], [30, 30, 30, 28, 28])

    def test_nothing_told_or_not_a_list_of_targets(self):
        for rows in (None, [], {}, told((0, 29)), told((5, 3)), told((5, 65)), [dict(time=5)], [5], [[1, 2, 3]],
                     [["5", 29 * Q]], told((5, 29)) * 1001):
            self.assertIsNone(read_ticket_targets(rows))
        self.assertIsNone(ticket_target(None, 5))

    def test_the_miner_keeps_what_the_ready_node_tells_now(self):
        client = LightWorkClient("https://offline.invalid", CHAIN, "1" * 64)
        client._head_seen(dict(ready=True, head_hash="cd" * 32, ticket_targets=[[5, 29 * Q]]))
        self.assertEqual(client.ticket_targets, ((5, 29 * Q),))
        client._head_seen(dict(ready=False))
        self.assertEqual(client.ticket_targets, ((5, 29 * Q),))
        client._head_seen(dict(ready=True, head_hash="ce" * 32))
        self.assertIsNone(client.ticket_targets, "a node that does not hold the rule")


class Sealing(unittest.TestCase):
    def sealed(self, targets, gold=None, work=("297", "10")):
        client = SimpleNamespace(genesis=CHAIN, ticket_targets=read_ticket_targets(targets), gold_target_q16=gold)
        end = START + reserved_seconds_until(CHAIN, START + ONE_HOUR)
        job = dict(assignment(CHAIN, 7), assigned_ticket="signed", issued_round=0, target_numerator=work[0], target_denominator=work[1])
        with TemporaryDirectory() as root, mock.patch.object(light_ticket_cycle, "signed_ticket_hour", return_value=end):
            cycle = LightTicketCycle(client, actor="owner", actor_script="owner", sign=None, state=Path(root))
            planned, report = cycle.compute_planned(job, engine)
            body = cycle._retained_report(planned["ticket"], report)[1]
            self.assertEqual([body[key] for key in ("target_numerator", "target_denominator")],
                             [planned[key] for key in ("target_numerator", "target_denominator")])
            return int(body["target_numerator"]) / int(body["target_denominator"])

    def test_a_rise_or_a_fall_during_the_ticket_changes_nothing(self):
        for now in (31, 27.5):
            targets = told((START + 900, now), (START - 60, 29.5), (START - 700, 28))
            self.assertEqual(self.sealed(targets, gold=int(now * Q), work=("59", "2")), 29.5)

    def test_a_block_that_came_while_the_reservation_was_signed_counts_for_core_and_for_the_miner(self):
        targets = told((START - 1, 28), (START - 600, 29.5))
        self.assertEqual(self.sealed(targets, work=("59", "2")), 28)

    def test_before_the_rule_the_older_one_holds(self):
        self.assertEqual(self.sealed(None, gold=28 * Q), 28)
        self.assertEqual(self.sealed(None, gold=31 * Q), 29.7)


if __name__ == "__main__":
    unittest.main()
