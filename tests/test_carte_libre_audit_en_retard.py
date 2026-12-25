"""An audit reserved by a card in the middle of a long ticket goes to a card that comes free (bench of Beta 144, 24 Dec
2026: up to 33 minutes reserved, free cards passing). The card gives it back itself, before it began it, so it is never
computed twice; it reserves others as before, and an audit is called late only when next to nothing else is left."""
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_audit_jamais_double as once
import test_tirage_au_bloc as doors

m, ar = once.m, once.ar
KEEP_AHEAD = ar.AutonomousWorker._keep_ahead


class Over(Exception):
    pass


class ALateAudit(doors.ADrawAtTheBlock):
    def setUp(self):
        super().setUp()
        self.talk(self.left, self.right)

    def card(self, node, actor, searching=True):
        card = self.auditor(node, actor, 20)
        card.card_searching = searching
        self.addCleanup(ar._drop_ahead, card, -1)
        return card

    def reserve(self, card, node):
        """What this card holds as its ticket starts, everything its node has."""
        self.waited = lambda: self.talk(self.left, self.right)
        found = card.taken_ahead(card._for_now(self.takes(card, node)))
        self.assertTrue(all(card.autonomous.holds(card, task) for task in found))
        return found

    def keep(self, card, task, turns=1):
        """That many turns of its keeper."""
        with ar._ahead_lock:
            claim, decision, _ = ar._ahead[ar._ahead_key(card, task)]
        left = [turns]

        def sleep(seconds):
            if seconds == ar.COMPUTING_SECONDS:
                if not left[0]:
                    raise Over()
                left[0] -= 1
        with patch.object(ar.time, "sleep", sleep):
            try:
                KEEP_AHEAD(card.autonomous, card, task, claim, decision)
            except Over:
                pass
        return card.autonomous.holds(card, task)

    def wait_late(self, held):
        for _ in range(ar.LATE_SECONDS // 30 + 1):
            self.now += 30
            for card, task in held:
                if card.autonomous.holds(card, task):
                    self.keep(card, task)
            self.talk(self.left, self.right)

    def test_a_free_card_takes_it_and_it_is_computed_once(self):
        a, b = self.card(self.left, m.A), self.card(self.right, m.B)
        held = [(card, task) for card, node in ((a, self.left), (b, self.right)) for task in self.reserve(card, node)]
        self.assertEqual(len(held), 6)
        free = self.card(self.right, m.OWNER, searching=False)
        self.assertEqual(self.takes(free, self.right), (), "all reserved")
        self.wait_late(held)
        self.assertEqual([card.autonomous.holds(card, task) for card, task in held], [False] * 6)
        self.now += ar.TAKE_HOLD_SECONDS
        self.talk(self.left, self.right)
        late = self.takes(free, self.right)
        self.assertTrue(late, "still closed to a free card")
        self.waited = lambda: self.talk(self.left, self.right)
        for task in late:
            self.assertTrue(free.compute(task), self.events)
        self.talk(self.left, self.right)
        for card in (a, b):  # their tickets end: nothing is asked for again, nor computed again
            card.search_over()
            tasks = tuple(task for one, task in held if one is card)
            self.assertEqual(card.still_wanted(tasks, 3), ())
            for task in tasks:
                if once.key(task) in map(once.key, late):
                    self.assertFalse(card.compute(task))
        self.assertEqual(set(self.searched.values()), {1})

    def test_a_reservation_stays_while_free_cards_find_others(self):
        a = self.card(self.left, m.A)
        mine = self.reserve(a, self.left)
        self.assertLess(len(mine), 2 * once.shown.TICKETS)
        with patch.object(ar, "AUDIT_SLOTS_PER_TICKET", 2 * once.shown.TICKETS - len(mine) - 1):
            self.wait_late([(a, task) for task in mine])
            self.assertTrue(all(a.autonomous.holds(a, task) for task in mine))
        self.wait_late([(a, task) for task in mine])
        self.assertFalse(any(a.autonomous.holds(a, task) for task in mine), "three left: a card may find none")

    def test_a_card_whose_ticket_ends_keeps_it(self):
        a, b = self.card(self.left, m.A), self.card(self.right, m.B)
        held = [(card, task) for card, node in ((a, self.left), (b, self.right)) for task in self.reserve(card, node)]
        a.ticket_ending, b.card_searching = True, False
        self.wait_late(held)
        self.assertTrue(all(card.autonomous.holds(card, task) for card, task in held))

    def test_a_card_in_the_middle_of_a_ticket_does_not_reserve_it(self):
        self.now += ar.LATE_SECONDS
        a = self.card(self.left, m.A)
        with patch.object(ar, "AUDIT_SLOTS_PER_TICKET", 2 * once.shown.TICKETS):  # these six are few
            offers = self.left.service.autonomous.offers(m.A, self.left.head()["head_hash"], 3)
            self.assertTrue(offers and all(offer["late"] is True for offer in offers))
            found = self.takes(a, self.left)
            self.assertTrue(found and all(task.late for task in found))
            self.assertEqual(a._for_now(found), ())
            a.ticket_ending = True
            self.assertEqual(a._for_now(found), found)
            a.card_searching = a.ticket_ending = False
            self.assertEqual(a._for_now(found), found)

    def test_a_miner_of_beta_146_reads_the_reply_as_before(self):
        """Its two readings of a reply: accepted, then outranked or redraw. The new word changes neither."""
        a, b = self.card(self.left, m.A), self.card(self.right, m.B)
        mine = self.reserve(a, self.left)
        held = [(a, task) for task in mine] + [(b, task) for task in self.reserve(b, self.right)]
        exchange, replies = a._open_audit_exchange, []
        for card in (a, b):
            card.autonomous.still_first = lambda *args, still=card.autonomous.still_first: still(*args) and True
        with patch.object(a, "_open_audit_exchange", lambda *args: replies.append(exchange(*args)) or replies[-1]):
            self.wait_late(held)
        for reply in replies:
            self.assertEqual({k: v for k, v in reply.items() if k in ("accepted", "outranked", "redraw")},
                             dict(accepted=True, outranked=False))
        self.assertIs(replies[-1]["late"], True)
        self.assertEqual(self.takes(self.card(self.right, m.OWNER, False), self.right), (), "still its own")

    def test_a_sibling_card_goes_on_with_it_at_once(self):
        folder = self.enterContext(tempfile.TemporaryDirectory(ignore_cleanup_errors=True))
        a, sibling = self.card(self.left, m.A), self.card(self.left, m.A)
        for number, card in enumerate((a, sibling)):
            card.client.card_root, card.client.worker = folder, number
            card.client._places = SimpleNamespace(place=number)
        task = self.reserve(a, self.left)[0]
        sibling.card_searching = False
        self.assertFalse(sibling.autonomous.take_ahead(sibling, task), "reserved by the first card")
        a.autonomous.still_first = lambda *args: "late"
        self.assertFalse(self.keep(a, task))
        sibling.card_searching = sibling.ticket_ending = True
        self.assertTrue(sibling.autonomous.take_ahead(sibling, task))
        self.assertFalse(a.autonomous.take_ahead(a, task))

    def test_with_no_other_door_nothing_is_given_back(self):
        """No yes lapses there: the audit would stay closed for its hour."""
        a = self.card(self.left, m.A)
        mine = self.reserve(a, self.left)
        self.now += ar.LATE_SECONDS
        rounds = self.left.service.autonomous
        with patch.object(rounds, "_owner_view", lambda: None), rounds.lock:
            self.assertFalse(rounds._late(ar._report_key(mine[0].job), mine[0].slot))


def load_tests(loader, tests, pattern):
    return loader.loadTestsFromNames([f"ALateAudit.{name}" for name in vars(ALateAudit) if name.startswith("test_")],
                                     sys.modules[__name__])


if __name__ == "__main__":
    unittest.main()
