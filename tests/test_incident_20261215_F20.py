import unittest
from incident_ranges import Memory, exp, TICKETS
from incident_settlement import history, replay
from open_gold_audits import ticket_subject


class TwoStores(Memory):
    def setUp(self):
        super().setUp()
        pairs = []
        for number, a, b, _ in history(TICKETS):
            records = []
            for owner in (exp.ALICE, exp.BOB):
                self.empty_node('node'+str(number)+owner[-2:])
                piece = self.stage(exp.reservation(number-1, owner))
                records.append((piece.request, ticket_subject(piece.request, owner)))
            self.assertEqual(records[0][0], records[1][0])
            self.assertNotEqual(records[0][1], records[1][1])
            pairs.append((number, a, b, records[0][1] != records[1][1]))
        self.assertEqual(len(pairs), 29)
        self.control, *self.rivals, rollback = replay(pairs)
        self.assertEqual(self.control[:4], (29, 0, 29, 58))
        self.assertEqual(rollback, self.control)
        self.assertTrue(all(row[0] == 29 for row in self.rivals))

    @unittest.expectedFailure
    def test_defaut_ouvert_second_reglement_masque_par_atlas(self):
        # CheckEarlyGoldAuditFacts still admits a rival subject on the same physical range.
        self.assertEqual([row[2] for row in self.rivals], [29]*3)
