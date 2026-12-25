"""C29. Render the actual Social tab and its neighbour under four Qt scale factors."""
import unittest
from incident_diagnostic_views import social


class SocialLabel(unittest.TestCase):
    def test_complete_label_and_last_glyph_at_every_scale(self):
        for factor, scene in social('tabs').items():
            for row in scene['tabs']:
                with self.subTest(scale=factor, cards=row['states']):
                    self.assertAlmostEqual(row['scale'], factor, places=2)
                    self.assertEqual(row['label'], 'SOCIAL\nCOMMUNITY SPACE')
                    self.assertTrue(row['visibleE'])
                    self.assertLessEqual(row['edge'], row['dot'][0])
                    self.assertLessEqual(row['dot'][0]+row['dot'][2], row['social'][2])

    def test_selection_does_not_move_mining_or_overlap_the_wallet(self):
        for factor, scene in social('tabs').items():
            states = scene['tabs']
            self.assertEqual([row['states'] for row in states], [0,8,0])
            self.assertEqual(states[0]['mining'], states[-1]['mining'])
            for row in states:
                with self.subTest(scale=factor, cards=row['states']):
                    self.assertEqual(row['mining'], row['before'])
                    self.assertGreaterEqual(row['mining'][2], row['need'])
                    for left, right in [('mining','wallet'), ('wallet','social')]:
                        self.assertEqual(row[left][2:], row[right][2:])
                        self.assertLessEqual(row[left][0]+row[left][2], row[right][0])
