import unittest

from incident_updates_probe import A, B, LARGE, CPU, SAVE_A, gpu, scan


class G03(unittest.TestCase):
    def test_resume_previous_card_until_local_timeout(self):
        for second, expected in [(scan(ms=119000), A), (scan(LARGE, ms=121000), B)]:
            waiting, live = gpu(scan(LARGE), second, saved=[CPU, SAVE_A], preferred=B)
            self.assertFalse(waiting['running'])
            self.assertIn(SAVE_A, waiting['saved'])
            self.assertEqual(live['launches'], [expected])
            self.assertEqual(live['saved'], [CPU])
