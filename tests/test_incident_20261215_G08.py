import unittest

from incident_updates_probe import A, B, gpu, scan, on, wanted


class G08(unittest.TestCase):
    def test_switch_one_millisecond_before_restart(self):
        history = gpu(scan(), on(A), {'exit': 'failed'}, {'ms': 1999}, on(B),
                      {'ready': True, 'ms': 1}, scan(), preferred=A)
        self.assertTrue(history[3]['retry'])
        self.assertFalse(history[4]['retry'])
        self.assertEqual(history[-1]['launches'], [A, B])
        self.assertEqual(wanted(history[-1]), {B})
