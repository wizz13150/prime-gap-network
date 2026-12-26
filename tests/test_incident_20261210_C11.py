"""C11. The active Gold account may appear well after a legacy profile was cached."""
import unittest
from incident_profile_identity import readings


class C11(unittest.TestCase):
    def assert_active(self, case):
        got = readings()[case]
        self.assertEqual((got['before'], got['failed']), ('', ''), case)
        self.assertEqual((got['interval'], got['after_six']), (10000, 60000))
        self.assertEqual(got['asked'], 7)
        self.assertTrue(got['all_active'] and got['stopped'])

    def test_busy_or_absent_wallet_retries_until_valid_address(self):
        for case in ('late', 'ready'):
            with self.subTest(case=case):
                self.assert_active(case)

    def test_previous_account_must_not_silence_selected_wallet(self):
        for case in ('readyCache', 'lateWorker'):
            with self.subTest(case=case):
                self.assert_active(case)

    def test_legacy_non_gold_profiles_keep_their_own_address(self):
        for case in ('legacyCache', 'legacyWorker'):
            with self.subTest(case=case):
                got = readings()[case]
                self.assertTrue(got['legacy_preserved'])
                self.assertEqual(got['asked'], 0)

    def test_legacy_remote_worker_profile_is_ignored(self):
        got = readings()['legacyRemoteWorker']
        self.assertFalse(got['legacy_preserved'])
        self.assertEqual((got['before'], got['asked']), ('', 0))

    def test_foreign_account_then_offline_then_reconnect(self):
        got = readings()['acceptedRestart']
        self.assertTrue(got['foreign_refused'] and got['bound'])
        self.assertEqual((got['submits'], got['observed']), (1, 'OrioleTest'))
