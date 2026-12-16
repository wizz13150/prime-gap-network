import unittest
from incident_settlement import cases, replay_cases


class Monday(unittest.TestCase):
    def setUp(self):
        self.controls, self.rivals = {}, {}
        for label, (control, *rivals, rollback) in replay_cases(cases()).items():
            self.assertEqual(rollback, control)
            self.assertEqual(control[3], 58)
            self.assertEqual(control[8], 58)
            for rival in rivals[:2]:
                if rival[2] == 58:
                    # Both placements counted. At H338 there are 51 and 55 receipts respectively.
                    self.assertEqual(rival[8], {'M12': 102, 'H487': 110}[label])
            for row in [control, *rivals]:
                self.assertEqual(sum(row[4:6]), 1250000001)
                self.assertEqual(row[6], 0, 'same cutoff charged twice')
            self.controls[label] = [control[3:]]*3
            self.rivals[label] = [row[3:] for row in rivals]
        self.assertEqual(set(self.controls), {'M12', 'H487'})
        self.assertEqual(self.rivals['M12'] == self.controls['M12'],
                         self.rivals['H487'] == self.controls['H487'])

    def test_regle_active_parts_et_cible_sans_doublons(self):
        # With UniqueTicketsActive the weekly shares and the hourly target equal those without duplicates.
        for label, (control, *rivals, _) in replay_cases(cases(), unique=True).items():
            for row in rivals:
                self.assertEqual((row[3], sum(row[4:6]), row[7]), (58, 1250000001, control[7]), label)

    @unittest.expectedFailure
    def test_defaut_ouvert_parts_beneficiaires_et_cible_apres_doublons(self):
        # Real grouped payment and hourly target on simulated qualified receipts.
        # These are batch reports only: no Gold or rosette output is asserted.
        self.assertEqual(self.rivals, self.controls)
