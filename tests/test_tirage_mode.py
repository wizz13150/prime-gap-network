"""The ticket draw switch (tirage_mode.py) is safe in every state of its file.

The issuer reads work-draw.json at each draw. These tests check that a missing,
broken or unknown file always falls back to the original draw, that the "pouce"
mode keeps the older range by number and not by text, and that the draw journal
can never stop a draw: a bad entry or an unwritable folder only prints a line.

Run against another copy of the engine: PGN_GOLD_SOURCE=<folder> python test_tirage_mode.py
"""
import contextlib
import io
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest

SOURCE = Path(os.environ.get("PGN_GOLD_SOURCE") or Path(__file__).resolve().parents[1] / "src/engine/gold")
sys.path[:0] = [str(SOURCE)]

import tirage_mode  # noqa: E402
from tirage_mode import FICHIER, JOURNAL, choisir, mode_tirage, noter, parts_egales  # noqa: E402


class Folder(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.folder = Path(folder.name)
        self.database = self.folder / "issuer.sqlite"

    def write_switch(self, text):
        (self.folder / FICHIER).write_text(text, encoding="utf-8")


class Switch(Folder):
    def test_missing_file_is_the_original_draw(self):
        self.assertEqual(mode_tirage(self.database), "actuel")

    def test_each_known_mode_is_read(self):
        for mode in ("actuel", "parts", "pouce"):
            with self.subTest(mode=mode):
                self.write_switch(json.dumps({"mode": mode}))
                self.assertEqual(mode_tirage(self.database), mode)

    def test_anything_else_is_the_original_draw(self):
        for text in ("", "{", "null", "[]", '"parts"', "42", '{"mode": "Parts"}', '{"mode": ["parts"]}',
                     '{"mode": {"parts": 1}}', '{"mode": null}', '{"other": "parts"}'):
            with self.subTest(text=text):
                self.write_switch(text)
                self.assertEqual(mode_tirage(self.database), "actuel")

    def test_a_byte_order_mark_is_accepted(self):
        # Notepad and Windows PowerShell 5 save UTF-8 with a BOM; the switch must still work.
        (self.folder / FICHIER).write_bytes(b'\xef\xbb\xbf{"mode": "parts"}')
        self.assertEqual(mode_tirage(self.database), "parts")

    def test_unreadable_bytes_are_the_original_draw(self):
        (self.folder / FICHIER).write_bytes(b'{"mode": "\xff"}')
        self.assertEqual(mode_tirage(self.database), "actuel")

    def test_a_folder_in_place_of_the_file_is_the_original_draw(self):
        (self.folder / FICHIER).mkdir()
        self.assertEqual(mode_tirage(self.database), "actuel")

    def test_the_file_is_read_again_at_each_draw(self):
        self.write_switch('{"mode": "pouce"}')
        self.assertEqual(mode_tirage(self.database), "pouce")
        self.write_switch('{"mode": "actuel"}')
        self.assertEqual(mode_tirage(self.database), "actuel")
        (self.folder / FICHIER).unlink()
        self.assertEqual(mode_tirage(self.database), "actuel")

    def test_equal_shares(self):
        self.assertFalse(parts_egales("actuel"))
        self.assertTrue(parts_egales("parts"))
        self.assertTrue(parts_egales("pouce"))
        self.assertFalse(parts_egales("unknown"))


class Draw(unittest.TestCase):
    @staticmethod
    def scripted(*values):
        values = list(values)
        calls = []

        def randbelow(bound):
            calls.append(bound)
            return values.pop(0)
        return randbelow, calls

    def test_empty_pool_is_refused(self):
        for mode in ("actuel", "parts", "pouce"):
            with self.subTest(mode=mode), self.assertRaises(ValueError):
                choisir([], {}, mode, lambda bound: 0)

    def test_one_draw_outside_pouce(self):
        for mode in ("actuel", "parts"):
            with self.subTest(mode=mode):
                randbelow, calls = self.scripted(2)
                self.assertEqual(choisir([5, 6, 7], {5: "1", 6: "2", 7: "3"}, mode, randbelow), 7)
                self.assertEqual(calls, [3])

    def test_pouce_keeps_the_older_of_two(self):
        plages = {5: "30", 6: "20", 7: "10"}
        for first, second, expected in ((0, 2, 7), (2, 0, 7), (1, 0, 6), (0, 0, 5)):
            with self.subTest(first=first, second=second):
                randbelow, calls = self.scripted(first, second)
                self.assertEqual(choisir([5, 6, 7], plages, "pouce", randbelow), expected)
                self.assertEqual(calls, [3, 3])

    def test_pouce_compares_range_numbers_not_text(self):
        # As text "9" > "10"; as numbers range 9 is the older one.
        randbelow, _ = self.scripted(0, 1)
        self.assertEqual(choisir([0, 1], {0: "10", 1: "9"}, "pouce", randbelow), 1)

    def test_every_candidate_can_be_drawn(self):
        candidats = [11, 12, 13, 14]
        plages = {ordinal: str(ordinal) for ordinal in candidats}
        for index, ordinal in enumerate(candidats):
            randbelow, _ = self.scripted(index)
            self.assertEqual(choisir(candidats, plages, "parts", randbelow), ordinal)


class Journal(Folder):
    def lines(self, name=JOURNAL):
        return [json.loads(line) for line in (self.folder / name).read_text(encoding="utf-8").splitlines()]

    def test_one_line_per_ticket(self):
        noter(self.database, "pouce", [3, 1, 2], {1: "7", 2: "12", 3: "9"}, 2, "miner-a")
        noter(self.database, "parts", [1], {1: "7"}, 1, 42)
        first, second = self.lines()
        self.assertEqual({key: first[key] for key in ("mode", "mineur", "plage", "pool")},
                         {"mode": "pouce", "mineur": "miner-a", "plage": 12, "pool": [7, 9, 12]})
        self.assertIsInstance(first["t"], int)
        self.assertEqual(second["mineur"], "42")

    def test_the_journal_rolls_over_and_keeps_one_old_file(self):
        original = tirage_mode.JOURNAL_MAX
        tirage_mode.JOURNAL_MAX = 100
        self.addCleanup(setattr, tirage_mode, "JOURNAL_MAX", original)
        for index in range(6):
            noter(self.database, "parts", [1], {1: str(index)}, 1, "m")
        current, old = self.lines(), self.lines(JOURNAL + ".1")
        self.assertTrue(current and old)
        self.assertEqual([line["plage"] for line in old + current][-len(current):], [line["plage"] for line in current])
        self.assertEqual(current[-1]["plage"], 5)
        self.assertEqual(sorted(path.name for path in self.folder.iterdir()), [JOURNAL, JOURNAL + ".1"])

    def test_a_bad_entry_only_prints_a_line(self):
        for candidats, plages, choisi in (([1], {}, 1), ([1], {1: "x"}, 1), ([1], {1: None}, 1)):
            with self.subTest(plages=plages):
                printed = io.StringIO()
                with contextlib.redirect_stderr(printed):
                    noter(self.database, "parts", candidats, plages, choisi, "m")
                self.assertIn("work-draw.log : ligne non ecrite", printed.getvalue())
        self.assertFalse((self.folder / JOURNAL).exists())

    def test_an_unwritable_place_only_prints_a_line(self):
        (self.folder / JOURNAL).mkdir()
        printed = io.StringIO()
        with contextlib.redirect_stderr(printed):
            noter(self.database, "parts", [1], {1: "3"}, 1, "m")
        self.assertIn("ligne non ecrite", printed.getvalue())

    def test_a_missing_folder_only_prints_a_line(self):
        printed = io.StringIO()
        with contextlib.redirect_stderr(printed):
            noter(self.folder / "absent" / "issuer.sqlite", "parts", [1], {1: "3"}, 1, "m")
        self.assertIn("ligne non ecrite", printed.getvalue())


if __name__ == "__main__":
    unittest.main(verbosity=1)
