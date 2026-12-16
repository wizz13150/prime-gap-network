"""H165. Twenty reports in one block are not twenty identical issue times."""
import unittest
from incident_block_times import observations


class IssuedBounds(unittest.TestCase):
    def test_only_the_signed_hour_is_an_exact_issue_and_expiration(self):
        rows = observations()['cached']
        self.assertEqual(rows['initial'], dict(old=20, current=0, settled=20, signed=0, calls=1, count=20))
        self.assertEqual(rows['mixed']['signed'], 1)
        self.assertEqual(rows['mixed']['settled'], 20)  # 16 Dec 2026: a settled ticket says Settled, its signed hour stays
