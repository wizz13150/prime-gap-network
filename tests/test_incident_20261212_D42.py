"""Use the same report identities on two branches with different block times."""
import unittest
from incident_block_times import observations


class Replacement(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.views = observations()

    def test_completed_lookup_belongs_to_old_block_only(self):
        self.assertEqual(self.views['cached']['initial']['old'], 20)
        self.check_new_block('cached')

    def test_delayed_header_cannot_supply_replacement_time(self):
        self.assertEqual(self.views['late']['initial']['old'], 0)
        self.check_new_block('late')

    def test_wrong_header_does_not_get_an_issue_time(self):
        page = self.views['mismatch']['replacement']
        self.assertEqual((page['old'], page['current'], page['count']), (0, 0, 20))

    def test_header_retried_once_on_refresh_even_if_the_ticket_page_did_not_change(self):
        trial = self.views['mismatch']
        self.assertEqual(trial['recovered']['current'], 20)
        self.assertEqual((trial['replacement']['calls'], trial['recovered']['calls']), (2, 3))

    def test_incomplete_page_cannot_promote_an_old_cached_or_returned_gold(self):
        thin = self.views['thin']
        self.assertEqual(thin['before'], 'a' * 64)
        # The evidence of the old block stays until the new one is read; one from another block is refused.
        self.assertEqual((thin['waiting'], thin['foreign']), ('a' * 64, ''))
        self.assertEqual(thin['after'], 'b' * 64)

    def check_new_block(self, key):
        page = self.views[key]['replacement']
        self.assertEqual(page['old'], 0)
        self.assertEqual(page['current'], 20)
        self.assertEqual(page['count'], 20)
        self.assertEqual(page['calls'], 2)
