"""An audit kept for the end of a long ticket keeps its place when the draw of its report changes meanwhile.

Astra, report 7 (24 Dec 2026), found by reading: the card says every 30 s that it still wants its audit, on the draw it
was handed. Its door answered with the new draw before it prolonged the lease, so the place was lost after two minutes."""
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_oui_du_responsable as yes

ar, m = yes.ar, yes.m


class TheReservationOutlivesItsDraw(yes.TheOwnerSaysYes):
    def redraw_everywhere(self, request):
        """Every node agrees on another block of its reach."""
        other = self.blocks.setdefault(96, m.vectors.beacon(77))
        for node in self.nodes:
            rounds = node.service.autonomous
            with rounds.lock:
                job, draw, _ = rounds.prior[request]
                rounds.prior[request] = (*rounds._drawn_on(job, draw, other, 96), 96)

    def kept(self, place, ticket):
        """A card at door 0 reserves that place and asks again every 30 s; its draw changes after 40 s."""
        request, report, beacon = self.reports[place // 2]
        slot, card, told = place % 2, "0014" + "a" * 40, []
        self.begin(lambda i, j, kind: 0.3, lasts=ticket + 60)
        rounds, began = self.nodes[0].service.autonomous, self.vc.now
        with rounds.lock:
            rounds.offered.setdefault(ar.prior_key(request), set()).add((slot, card))

        def ahead():
            since, taken = int(ar.time.time()), [[request, report, beacon, slot]]
            while self.vc.now < began + ticket:
                told.append(rounds.note_taken(card, m.PARENT, self.sign(card, {"taken": taken, "since": since}),
                                              request, taken, since))
                self.vc.sleep(ar.COMPUTING_SECONDS)
        self.vc.spawn(began, ahead)
        self.vc.at(began + 40, lambda: self.redraw_everywhere(request))
        holders = []
        for second in range(60, ticket, 20):
            self.vc.at(began + second, lambda: holders.append(
                [(node.service.autonomous._granted((request, report), slot) or {}).get("actor") for node in self.nodes]))
        self.finish()
        with rounds.lock:
            rounds.prior[request] = self.before[request]
        for node in self.nodes[1:]:
            node.service.autonomous.prior[request] = self.before[request]
        return card, told, holders

    def test_the_place_is_kept_for_the_whole_ticket(self):
        self.before = dict(self.left.service.autonomous.prior)
        for place in range(6):
            with self.subTest(place=place):
                card, told, holders = self.kept(place, 600)
                self.assertTrue(told[0]["accepted"])
                self.assertTrue(all("redraw" in reply for reply in told[2:]), "the door hands the new draw every time")
                self.assertTrue(all(who == [card] * len(self.nodes) for who in holders),
                                "lost on a node before the ticket ended")


def load_tests(loader, tests, pattern):
    return loader.loadTestsFromName("test_the_place_is_kept_for_the_whole_ticket", TheReservationOutlivesItsDraw)


if __name__ == "__main__":
    unittest.main()
