import unittest
import test_issued_tickets_listed as i


class WithoutGold(unittest.TestCase):
    def test_no_phantom_reservation_after_submission(self):
        f=i.OwnReservation()
        mine=f.piece("19"*32,i.OWNER,196,i.START)
        relay=f.piece("20"*32,i.ISSUER,197,i.START)
        def leases(**kw):
            return f.page(f.gateway([mine,relay],**kw))['view']['state']['leases']
        row,=leases()
        self.assertEqual((row['ticket_number'],row['issued_time'],row['deadline_time']),
                         ('197',i.START,i.START+i.HOUR))
        self.assertEqual(leases(reported=[mine.request]),[])
        self.assertEqual(leases(spent=[mine.range]),[])
