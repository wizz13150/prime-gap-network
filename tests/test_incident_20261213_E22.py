"""La preuve conservée sur disque doit repartir après fermeture du mineur."""
import unittest
from incident_gold_rosettes import RosetteFlow


class E22(RosetteFlow):
    def setUp(self):
        super().setUp()
        self.idle()
        self.assertEqual(self.sent, [self.raw])
        self.assertEqual(self.prepared.read_bytes(), self.raw.encode("ascii"))
        self.delivery = self.new_worker()
        for offline in (True, False, False):
            self.down = offline
            self.delivery.open_audit_round(self.core.head)
            self.idle()
        self.carried = self.block()

    @unittest.expectedFailure
    def test_defaut_ouvert_reprise_des_rosettes_apres_redemarrage(self):
        # The .rosettes bytes survived, the in-memory publication queue did not.
        self.assertEqual(self.carried, self.raw, "E22 · la preuve du Gold rangé ne repart pas")
