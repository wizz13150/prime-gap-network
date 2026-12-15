import unittest
from incident_views import probe


class Atlas(unittest.TestCase):
    def test_two_overlaps_of_260_including_one_outside_first_page(self):
        v=probe("incident_atlas")
        self.assertTrue(v['refused'])
        self.assertEqual((v['tracked'],v['overlaps'],v['positions']),(258,2,2580))
