import unittest

from incident_updates_probe import A, B, SMALL, LARGE, OTHER, gpu, scan, on


class G01(unittest.TestCase):
    def test_uuid_precedes_capacity_never_order(self):
        order = [scan(SMALL, LARGE, OTHER), scan(LARGE, SMALL, OTHER), scan(SMALL, LARGE, OTHER)]
        for config, chosen in [({}, B), (dict(profile=A), A), (dict(preferred=A), A)]:
            *probes, live = gpu(*order, on(chosen), **config)
            self.assertEqual([p['attached'] for p in probes], [chosen] * 3)
            self.assertEqual(live['launches'], [chosen])
            if 'profile' in config:
                self.assertEqual(live['controls'], [A])
