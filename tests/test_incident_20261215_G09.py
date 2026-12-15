import unittest

from incident_updates_probe import A, B, gpu, scan, on, wanted


class G09(unittest.TestCase):
    def test_snapshot_restores_a_before_next_scan(self):
        state = gpu(scan(), on(A), on(B), {'exit': 'stopped', 'refuse': True},
                    scan(), preferred=A)[-1]
        self.assertFalse(state['running'])
        self.assertEqual(wanted(state), {A})
        resume = [dict(kind='gpu', device=uuid) for uuid in wanted(state)]
        new = gpu(scan(), preferred=B, saved=resume)[-1]
        self.assertEqual(new['launches'], [A])
