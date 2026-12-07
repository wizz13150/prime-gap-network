"""A GPU out-of-memory failure of the worker is recognised by its message, not by a CUDA source line.

The engine host compared the worker's last line with "PGN CUDA out of memory line1178", the line
of search_worker.cu that allocates the bitmaps. Any edit above that line would have turned the
recoverable failure (retry with a lower profile) into an ordinary worker failure.
"""
import hashlib
from pathlib import Path
import sys
import tempfile
from threading import Event
from types import SimpleNamespace
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "src/engine/runtime_host"), str(ROOT / "src/protocol")]

import horizon_engine_host as host  # noqa: E402
import pgn_output_spool  # noqa: E402


class Marker(unittest.TestCase):
    def test_any_source_line_and_line_ending(self):
        for output in (b"PGN CUDA out of memory line1178\n", b"PGN CUDA out of memory line1190\r\n",
                       b"loading\nPGN CUDA out of memory line7\n", b"PGN CUDA out of memory\n",
                       b"PGN CUDA out of memory (bitmap allocation)\n"):
            with self.subTest(output=output):
                self.assertTrue(host.reports_gpu_out_of_memory(output))

    def test_other_failures_are_not_out_of_memory(self):
        for output in (b"PGN CUDA an illegal memory access was encountered line1300\n",
                       b"PGN CUDA out of memory line1178\nlater line\n", b"PGN CUDA out of memoryless\n",
                       b"Memory ledger disagrees with source allocation sizes; no job launched\n", b"", b"\n"):
            with self.subTest(output=output):
                self.assertFalse(host.reports_gpu_out_of_memory(output))


class ClosedDispatch(unittest.TestCase):
    """verified_bitmap_oom on a closed, failed Windows dispatch whose output spool ends with `last_line`."""

    def verified(self, last_line):
        output = b"PGN worker starting\n" + last_line + b"\n"
        with tempfile.TemporaryDirectory() as folder:
            segment = Path(folder) / "segment"
            segment.write_bytes(output)
            token, image = "t" * 64, "i" * 64
            spool = dict(base_offset=0, end_offset=len(output),
                         segments=[dict(start=0, end=len(output), bytes=len(output),
                                        sha256=hashlib.sha256(output).hexdigest())])
            owner = SimpleNamespace(root=Path(folder), token=token, image_sha256=image, poll=lambda: 2,
                                    _done_result=dict(schema="PGN_OWNER_OUTPUT_V2", token=token, image_sha256=image,
                                                      closed=True, started=True, orphan=False, error=None, exit=2,
                                                      output_job=None, output_spool=spool))
            finished = Event()
            finished.set()
            job = SimpleNamespace(committed=True, resumed=True, stream_finished=finished, output_closed=Event(),
                                  result=lambda: {"exit": 2}, manager=SimpleNamespace(owner=owner),
                                  sequence=3, nonce="n", args=["worker", "--k", 64])
            binding = dict(sequence=3, nonce="n", command=["worker", "--k", "64"], output_start=0)
            with mock.patch.object(pgn_output_spool, "bound_job_context", lambda root, token: {"binding": binding}), \
                    mock.patch.object(pgn_output_spool, "verified_segments", lambda root, spool, token: [segment]):
                return host.verified_bitmap_oom(job)

    def test_out_of_memory_after_an_edit_of_the_worker_source(self):
        self.assertTrue(self.verified(b"PGN CUDA out of memory line1178"))
        self.assertTrue(self.verified(b"PGN CUDA out of memory line1203"))

    def test_other_cuda_error_is_an_ordinary_failure(self):
        self.assertFalse(self.verified(b"PGN CUDA an illegal memory access was encountered line1178"))


if __name__ == "__main__":
    unittest.main(verbosity=2)
