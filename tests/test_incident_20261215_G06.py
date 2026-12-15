import unittest

from incident_updates_probe import A, B, gpu, scan, start_b, wanted


class G06(unittest.TestCase):
    def test_switch_stable_after_one_minute(self):
        for ms, launches in [(59000, [A, B, A]), (61000, [A, B, B])]:
            history = gpu(*start_b(), scan(ms=ms), {'exit': 'failed'}, scan(),
                          {'ready': True, 'ms': 2100}, scan(), scan(), preferred=A)
            self.assertTrue(history[7]['retry'])
            final = history[-1]
            self.assertEqual(final['launches'], launches)
            self.assertEqual(wanted(final), {launches[-1]})
