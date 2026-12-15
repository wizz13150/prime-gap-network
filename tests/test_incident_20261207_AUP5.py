from pathlib import Path
import unittest
import test_running_update_base as running


class AUP5(unittest.TestCase):
    def test_fresh_core_survives_stale_selector_and_failed_candidate(self):
        f = running.RunningBaseTests()
        f.setUp()
        self.addCleanup(f.tearDown)
        with self.assertRaisesRegex(ValueError, 'Installed versions changed'):
            f.store.prepare(f.client, ['cpu'])
        verified, restored = [], []
        candidate = f.prepare(verified.append)
        f.assert_new_core(candidate)
        self.assertEqual(verified, [f.fresh])
        self.assertFalse(f.store.activate(candidate, lambda: True, lambda path: False,
                                          lambda before, after: restored.append((before, after))))
        self.assertEqual(restored, [(f.fresh, Path(candidate['cohort']))])
        self.assertEqual(Path(f.store.current()['cohort']), f.fresh)
        retry = f.prepare(verified.append)
        f.assert_new_core(retry)
        self.assertTrue(f.store.activate(retry, lambda: True, lambda path: True, self.fail))
        self.assertEqual(Path(f.store.current()['previous']['cohort']), f.fresh)
