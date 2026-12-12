import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
for folder in ("src/engine/gold", "src/engine/runtime_host", "src/engine/cpu_auditor/shared_service", "src/protocol"):
    sys.path.insert(0, str(ROOT / folder))

from light_ticket_cycle import _proof_error


class GoldProofError(unittest.TestCase):
    """12 Dec 2026 (Robert): a Gold whose proof was not built left no reason anywhere."""

    def test_the_reason_is_one_short_printable_line(self):
        text = _proof_error(RuntimeError("Exact gap proof\nwas not\tproduced " + "x" * 400 + "\x07"))
        self.assertTrue(text.startswith("Exact gap proof was not produced "))
        self.assertLessEqual(len(text), 240)
        self.assertTrue(text.isprintable())

    def test_a_home_folder_never_shows_the_user_name(self):
        for raw, kept in ((r"C:\Users\robert\AppData\Local\PGN\x.exe failed", r"C:\Users\~\AppData"),
                          ("/home/robert/pgn/builder exited 1", "/home/~/pgn/builder"),
                          ("c:/users/Robert Smith/pgn", "c:/users/~")):
            with self.subTest(raw=raw):
                text = _proof_error(RuntimeError(raw))
                self.assertNotIn("robert", text.lower().replace("~", ""))
                self.assertIn(kept, text)

    def test_an_empty_error_still_names_its_kind(self):
        self.assertEqual(_proof_error(RuntimeError()), "RuntimeError")


if __name__ == "__main__":
    unittest.main()
