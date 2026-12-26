import unittest

from incident_updates_probe import A, SMALL, gpu, scan, on


class G14(unittest.TestCase):
    def test_read_only_preference(self):
        live = gpu(scan(SMALL), on(A), blocked=True)[-1]
        self.assertEqual(live['launches'], [A])
        self.assertEqual(live['preferred'], '')
