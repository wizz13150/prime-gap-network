"""AZM2. The mining address survives mode changes even when Core has its own address."""
import unittest
from incident_mode_view import roles


class VisibleIdentity(unittest.TestCase):
    def test_profile_work_view_and_name_provider_keep_the_miner(self):
        miner = 'tpgn1' + 34 * 'z'
        for mode, pair in [('light', ['Light Miner', 'Full Node']), ('full', ['Full Node', 'Light Miner'])]:
            result = roles()[mode]
            for step, expected in zip(('before', 'after'), pair):
                with self.subTest(mode=mode, step=step):
                    view = result[step]
                    self.assertEqual(view['role'], expected)
                    self.assertTrue(view['provider'])
                    self.assertEqual(view['asked'], 1)
                    self.assertEqual([view[k] for k in ('profile', 'work', 'social')], [miner] * 3)
                    if expected == 'Full Node':
                        self.assertEqual((view['mining'], view['node']), (miner, ''))
