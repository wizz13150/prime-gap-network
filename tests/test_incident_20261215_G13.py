import unittest

from incident_updates_probe import A, B, gpu, scan, on, off


class G13(unittest.TestCase):
    def test_cancel_restores_persisted_uuid(self):
        history = gpu(scan(), on(A), on(B), off(B), {'exit': 'stopped'},
                      on(A), scan(), preferred=A)
        self.assertEqual(history[2]['preferred'], B)
        self.assertEqual(history[3]['preferred'], A)
        final = history[-1]
        self.assertEqual(final['launches'], [A, A])
        restart = gpu(scan(), on(A), preferred=final['preferred'])
        self.assertEqual(restart[0]['attached'], A)
        self.assertEqual(restart[-1]['launches'], [A])
