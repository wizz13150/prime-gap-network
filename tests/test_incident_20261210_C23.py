"""C23. Welcome, profile popup, process restart, first consent and second-name refusal."""
import unittest
from incident_profile_identity import readings


class C23(unittest.TestCase):
    def test_welcome_decline_survives_menu_close_and_another_process(self):
        got = readings()
        self.assertEqual(got['declinedFirst'], dict(automatic=True, choice=False,
                                                    agreed=False, after_close=''))
        self.assertEqual(got['declinedRestart']['before'], '')
        self.assertEqual(got['declinedRestart']['first'], 0)

    def test_publication_requires_the_last_choice_and_keeps_the_accepted_name(self):
        for path in ('automatic', 'accepted'):
            with self.subTest(path=path):
                self.assertEqual(readings()[path + 'First'], dict(automatic=True, choice=True,
                                 agreed=True, after_close='OrioleTest'))
                self.assertEqual(readings()[path + 'Restart']['first'], 1)
        for path in ('automatic', 'accepted', 'declined'):
            with self.subTest(path=path):
                got = readings()[path + 'Restart']
                self.assertTrue(got['bound'])
                self.assertEqual((got['signed'], got['submits']), (2, 1))
                self.assertEqual((got['observed'], got['confirmed']), ('OrioleTest', 'OrioleTest'))
