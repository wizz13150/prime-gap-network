"""Exercise the Turing qualification verdict using inert receipts and GPU doubles."""

import contextlib
import io
import json
from pathlib import Path
import subprocess
import sys
import unittest
from unittest.mock import Mock, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from qualification.turing import verifier_justesse as check


CARD = "GPU-75000000-0000-0000-0000-000000000075"
CASES = [("ticket", 100, 30, 2)]


def receipt(role):
    major, minor = check.ARCHITECTURES[role]
    return {"schema": check.SCHEMA, "role": role, "platform": "windows",
            "image_sha256": check.PUBLISHED["windows"] if role == "reference" else "12" * 32,
            "device": {"cc_major": major, "cc_minor": minor, "uuid": CARD},
            "profile": 64 if role == "reference" else 16,
            "results": [{"case": list(CASES[0]), "gaps": [[101, 105, 4], [113, 127, 14]]}]}


class QualificationVerdict(unittest.TestCase):
    def verdict(self, candidate, *options):
        reference = receipt("reference")
        texts = {"old.json": json.dumps(reference), "new.json": json.dumps(candidate)}
        with patch.object(check, "CASES", CASES), patch.object(Path, "read_text", autospec=True,
                side_effect=lambda path, **kwargs: texts[path.name]), patch.object(
                check.subprocess, "run", side_effect=AssertionError("offline comparison started a process")), \
                contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
            return check.main(["compare", "old.json", "new.json", *options])

    def test_exact_results_pass(self):
        self.assertEqual(self.verdict(receipt("candidate")), 0)

    def test_test_sm86_comparison_has_a_distinct_role(self):
        test = receipt("test-sm86")
        self.assertEqual(self.verdict(test, "--candidate-role", "test-sm86"), 0)
        self.assertEqual(self.verdict(test), 1)

    def test_missing_and_moved_gaps_fail(self):
        for gaps in ([[101, 105, 4]], [[101, 105, 4], [115, 129, 14]]):
            with self.subTest(gaps=gaps):
                candidate = receipt("candidate")
                candidate["results"][0]["gaps"] = gaps
                self.assertEqual(self.verdict(candidate), 1)

    def test_incomplete_capture_fails(self):
        candidate = receipt("candidate")
        candidate["results"] = []
        self.assertEqual(self.verdict(candidate), 1)

    def test_older_gpu_or_ampere_capture_is_ineligible(self):
        for major, minor in ((6, 1), (7, 0), (8, 6)):
            with self.subTest(capability=(major, minor)):
                candidate = receipt("candidate")
                candidate["device"].update(cc_major=major, cc_minor=minor)
                self.assertEqual(self.verdict(candidate), 1)

    def test_capture_uses_native_cubin_and_pins_uuid(self):
        attrs = receipt("candidate")
        gpu_info = json.dumps({"devices": [attrs["device"]]})
        plan = json.dumps({"build_arch": 75, "profile_k": 16, "fits": True})
        worker = Mock(name="worker")
        worker.name = "prime-gap-worker-sm75-k16" + (".exe" if check.os.name == "nt" else "")
        output = Mock(name="output", spec=Path)
        output.__truediv__ = Mock(return_value=output)
        result = {"ecarts": [[101, 105, 4]], "tests": 2, "secondes": 1}
        with patch.multiple(check, CASES=CASES, empreinte=Mock(return_value=attrs["image_sha256"]),
                            mineurs_en_marche=Mock(return_value=[]), occupation=Mock(return_value=0),
                            question=Mock(side_effect=[gpu_info, plan, ""]), calculer=Mock(return_value=result)), \
                patch.object(check.subprocess, "run", return_value=subprocess.CompletedProcess([], 0, stdout="")), \
                contextlib.redirect_stdout(io.StringIO()):
            check.capture("candidate", worker, CARD, output)
            env = check.calculer.call_args.args[2]
            self.assertEqual(env["CUDA_VISIBLE_DEVICES"], CARD)
            self.assertEqual(env["CUDA_DISABLE_PTX_JIT"], "1")
            self.assertNotIn("CUDA_FORCE_PTX_JIT", env)
            output.write_text.assert_called_once()


if __name__ == "__main__":
    unittest.main()
