"""Calculated work must enter publication recovery before any next GPU job."""
from pathlib import Path
from types import SimpleNamespace
import json
import sys
import tempfile
import threading
import unittest
from unittest.mock import Mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "src/engine/runtime_host"), str(ROOT / "src/protocol")]
from horizon_mining_flow import MiningFlow
from horizon_ticket_archive import SCHEMA


class Promoted(Exception):
    pass


class LanesStarted(Exception):
    """The flow reached the start of its preparation, publication and audit lanes."""


class CompletedRecoveryTests(unittest.TestCase):
    def check(self, saved, completed):
        """A completed session is recovered into publication before any search; a paused one is resumed.

        Today's flow keeps the recovered report aside (recovered_report) so that the
        publication and audit lanes start even when the outbox is full; the report lane
        queues it, and no search may start on the GPU until it has.
        """
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            work = dict(ticket="1" * 64, request_id="2" * 64,
                        start="150000000000000000000", length="200000000000000",
                        target_numerator=32, target_denominator=1)
            following = dict(work, ticket="3" * 64)
            folder = root / "tickets" / work["ticket"]
            folder.mkdir(parents=True)
            (folder / "session.json").write_text(json.dumps(saved))
            source = Mock()
            report = {"retained": "exact calculated result"}
            source.run_ticket.return_value = report
            worker = SimpleNamespace(root=root, network_lock=threading.RLock(), quitting=threading.Event(),
                                     running=threading.Event(), rpc=Mock(), release_device=Mock(),
                                     assign=Mock(return_value=work), source=source,
                                     args=SimpleNamespace(piece_limit=16 * 10**12))
            flow = MiningFlow.__new__(MiningFlow)
            flow.worker = worker
            flow.allocator = Mock()
            flow.allocator.assign.return_value = following
            flow.outbox = Mock()
            flow.outbox.capacity_available.return_value = True
            # This regression exercises pre-cycle legacy sessions. Supply the
            # current constructor contract while leaving recovery assertions intact.
            flow.cycles = Mock()
            flow.cycles.contains.return_value = False
            flow.view_sequence = 0
            flow.finalizer = None
            flow.recovered_report = None
            flow.reassignments = Mock()
            flow.reassignments.next_work.return_value = None
            flow.prefetch = Mock()
            flow.prefetch.start.side_effect = LanesStarted
            # What run() shuts down on its way out.
            flow.gpu, flow.changed = Mock(), threading.Event()
            flow.report_thread = flow.owner_report_thread = flow.finalize_thread = None
            flow.audit_threads = []
            flow.promote = Mock(side_effect=Promoted)
            with self.assertRaises(LanesStarted if completed else Promoted):
                flow.run()
            worker.assign.assert_called_once_with(recover_only=True)
            flow.allocator.assign.assert_not_called()
            search = SimpleNamespace(context={"role": "search"})
            if completed:
                source.run_ticket.assert_called_once_with(flow.job(work), worker.args.piece_limit)
                flow.promote.assert_not_called()
                self.assertEqual(flow.recovered_report, (work, report))
                # No search may start on the GPU before the calculated work enters publication.
                self.assertFalse(flow.may_start_work(search))
                flow.outbox.put.assert_not_called()
                self.assertTrue(flow.drain_recovered_report())
                flow.outbox.put.assert_called_once_with(work, report)
                self.assertIsNone(flow.recovered_report)
                self.assertFalse(flow.drain_recovered_report())
                flow.outbox.put.assert_called_once()
            else:
                source.run_ticket.assert_not_called()
                flow.outbox.put.assert_not_called()
                self.assertIsNone(flow.recovered_report)
                flow.promote.assert_called_once_with(work, 0)

    def test_full_outbox_keeps_the_recovered_report_and_still_blocks_search(self):
        flow = MiningFlow.__new__(MiningFlow)
        flow.finalizer = None
        flow.outbox = Mock()
        flow.outbox.capacity_available.return_value = False
        flow.recovered_report = ({"request_id": "2" * 64}, {"retained": "exact calculated result"})
        self.assertFalse(flow.drain_recovered_report())
        flow.outbox.put.assert_not_called()
        self.assertIsNotNone(flow.recovered_report)
        self.assertFalse(flow.may_start_work(SimpleNamespace(context={"role": "search"})))

    def test_original_completed_session(self):
        self.check({"state": "COMPLETE"}, True)

    def test_compact_completed_session(self):
        self.check({"schema": SCHEMA}, True)

    def test_paused_work_is_not_claimed_complete(self):
        self.check({"state": "PAUSED"}, False)


if __name__ == "__main__":
    unittest.main()
