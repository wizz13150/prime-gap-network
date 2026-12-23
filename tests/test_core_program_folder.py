"""The Core keeps one program folder for good (Alex, 21 Dec 2026: Windows Firewall asks once per installation).

Same rule as stableCoreProgramPlace in src/wallet/stable_core_program.h, seen from the updater."""

from pathlib import Path
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "tools"), str(ROOT / "src/update")]

from horizon_cohort_lifecycle import NativeCohortLifecycle

OLD, NEW = "1" * 64, "2" * 64
place = NativeCohortLifecycle.fixed_core_place


def program(runtime):
    (runtime / "program/Core").mkdir(parents=True)
    (runtime / "program/Core/core-template.json").write_text("{}")


class CoreProgramFolder(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)

    def test_a_chain_reset_keeps_the_first_program_folder(self):
        program(self.root / OLD)
        self.assertEqual(place(self.root / NEW), self.root / OLD)
        (self.root / NEW).mkdir()  # the new chain's data exist, not its program
        self.assertEqual(place(self.root / NEW), self.root / OLD)

    def test_a_chain_that_has_its_own_program_keeps_it(self):
        program(self.root / OLD)
        program(self.root / NEW)
        self.assertEqual(place(self.root / NEW), self.root / NEW)

    def test_a_first_installation_uses_its_own_folder(self):
        self.assertEqual(place(self.root / NEW), self.root / NEW)
        self.assertEqual(place(self.root / "missing" / NEW), self.root / "missing" / NEW)

    def test_a_folder_that_is_not_a_chain_is_never_taken(self):
        program(self.root / "backup")
        self.assertEqual(place(self.root / NEW), self.root / NEW)
        program(self.root / OLD)
        self.assertEqual(place(self.root / "wallet"), self.root / "wallet")


if __name__ == "__main__":
    unittest.main()
