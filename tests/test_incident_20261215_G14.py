import unittest

from incident_updates_probe import A, SMALL, gpu, scan, on


class G14(unittest.TestCase):
    def test_read_only_preference_and_paired_mode(self):
        for config in [dict(blocked=True), dict(paired=A)]:
            live = gpu(scan(SMALL), on(A), **config)[-1]
            self.assertEqual(live['launches'], [A])
            self.assertEqual(live['preferred'], '')
