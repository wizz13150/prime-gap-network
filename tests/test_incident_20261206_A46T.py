import unittest
from incident_views import probe


class BothPeers(unittest.TestCase):
    def test_intermediate_reports_around_53_and_115_in_reverse_time(self):
        rows=probe('incident_page')
        self.assertEqual(rows['initial'],['115','287','275','53'])
        self.assertEqual(rows['total'],204)
        self.assertTrue(rows['all'] and rows['bound'])
