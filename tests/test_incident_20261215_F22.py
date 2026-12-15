import unittest
from incident_ranges import TICKETS
from incident_settlement import history, replay


class Monday(unittest.TestCase):
    def setUp(self):
        self.control, *self.rivals, rollback = replay(history(TICKETS))
        self.assertEqual(rollback, self.control)
        self.assertEqual(self.control[3], 58)
        for row in [self.control, *self.rivals]:
            self.assertEqual(sum(row[4:6]), 1250000001)
            self.assertEqual(row[6], 0, 'same cutoff charged twice')

    @unittest.expectedFailure
    def test_defaut_ouvert_parts_beneficiaires_et_cible_apres_doublons(self):
        # Real grouped payment and hourly target on simulated qualified receipts.
        # These are batch reports only: no Gold or rosette output is asserted.
        self.assertEqual([row[3:] for row in self.rivals], [self.control[3:]]*3)
