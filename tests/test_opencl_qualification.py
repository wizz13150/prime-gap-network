"""GPU-free checks of the common OpenCL and Turing qualification."""

from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
from threading import Event, Thread
import unittest


ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / path) for path in ("src/engine/runtime_host", "src/engine/gold", "src/protocol")]

import horizon_gpu_qualification as gpu
from pgn_session import SessionControllerBusy


OPENCL_UUID = "OPENCL-UUID-00000001-0000-0000-0000-000000000001"
OPENCL_PCI = "OPENCL-PCI-0000:03:00.0"
CUDA_UUID = "GPU-00000007-0000-0000-0000-000000000007"


class ReferenceRunner:
    def __init__(self):
        self.now = 0.0
        self.calls = []

    def clock(self):
        return self.now

    def __call__(self, start, length, gap, timeout):
        self.calls.append((start, length, gap, timeout))
        expected = next(rows for first, width, rows in gpu.FIXTURES if first == start and width == length)
        self.now += 20 if length == 8192 else 1
        # CUDA's append order need not match canonical result order.
        return self.output(length, reversed(expected))

    @staticmethod
    def output(length, rows):
        lines = ["[native] arbitrary setup lines"]
        for lower, gap in rows:
            lines.append(f"[phase0-gpu] GAP merit=21.5 gap={gap} lower={lower} upper={lower + gap} verified=1")
        count = len(lines) - 1
        lines.extend((
            f"[pgn-counters] time_ns=100 positions={length} gaps={count} tests=100 "
            f"batches=1 processed_gaps={count} emitted_gaps={count}",
            f"[phase0-gpu] gaps reported={count} verification_failures=0 records_new=0",
            "[phase0-gpu] --- end ---",
        ))
        return ("\n".join(lines) + "\n").encode("ascii")


