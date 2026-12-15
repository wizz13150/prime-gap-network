import unittest

from incident_updates_probe import A, B, gpu, scan, start_b, wanted


class G10(unittest.TestCase):
    def test_global_stop_during_switch_then_failure(self):
        history = gpu(*start_b(), {'stop': True}, {'exit': 'failed'},
                      scan(), {'ready': True, 'ms': 120000}, scan(), preferred=A)
        self.assertTrue(history[6]['stopping'])
        end = history[-1]
        self.assertFalse(end['retry'] or end['to'] or end['running'] or wanted(end))
        self.assertEqual(end['launches'], [A, B])
