import unittest

from incident_updates_probe import A, B, gpu, scan, start_b


class G17(unittest.TestCase):
    def test_fast_reconnect_between_samples_is_remembered(self):
        history = gpu(*start_b(), {'exit': 'failed'}, {'ready': True, 'ms': 2000},
                      scan(), {'exit': 'stopped'}, scan(), scan(), preferred=A)
        self.assertTrue(history[7]['running'] and history[7]['crashed'])
        self.assertTrue(history[8]['stopping'])
        self.assertEqual(history[8]['to'], A)
        self.assertEqual(history[-1]['launches'], [A, B, B, A])
        self.assertFalse(history[-1]['crashed'])
