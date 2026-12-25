"""A50. Search time follows the job and excludes audits and pause time."""
import unittest
from incident_mining_screen import readings


class ActiveTime(unittest.TestCase):
    def test_resume_same_ticket_without_audits_or_idle_time(self):
        clock = readings('clock')['clock']
        for state in ('initialAudit', 'pause', 'secondAudit'):
            self.assertNotIn('Elapsed', clock[state])
        self.assertEqual(clock['pausedNs'], '13000000000')
        self.assertIn('Elapsed 00:00:13', clock['first'])
        self.assertEqual(clock['resumed'], clock['first'])
        self.assertIn('Elapsed 00:00:19', clock['later'])

    def test_no_carried_duration_when_missing_or_starting_the_next_ticket(self):
        clock = readings('clock')['clock']
        self.assertEqual(clock['missing'], 'Elapsed —')
        self.assertEqual(clock['resetNs'], '0')
        self.assertIn(clock['following'], ('Elapsed —', 'Elapsed 00:00:00'))
