"""The draw journal of the ticket-draw experiment (tirage_mode.noter): one line per draw,
bounded in size, and a write failure never blocks a draw but is reported."""
import contextlib
import io
import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "src/engine/gold"))
import tirage_mode  # noqa: E402


class DrawJournalTest(unittest.TestCase):
    def setUp(self):
        self.folder = Path(tempfile.mkdtemp())
        self.database = self.folder / "issuer.sqlite"
        self.plages = {7: "120", 9: "95", 11: "130"}

    def journal(self):
        return self.folder / tirage_mode.JOURNAL

    def test_one_line_per_draw(self):
        tirage_mode.noter(self.database, "pouce", [7, 9, 11], self.plages, 9, "miner-a")
        tirage_mode.noter(self.database, "actuel", [7, 11], self.plages, 11, "miner-b")
        lines = [json.loads(line) for line in self.journal().read_text(encoding="utf-8").splitlines()]
        self.assertEqual([(l["mode"], l["mineur"], l["plage"]) for l in lines], [("pouce", "miner-a", 95), ("actuel", "miner-b", 130)])
        self.assertEqual(lines[0]["pool"], [95, 120, 130])

    def test_journal_is_bounded(self):
        old_limit = tirage_mode.JOURNAL_MAX
        tirage_mode.JOURNAL_MAX = 200
        try:
            for _ in range(10):
                tirage_mode.noter(self.database, "pouce", [7, 9, 11], self.plages, 7, "miner-a")
        finally:
            tirage_mode.JOURNAL_MAX = old_limit
        rotated = self.folder / (tirage_mode.JOURNAL + ".1")
        self.assertTrue(rotated.exists())
        self.assertLessEqual(self.journal().stat().st_size, 200 + 200)
        total = len(self.journal().read_text().splitlines()) + len(rotated.read_text().splitlines())
        self.assertLessEqual(total, 10)
        self.assertGreater(total, 0)

    def test_failure_is_reported_and_never_raised(self):
        self.journal().mkdir()  # a folder where the journal should be: the write fails
        errors = io.StringIO()
        with contextlib.redirect_stderr(errors):
            tirage_mode.noter(self.database, "pouce", [7, 9, 11], self.plages, 7, "miner-a")
        self.assertIn("work-draw.log", errors.getvalue())


if __name__ == "__main__":
    unittest.main()
