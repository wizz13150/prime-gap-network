"""A card that holds its three audits only follows its own reports: its node sorts nothing for it (Astra, report 7).

The card says so with the second number it already has (its number and AHEAD_WORKERS): a node of Beta 146 reads that number
as another card's and answers as before."""
from pathlib import Path
from unittest.mock import patch
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_audit_jamais_double as once
import compact_audit_worker
import relay_open_audits

m, ar = once.m, once.ar


class AFullCard(once.OneSearchPerAudit):
    def setUp(self):
        super().setUp()
        for module in (compact_audit_worker, relay_open_audits):
            self.enterContext(patch.object(module, "workers_active", lambda *args: True))
        self.sorted, rounds = [], self.left.service.autonomous
        real = ar.select_slots
        self.enterContext(patch.object(ar, "select_slots", lambda *args: self.sorted.append(1) or real(*args)))
        self.enterContext(patch.object(ar.AutonomousWorker, "_keep_ahead", lambda *args: None))
        self.rounds = rounds

    def looks(self, number, held):
        """What this card of A asks its node during a ticket, and what it is told."""
        card, asked = self.left.miner(m.A), []
        card.client.worker = number
        tasks = card.taken_ahead(self.takes(card, self.left))
        self.assertEqual(len(tasks), 3)
        self.addCleanup(ar._drop_ahead, card, -1)
        exchange = card.client.exchange_open_audit

        def watched(head, action, body):
            reply = exchange(head, action, body)
            asked.append((action, body, reply))
            return reply
        card.client.exchange_open_audit = watched
        card.card_searching, card._take_audits = True, 3 - held
        card.request_lookup()
        del self.sorted[:]
        card.open_audit_round(self.left.head()["head_hash"])
        return asked[0]

    def test_a_full_card_costs_its_node_no_sort(self):
        for number in (0, 2):
            with self.subTest(card=number):
                action, body, reply = self.looks(number, 3)
                self.assertEqual((action, body["worker"]), ("work", number + 32))
                self.assertNotIn("autonomous", reply)
                self.assertEqual(self.sorted, [])
                self.assertIn("audited", reply, "its own reports are followed")

    def test_a_card_with_a_place_left_is_served_as_before(self):
        action, body, reply = self.looks(0, 2)
        self.assertEqual((action, body.get("worker")), ("work", None))
        self.assertTrue(reply["autonomous"])

    def test_a_node_of_beta_146_reads_the_same_request(self):
        """Its checks: the exact fields, and a number from 1 to 63. It sorts, and the full card leaves its offers."""
        _, body, _ = self.looks(0, 3)
        self.assertEqual(body.keys() - {"worker"} | {"head_hash"}, relay_open_audits.ROUTE_FIELDS["work"])
        self.assertTrue(type(body["worker"]) is int and 0 < body["worker"] < 64)
        before = dict(self.rounds.held)
        offers = self.rounds.offers(m.A, self.left.head()["head_hash"], card=body["worker"])
        self.assertTrue(offers)
        self.assertEqual(self.rounds.held, before)


def load_tests(loader, tests, pattern):
    return loader.loadTestsFromNames([f"AFullCard.{name}" for name in vars(AFullCard) if name.startswith("test_")],
                                     sys.modules[__name__])


if __name__ == "__main__":
    unittest.main()
