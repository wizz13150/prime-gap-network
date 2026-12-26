"""What holds the clocks of a card down (Alex, 26 Dec 2026): read from the driver, never guessed."""
import pathlib
import sys
import unittest
from unittest import mock

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1] / 'src/engine/runtime_host'))

import horizon_hardware_probe as probe

CARD = 'GPU-9b4a9af7-c0e9-a061-212b-9d31188a24ac, NVIDIA GeForce RTX 3090, 8.6, 560.94, 24576, 9000, 100, 215.0, 350.0, 82, 1200, 5001'
FREE = ', Not Active'


class ClockLimit(unittest.TestCase):
    def test_the_most_serious_limit_is_told(self):
        for states, limit in ((', Active' + FREE * 3, 'THERMAL'), (FREE + ', Active, Active' + FREE, 'THERMAL'),
                              (FREE * 2 + ', Active, Active', 'HARDWARE'), (FREE * 3 + ', Active', 'POWER/CURRENT'),
                              (FREE * 4, 'NONE')):
            self.assertEqual(probe.parse_gpu_csv(CARD + states + '\n')[0]['clock_limit'], limit, states)

    def test_an_unread_limit_is_never_none(self):
        for states in ('', FREE * 3 + ', [N/A]'):
            self.assertIsNone(probe.parse_gpu_csv(CARD + states + '\n')[0]['clock_limit'])
        with self.assertRaises(ValueError):
            probe.parse_gpu_csv(CARD + FREE + '\n')

    def test_a_driver_without_these_names_still_lists_its_cards(self):
        asked = []

        def query(_, fields):
            asked.append(len(fields))
            known = len(fields) == len(probe.FIELDS)
            return mock.Mock(returncode=0 if known else 2, stdout=CARD + '\n' if known else '', stderr='not a valid field')
        with mock.patch.object(probe, 'query', query):
            found = probe.probe('nvidia-smi')
        self.assertEqual((found['available'], len(found['devices']), found['devices'][0]['clock_limit']), (True, 1, None))
        self.assertEqual(asked, [len(probe.FIELDS) + len(probe.LIMITS), len(probe.FIELDS)])


if __name__ == '__main__':
    unittest.main()
