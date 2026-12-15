import unittest

from incident_updates_probe import B, LARGE, CPU, SAVE_A, gpu, scan, on, off, wanted


class G12(unittest.TestCase):
    def test_manual_choice_settles_gpu_resumes_only(self):
        history = gpu(scan(LARGE), on(B), off(B), {'exit': 'stopped'},
                      scan(), scan(ms=121000), saved=[SAVE_A, CPU])
        self.assertIn(SAVE_A, history[0]['saved'])
        for state in history[1:]:
            self.assertEqual(state['saved'], [CPU])
        self.assertFalse(wanted(history[-1]))
        self.assertEqual(history[-1]['launches'], [B])
