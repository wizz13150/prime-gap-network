"""R28. Regular and burst delivery of the same accepted observations."""
import unittest

from incident_display_paths import bursts


START = 150_000_000_000_000_000_000
PAIRS = [f'{START + 200001 + 10000*i}:{gap}'
         for i, gap in enumerate((1008, 1180, 1090, 956, 960, 962))]


class BurstDelivery(unittest.TestCase):
    def test_exact_positions_counts_and_recent_table_before_durable_write(self):
        for mode, counts in [('regular', range(7)), ('burst', [0, 3, 3, 6, 6])]:
            stages = bursts()[mode]
            self.assertEqual(len(stages), len(counts))
            for stage, count in zip(stages, counts):
                with self.subTest(mode=mode, count=count):
                    self.assertEqual(stage['positions'], str(200000 + count*10000))
                    self.assertEqual(stage['current'], str(START + 200000 + count*10000))
                    self.assertEqual(stage['received'], count)
                    self.assertEqual(stage['coalesced'], 0)
                    self.assertCountEqual(stage['pairs'], PAIRS[:count])
                    self.assertGreaterEqual(len(stage['recent']), 3)
                    latest = min(count, len(stage['recent']))
                    self.assertEqual(stage['recent'][:latest], PAIRS[:count][::-1][:latest])

    def test_flights_use_discovery_order_even_when_ranking_and_recent_disagree(self):
        data = bursts()
        self.assertEqual(data['regular'][-1]['pairs'], PAIRS)
        for group, lo, hi in [(1, 0, 3), (3, 3, 6)]:
            with self.subTest(group=group):
                stage = data['burst'][group]
                self.assertEqual(stage['pairs'][lo:hi], PAIRS[lo:hi])
                repeat = data['burst'][group+1]
                self.assertEqual(stage['pairs'], repeat['pairs'])
                self.assertEqual(stage['born'], repeat['born'])

    def test_overlapping_bursts_never_schedule_a_newer_find_first(self):
        last = bursts()['burst'][-1]
        for timing in ['born', 'fast']:
            with self.subTest(timing=timing):
                starts = last[timing]
                self.assertEqual(len(starts), len(PAIRS))
                self.assertEqual(starts, sorted(starts))
                self.assertGreater(starts[2], starts[0])
