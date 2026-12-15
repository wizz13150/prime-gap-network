import unittest
from incident_views import probe


class Evidence(unittest.TestCase):
    def test_exact_115_during_conflicting_owner_root_and_block_refresh(self):
        v=probe("incident_atlas")
        self.assertEqual(v['initial'],'b'*64)
        self.assertTrue(v['clear'])
        self.assertEqual(v['lookups'],0)
        self.assertEqual(v['restored'],'f'*64)
