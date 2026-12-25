"""D33. Drafts are scoped to the current identity and room through late replies."""
import unittest
from incident_diagnostic_views import social


class DraftIsolation(unittest.TestCase):
    def test_late_directory_reply_cannot_replace_the_active_composer(self):
        for scenario, initial in [('new',''), ('legacy','legacy')]:
            with self.subTest(scenario=scenario):
                stages = social('drafts')[1][scenario]
                self.assertEqual(stages['initial'], [0, initial, bool(initial)])
                self.assertEqual(stages['second'], [1, '', False])
                self.assertEqual(stages['newOwner'], [1, '', False])
                self.assertEqual(stages['beforeLate'], [1, 'B second', True])
                self.assertEqual(stages['afterLate'], stages['beforeLate'])

    def test_room_and_owner_match_the_actual_send_requests(self):
        for scenario in ['new','legacy']:
            with self.subTest(scenario=scenario):
                stages = social('drafts')[1][scenario]
                self.assertEqual(stages['restoredSecond'], [1, 'A second', True])
                self.assertEqual(stages['restoredFirst'], [0, 'A first', True])
                self.assertEqual(stages['outbox'], [['B','two','B second'], ['A','one','A first']])
                self.assertEqual(stages['savedSecond'], 'A second')
