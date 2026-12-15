import unittest

from incident_updates_probe import A, B, gpu, scan, on, off, wanted


class G05(unittest.TestCase):
    def test_off_while_gateway_pending_cancels_retry(self):
        history = gpu(scan(), on(B), {'wait': True}, scan(), off(B),
                      {'wait': False, 'ready': True, 'ms': 3000}, scan(), preferred=A)
        self.assertTrue(history[3]['preparing'])
        final = history[-1]
        self.assertFalse(final['retry'] or final['requested'] or wanted(final))
        self.assertEqual(final['launches'], [])
