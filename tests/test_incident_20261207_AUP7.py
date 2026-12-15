import unittest

from incident_updates_probe import A, BOTH, gpu, on, scan


class AUP7(unittest.TestCase):
    def test_refresh_and_worker_stop_while_file_verification_is_paused(self):
        before, live, read, stopped = gpu(scan(), on(A), {'slow': BOTH}, {'exit': 'stopped'}, preferred=A)
        self.assertEqual(live['launches'], [A])
        self.assertEqual(read['events'], ['refresh', 'stop', 'verified'])
        self.assertTrue(read['stopping'])
        self.assertEqual(stopped['stops'], 1)
        self.assertFalse(stopped['running'])
