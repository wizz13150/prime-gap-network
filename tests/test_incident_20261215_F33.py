import unittest
from incident_views import probe


class FirstWindow(unittest.TestCase):
    def setUp(self):
        self.rows=probe('incident_page')
        self.assertEqual(self.rows['initial'][0],'115')
        self.assertEqual(self.rows['total'],204)
        self.assertEqual(self.rows['cold_rows'],100)
        self.assertEqual(self.rows['cold_first'],'3000')

    @unittest.expectedFailure
    def test_defaut_ouvert_cold_start_reads_deeper_pages_before_first_display(self):
        """One first page per peer is sufficient for a newest window."""
        self.assertEqual(self.rows['cold_reads'],2)
