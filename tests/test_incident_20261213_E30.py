import unittest

from incident_updates_probe import A, run_probe


class E30(unittest.TestCase):
    def test_one_second_samples_partial_row_and_page_visibility(self):
        trace = [dict(elapsed=1000 * second, fields=f'{50 + second},120,60,1300,3000')
                 for second in range(1, 7)]
        trace += [dict(elapsed=7000, visible=False), dict(elapsed=11000, visible=False),
                  dict(elapsed=12000, fields='[N/A],150,[N/A],[N/A],[N/A]'),
                  dict(elapsed=13000, fields='81,180,61,1330,3010')]
        samples = run_probe('aux', trace=trace, id=A)
        self.assertEqual([s['count'] for s in samples], [1, 2, 3, 4, 5, 6, 6, 6, 7, 8])
        self.assertEqual([s['util'] for s in samples[:6]], list(range(51, 57)))
        self.assertFalse(samples[6]['live'])
        self.assertEqual(samples[7]['util'], 10)
        self.assertEqual((samples[8]['util'], samples[8]['power']), (10, 150))
        self.assertEqual(samples[-1]['util'], 81)
        self.assertEqual(samples[-1]['failures'], 0)