class QualificationTests(unittest.TestCase):
    def setUp(self):
        scratch = TemporaryDirectory(prefix="opencl_qualification_", dir=ROOT / "tests")
        self.addCleanup(scratch.cleanup)
        self.folder = Path(scratch.name)
        self.runner = ReferenceRunner()

    def qualify(self, *, card=OPENCL_UUID, driver="demo-1", image="a1" * 32, profile=64, run=None):
        return gpu.qualify(self.folder, card, driver, image, profile, run or self.runner, clock=self.runner.clock)

    def test_reference_order_and_rate_cache_are_shared_across_card_families(self):
        for card in (OPENCL_UUID, OPENCL_PCI, CUDA_UUID):
            self.runner.calls.clear()
            result = self.qualify(card=card)
            self.assertEqual([(a, b, c) for a, b, c, _ in self.runner.calls],
                             [(start, length, 976) for start, length, _ in gpu.FIXTURES])
            self.assertEqual(result.sample_positions, 322_122_547_200)
            self.assertEqual(result.sample_seconds, 4)
            self.assertEqual(self.qualify(card=card, image="A1" * 32), result)
            self.assertEqual(len(self.runner.calls), len(gpu.FIXTURES))

    def test_each_identity_change_requires_new_measurements(self):
        self.qualify()
        for change in (dict(card=OPENCL_PCI), dict(driver="demo-2"),
                       dict(image="b2" * 32), dict(profile=32)):
            self.qualify(**change)
        self.assertEqual(len(self.runner.calls), 5 * len(gpu.FIXTURES))

    def test_pci_identity_cannot_use_an_index_or_a_sanitized_alias(self):
        for card in ("0", "OPENCL-PCI-0000-03-00-0", "OPENCL-PCI-0000:03:20.0", "OPENCL-UUID-card"):
            with self.subTest(card=card), self.assertRaisesRegex(gpu.QualificationError, "exact card identity"):
                self.qualify(card=card)
        self.assertEqual(self.runner.calls, [])

    def test_one_owner_measures_a_given_cache_identity(self):
        entered, release = Event(), Event()
        results, errors = [], []

        def delayed(*args):
            entered.set()
            if not release.wait(5):
                raise InterruptedError("test release timed out")
            return self.runner(*args)

        def owner():
            try:
                results.append(self.qualify(run=delayed))
            except Exception as error:
                errors.append(error)

        thread = Thread(target=owner)
        thread.start()
        try:
            self.assertTrue(entered.wait(5))
            with self.assertRaises(SessionControllerBusy):
                self.qualify()
        finally:
            release.set()
            thread.join(5)
        self.assertFalse(thread.is_alive())
        self.assertEqual(errors, [])
        self.assertEqual(results, [self.qualify()])
        self.assertEqual(len(self.runner.calls), len(gpu.FIXTURES))

    def test_missing_extra_replaced_or_duplicate_gaps_are_refused(self):
        _, _, original = gpu.FIXTURES[0]
        lower, gap = original[0]
        choices = (original[:-1], (*original, (lower + 20, gap)),
                   (original[0], original[0]), ((lower + 2, gap), original[1]))
        for index, changed in enumerate(choices):
            def wrong(start, length, gap_min, timeout):
                self.runner.now += 1
                return self.runner.output(length, changed)

            with self.subTest(changed=changed), self.assertRaisesRegex(gpu.QualificationError, "3090 reference"):
                self.qualify(driver=f"wrong-{index}", run=wrong)
            with self.assertRaisesRegex(gpu.QualificationError, "3090 reference"):
                self.qualify(driver=f"wrong-{index}", run=wrong)

    def test_progress_receipt_must_be_complete_and_match_counts(self):
        for index, (old, new, diagnostic) in enumerate((
            (b"processed_gaps=2", b"processed_gaps=1", "progress counters"),
            (b"positions=32212254720", b"positions=32212254719", "did not complete"),
            (b"tests=100", b"tests=0", "did not complete"),
            (b"[phase0-gpu] --- end ---", b"", "did not complete"),
        )):
            def corrupt(*args):
                return self.runner(*args).replace(old, new)

            with self.subTest(old=old), self.assertRaisesRegex(gpu.QualificationError, diagnostic):
                self.qualify(driver=f"partial-{index}", run=corrupt)

    def test_driver_error_and_timeout_are_retained(self):
        calls = []

        def broken(*args):
            calls.append(args)
            raise RuntimeError("CL_OUT_OF_RESOURCES")

        for _ in range(2):
            with self.assertRaisesRegex(gpu.QualificationError, "CL_OUT_OF_RESOURCES"):
                self.qualify(run=broken)
        self.assertEqual(len(calls), 1)

        def timed_out(start, length, gap, timeout):
            self.assertEqual(timeout, 120)
            raise subprocess.TimeoutExpired("fixture", timeout)

        with self.assertRaisesRegex(gpu.QualificationError, "120 seconds"):
            self.qualify(driver="timed-out", run=timed_out)

    def test_interruption_can_retry_and_corrupt_results_never_admit(self):
        def stopped(*args):
            raise InterruptedError("paused")

        with self.assertRaises(InterruptedError):
            self.qualify(run=stopped)
        self.qualify()
        receipt, = self.folder.glob("*/result.json")
        receipt.write_bytes(receipt.read_bytes().replace(b'"sample_seconds":4.0', b'"sample_seconds":0.0'))
        with self.assertRaisesRegex(gpu.QualificationError, "cache is damaged"):
            self.qualify()
        self.assertEqual(len(self.runner.calls), len(gpu.FIXTURES))

    def test_deadline_uses_ticket_positions_and_exact_elapsed_seconds(self):
        result = self.qualify()
        self.assertAlmostEqual(result.ticket_seconds(), 3104.408582051595)
        result.require_deadline(3600)
        with self.assertRaisesRegex(gpu.QualificationError, r"measured 4\.000 s.*3[01]\d\d\.\d s.*1800\.0 s"):
            result.require_deadline(1800)
        with self.assertRaisesRegex(gpu.QualificationError, "deadline in seconds"):
            result.require_deadline(float("nan"))
        result.require_deadline(600, positions=40_000_000_000_000)


if __name__ == "__main__":
    unittest.main()
