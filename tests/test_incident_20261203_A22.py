"""A22: refuse an inconsistent helper before draining the previous version."""
from pathlib import Path
from incident_update_path import HELPER, UpdatePath, installer


class BeforeSwitch(UpdatePath):
    def test_candidate_helper_must_match_its_deployment(self):
        self.release(ui=True, mismatch=True)
        with self.inert_processes():
            prepared = self.call("prepare_install")
            self.assertTrue(prepared["publisher_authenticated"])
            installer.inventory(prepared["candidate"]["cohort"])
            with self.assertRaisesRegex(ValueError, "helper fingerprint differs"):
                self.call("install")
        self.assertEqual(self.events, [])
        self.unchanged()

    def test_prepared_helper_replaced_by_same_size_older_bytes(self):
        self.release(ui=True)
        with self.inert_processes():
            candidate = self.call("prepare_install")["candidate"]
            helper = Path(candidate["cohort"]) / HELPER
            previous = (self.old / HELPER).read_bytes()
            self.assertEqual(len(previous), helper.stat().st_size)
            self.assertNotEqual(previous, helper.read_bytes())
            helper.write_bytes(previous)
            with self.assertRaisesRegex(ValueError, "fingerprint differs.*horizon-updater"):
                self.call("install")
        self.assertEqual(self.events, [])
        self.unchanged()

    def test_coherent_helper_precedes_drain(self):
        self.release(ui=True)
        with self.inert_processes():
            self.assertTrue(self.call("prepare_install")["publisher_authenticated"])
            self.assertTrue(self.call("install")["installation_committed"])
        self.assertEqual(self.events, ["--help", "--self-test", "open", "drain", "restart", "close"])
