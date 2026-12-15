import unittest

from incident_updates_probe import A, B, gpu, scan, on, wanted


class G07(unittest.TestCase):
    def test_idle_attached_card_is_not_a_fallback(self):
        end = gpu(scan(), on(B), {'refuse': True}, scan(), scan(), preferred=A)[-1]
        self.assertFalse(end['launches'] or end['to'] or wanted(end))
        self.assertIn('could not start', end['status'])
