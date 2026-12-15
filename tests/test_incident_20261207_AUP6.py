from pathlib import Path
import unittest
import test_running_update_base as running


class AUP6(unittest.TestCase):
    def test_incomplete_gpu_selector_repaired_from_owned_package(self):
        f = running.RunningBaseTests()
        f.setUp()
        self.addCleanup(f.tearDown)
        relative = running.PRIMARY['gpu']
        missing = f.base / relative
        self.addCleanup(missing.write_bytes, missing.read_bytes())
        missing.unlink()
        with self.assertRaises(running.install.MissingCohortFile):
            running.install.CohortStore(f.store.root, f.context, f.context_sha)
        f.store = running.install.CohortStore(f.store.root, f.context, f.context_sha, running_base=f.fresh)
        staged = f.prepare()
        with self.assertRaisesRegex(ValueError, 'requires owned installation'):
            f.store.activate(staged, self.fail, self.fail, self.fail)
        seen = []
        verified = f.prepare(seen.append)
        self.assertEqual(seen, [f.fresh])
        self.assertTrue(f.store.activate(verified, lambda: True, lambda path: True, self.fail))
        active = Path(f.store.current()['cohort'])
        self.assertEqual((active / relative).read_bytes(), (f.fresh / relative).read_bytes())
        self.assertFalse(missing.exists())
