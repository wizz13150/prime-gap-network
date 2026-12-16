"""R16. The local work page remains the source with an empty remote feed."""
import unittest
from incident_work_screen import readings


class OwnedWorkView(unittest.TestCase):
    def test_local_ticket_and_source_are_visible_without_a_remote_read(self):
        view = readings()
        self.assertEqual((view['origin'], view['reason']), ('gateway', ''))
        self.assertGreater(view['local'], 0)
        self.assertEqual((view['remote'], view['fallback']), (0, 0))
        self.assertEqual(view['cells']['Ticket 431']['id'], f'{431:064x}')

    def test_only_the_local_certificate_is_recognised_on_the_issuer_error(self):
        view = readings()
        self.assertTrue(view['admitted'])
        self.assertFalse(view['wrongHost'])
        self.assertFalse(view['wrongKey'])
        self.assertFalse(view['public'])
