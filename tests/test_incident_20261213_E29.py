import unittest

from incident_updates_probe import A, SMALL, gpu, scan, on


class E29(unittest.TestCase):
    def test_hardware_probe_failure_preserves_work(self):
        history = gpu(scan(), on(A), scan(SMALL), {'noProbe': True}, scan(), preferred=A)
        self.assertEqual(history[3]['startup'], 'gpu_unavailable')
        for state in history[1:]:
            self.assertEqual(state['launches'], [A])
            self.assertTrue(state['running'])
            self.assertEqual(state['stops'], 0)
