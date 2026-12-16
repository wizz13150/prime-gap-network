"""R23. Fresh CPU score page, deterministic W1 receipt and no unsolicited controller."""
import unittest
from incident_work_views import benchmark


class CpuPage(unittest.TestCase):
    def test_cpu_first_no_implicit_run_and_a_valid_result_survives_reopen(self):
        case = benchmark()['correct']
        before, after, reopened = case['fresh'], case['after'], case['reopened']
        for view in (before, reopened):
            self.assertEqual((view['tab'], view['panel']), ('Benchmark', 'CPU score'))
            self.assertTrue(view['enabled'] and view['visible'])
            self.assertTrue(view['phase'].startswith('Ready'))
            self.assertEqual(view['workload'], case['sha'])
        self.assertEqual((before['rows'], before['calls']), (0, 0))
        self.assertEqual(case['result'], 'saved')
        self.assertTrue(case['receipt']['valid'])
        self.assertFalse(case['receipt']['network_published'])
        self.assertEqual(case['receipt']['workload']['sha256'], case['sha'])
        self.assertEqual(case['receipt']['positions_per_second'], 10_000_000_000)
        self.assertEqual((after['calls'], reopened['calls'], reopened['rows']), (1, 1, 1))
        self.assertEqual(after['record'], reopened['record'])
        self.assertEqual(reopened['record'][1:3], ['Fixture CPU 8000', '10 billion positions per second'])
        self.assertEqual(reopened['record'][4], 'Stable')

    def test_bad_gap_never_reappears_as_a_measurement(self):
        case = benchmark()['wrong']
        self.assertEqual(case['result'], 'wrong-answer')
        self.assertEqual((case['fresh']['calls'], case['reopened']['calls']), (0, 1))
        self.assertEqual((case['after']['rows'], case['reopened']['rows']), (0, 0))
        self.assertEqual(case['receipt'], {})
