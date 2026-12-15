import unittest

import test_issued_tickets_listed as i


class WithoutGold(unittest.TestCase):
    def test_no_phantom_reservation_after_submission(self):
        f = i.OwnReservation()
        mine = f.piece("19"*32, i.OWNER, 196, i.START)
        relay = f.piece("20"*32, i.ISSUER, 197, i.START)

        def leases(pieces, **kw):
            return f.page(f.gateway(pieces, **kw))["view"]["state"]["leases"]

        # D19: my submitted or already spent reservation must disappear.
        # Since M16 the peer's live reservation must survive, with its own E.
        both = [mine, relay]
        rows = leases(both)
        self.assertEqual(len(rows), 2)
        by_request = {r["request"]: r for r in rows}
        for piece in both:
            row = by_request[piece.request]
            self.assertEqual((row["ticket_number"], row["miner_script"], row["issued_time"],
                              row["deadline_time"], row["state"]),
                             (str(piece.range + 1), piece.owner, i.START, i.START + i.HOUR, "assigned"))
        for done in (dict(reported=[mine.request]), dict(spent=[mine.range])):
            self.assertEqual(leases([mine], **done), [])
            self.assertEqual(leases(both, **done), [by_request[relay.request]])
        self.assertEqual(leases(both, spent=[mine.range, relay.range]), [])
