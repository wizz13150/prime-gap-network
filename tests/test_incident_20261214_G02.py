import unittest

from incident_updates_probe import A, B, C, SMALL, LARGE, OTHER, CPU, gpu, scan, on, off


class G02(unittest.TestCase):
    def test_compatible_cards_control_only_their_own_worker(self):
        inventory, chosen, live, stopping, stopped = gpu(
            scan(SMALL, LARGE, OTHER), on(B), scan(), off(B), {'exit': 'stopped'},
            preferred=A, saved=[CPU])
        self.assertEqual(set(inventory['controls']), {A, B})
        self.assertNotIn(C, inventory['controls'])
        self.assertEqual(chosen['to'], B)
        self.assertEqual(live['launches'], [B])
        self.assertEqual(live['arch'], ['120'])
        self.assertEqual(stopping['stops'], 1)
        self.assertFalse(stopped['running'])
        self.assertEqual(stopped['saved'], [CPU])
