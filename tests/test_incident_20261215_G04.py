import unittest

from incident_updates_probe import A, B, gpu, scan, on


class G04(unittest.TestCase):
    def test_refusal_returns_once_or_warns(self):
        for also_refuse_a in (False, True):
            result = gpu(scan(), on(A), on(B), {'exit': 'stopped', 'refuse': True},
                         scan(), {'refuse': also_refuse_a}, scan(), scan(), scan(ms=61000), preferred=A)
            self.assertEqual(result[4]['to'], A)
            final = result[-1]
            self.assertFalse(final['to'] or final['retry'])
            if also_refuse_a:
                self.assertEqual(final['launches'], [A])
                self.assertFalse(final['running'])
                self.assertIn('could not start', final['status'])
            else:
                self.assertEqual(final['launches'], [A, A])
                self.assertTrue(final['running'])
