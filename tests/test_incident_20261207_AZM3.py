"""AZM3. Save the last requested devices before the switch, consume them once."""
import unittest
from incident_mode_view import roles


class ModeResume(unittest.TestCase):
    def test_only_the_requested_smaller_gpu_is_started_even_after_two_samples(self):
        wanted = 'GPU-aaaaaaaa-aaaa-aaaa-aaaa-aaaaaaaaaaaa'
        for mode in ('full', 'light'):
            with self.subTest(mode=mode):
                observation = roles()[mode]
                self.assertTrue(observation['switch'])
                self.assertNotEqual(observation['before']['role'], observation['after']['role'])
                self.assertEqual(observation['flags'], 1)
                self.assertEqual(observation['restored'], [{'kind': 'gpu', 'device': wanted}])
                self.assertEqual((observation['starts'], observation['commands']), (1, [wanted]))
                self.assertEqual((observation['pending'], observation['replay']), ([], []))

    def test_all_off_and_cancel_do_not_start_any_device(self):
        for mode in ('off', 'cancel'):
            with self.subTest(mode=mode):
                state = roles()[mode]
                self.assertEqual(state['switch'], mode == 'off')
                self.assertEqual((state['restored'], state['commands'], state['starts']), ([], [], 0))
                self.assertEqual(state['before']['role'] == state['after']['role'], mode == 'cancel')
