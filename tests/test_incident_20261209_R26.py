"""R26. Fresh GPU cards share one compact layout irrespective of device order."""
import unittest

from incident_display_paths import devices


class CardSize(unittest.TestCase):
    def test_both_model_orders_open_compact(self):
        cases = devices()
        first, second = cases['first'], cases['second']
        self.assertEqual(first['input'], second['input'][::-1])
        self.assertEqual(len(set(first['input'])), 2)
        compact = set()
        for scene in [first, second]:
            self.assertEqual(scene['initial'], 0)
            self.assertEqual([card['id'] for card in scene['cards']], scene['input'])
            for card in scene['cards']:
                self.assertEqual(card['kind'], 'GPU')
                self.assertTrue(card['visible'])
                self.assertFalse(card['expanded'])
                width, height = card['rect'][2:]
                self.assertGreater(min(width, height), 0)
                compact.add((width, height))
        self.assertEqual(len(compact), 1)

    def test_saved_expansion_only_applies_to_the_selected_card(self):
        cases = devices()
        saved = cases['saved']
        self.assertEqual(saved['initial'], 1)
        model, other = cases['first']['input']
        by_id = {card['id']: card for card in saved['cards']}
        self.assertTrue(by_id[model]['expanded'])
        self.assertFalse(by_id[other]['expanded'])
        compact = cases['first']['cards'][0]['rect'][2:]
        self.assertEqual(by_id[other]['rect'][2:], compact)
        self.assertGreater(by_id[model]['rect'][3], compact[1])
