import unittest

from incident_updates_probe import A, B, SMALL, gpu, scan, on, start_b, wanted


class G15(unittest.TestCase):
    def test_complete_delayed_environment_and_missing_b(self):
        single = gpu(scan(SMALL), {'wait': True}, on(A), scan(SMALL),
                     {'ms': 3000, 'ready': True, 'wait': False})
        self.assertTrue(single[3]['preparing'])
        self.assertEqual(single[-1]['arch'], ['86'])
        self.assertEqual(single[-1]['launches'], [A])
        back = gpu(*start_b(), {'exit': 'failed'}, scan(SMALL), scan(SMALL), preferred=A)
        self.assertEqual(back[-1]['launches'], [A, B, A])
        self.assertEqual(wanted(back[-1]), {A})
