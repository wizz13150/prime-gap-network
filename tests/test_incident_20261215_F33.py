import unittest
from incident_views import probe


class FirstWindow(unittest.TestCase):
    def setUp(self):
        self.rows=probe('incident_page')
        self.assertEqual(self.rows['initial'][0],'115')
        self.assertEqual(self.rows['total'],204)
        self.assertEqual(self.rows['cold_rows'],100)
        self.assertEqual(self.rows['cold_first'],'3000')

    def test_defaut_ouvert_cold_start_reads_deeper_pages_before_first_display(self):
        """One first page per peer is sufficient for a newest window."""
        self.assertEqual(self.rows['cold_reads'],2)
        self.assertFalse(self.rows['cold_exact'])
        self.assertEqual(self.rows['cold_minimum'],230)
        self.assertEqual(self.rows['cold_total'],380)
        self.assertTrue(self.rows['cold_all'] and self.rows['cold_bound'])
        self.assertTrue(self.rows['all'] and self.rows['bound'])
