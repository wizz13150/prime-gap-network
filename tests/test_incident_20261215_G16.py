import unittest

from incident_updates_probe import A, LARGE, SAVE_A, gpu, scan


class G16(unittest.TestCase):
    def test_missing_configured_local_gpu_warns_without_fallback(self):
        initial, later = gpu(scan(LARGE), scan(LARGE, ms=121000), profile=A, saved=[SAVE_A])
        self.assertFalse(initial['status'])
        self.assertIn('could not resume', later['status'])
        self.assertFalse(later['launches'])
