import unittest

from incident_updates_probe import A, B, gpu, scan, on, off, wanted


class G11(unittest.TestCase):
    def test_card_being_stopped_cannot_be_fallback(self):
        history = gpu(scan(), on(A), off(A), on(B), {'exit': 'stopped', 'refuse': True},
                      scan(), {'refuse': False}, scan(), preferred=A)
        self.assertTrue(history[2]['stopping'])
        self.assertFalse(history[3]['from'])
        self.assertFalse(wanted(history[-1]))
        self.assertEqual(history[-1]['launches'], [A])
