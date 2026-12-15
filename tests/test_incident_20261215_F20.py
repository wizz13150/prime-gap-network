import unittest
from incident_ranges import Memory, exp
from incident_settlement import cases, replay_cases
from open_gold_audits import ticket_subject


class TwoStores(Memory):
    def setUp(self):
        super().setUp()
        samples = cases()
        for label, pairs in samples.items():
            subjects = set()
            for number, a, b, left, right in pairs:
                self.assertLess(a, b)
                records = []
                for owner in (left, right):
                    self.empty_node(f'node-{label}-{number}-{owner[-2:]}')
                    piece = self.stage(exp.reservation(number-1, owner))
                    records.append((piece.request, ticket_subject(piece.request, owner)))
                self.assertEqual(records[0][0], records[1][0])
                self.assertNotEqual(records[0][1], records[1][1])
                subjects.update(subject for _, subject in records)
            self.assertEqual(len(pairs), 29)
            self.assertEqual(len(subjects), 58)
        self.sizes = {}
        for label, (control, *rivals, rollback) in replay_cases(samples).items():
            self.assertEqual(control[:4], (29, 0, 29, 58))
            self.assertEqual(rollback, control)
            self.assertTrue(all(row[0] == 29 for row in rivals))
            self.sizes[label] = [row[2] for row in rivals]
        # A partial fix must not hide behind the single expected failure.
        self.assertEqual(self.sizes['M12'], self.sizes['H487'])

    @unittest.expectedFailure
    def test_defaut_ouvert_second_reglement_masque_par_atlas(self):
        # CheckEarlyGoldAuditFacts still admits a rival subject on the same physical range.
        self.assertEqual(self.sizes, {'M12': [29]*3, 'H487': [29]*3})
