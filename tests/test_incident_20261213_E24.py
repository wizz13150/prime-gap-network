import unittest
from incident_views import probe


class Loss(unittest.TestCase):
    def setUp(self):
        self.v=probe("incident_atlas")
        self.assertEqual(self.v["before"],318)
        self.assertTrue(self.v["retained"])
        self.assertIn("Invalid ordered atlas assignment",self.v["alert"])
        self.assertEqual((self.v["after"],self.v["reset"]),(320,''))

    def test_stale_map_identifies_last_good_snapshot_and_overlaps(self):
        """The warning must identify the retained height and both duplicate assignments."""
        self.assertIn("318",self.v["warning"])
        self.assertRegex(self.v["warning"],r"\b2\b")
        self.assertIn("2 overlapping assignments",self.v["current"])
        self.assertNotIn("last map",self.v["current"])
        self.assertTrue(self.v["legacy"])
        self.assertTrue(self.v["invalidRejected"])
