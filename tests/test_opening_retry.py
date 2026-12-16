"""D06.5. Retry a missed SQLite write without polling the owner or receiving a second opening."""
from contextlib import closing
from pathlib import Path
import sqlite3
import tempfile
import unittest
from unittest.mock import patch

import test_opening_place as f
from light_gateway import CoreObservationError


class OpeningRetry(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.path = Path(tmp.name) / "receiver.sqlite"
        self.node = f.Fixture(self.path)
        self.addCleanup(self.node.service.stop)
        self.node.service.challenger.sign = f.stand_in
        pos, path = f.ReportBatch([f.TICKET, f.WINNER], True).path_for(f.TICKET.request)
        self.opening = f.signed_opening(f.TICKET, (f.BLOCK, pos, tuple(path)))

    def owner_request(self):
        o = self.opening
        return dict(report=f.report_wire(o.report), beacon=o.beacon, nonce=o.nonce,
                    acknowledgement=o.acknowledgement, opening=o.opening, place=f.place_wire(o.place))

    def miss_write(self, local=False):
        service, o = self.node.service, self.opening
        with closing(sqlite3.connect(self.path)) as writer:
            writer.execute("BEGIN IMMEDIATE")
            if local:
                body = self.owner_request()
                self.assertEqual(service.miner_open(f.OWNER, body), dict(request=o.subject, opened=True))
            else:
                kind = f.OpeningKind(service)
                data = kind.encode(f.CHAIN, o)
                self.assertIs(kind.verify(data), True)
                kind.deliver(data)
            self.assertEqual(service.openings[o.subject][0], o)
            self.assertEqual(self.node.rows(), 0)
            writer.rollback()

    def restart(self):
        self.node.service.stop()
        fresh = f.Fixture(self.path)
        self.addCleanup(fresh.service.stop)
        self.assertFalse(fresh.service.openings)
        self.assertFalse(fresh.service.receipt_pieces)
        self.assertEqual(fresh.rows("batches"), 0)
        return fresh

    def check_recovery(self):
        # No relay or owner call until a fresh service has opened the same database.
        self.node.service.step()
        fresh = self.restart()
        self.assertEqual(fresh.work()["open"], [dict(request=f.TICKET.request, beacon=f.BEACON,
                                                     place=f.place_wire(self.opening.place))])
        self.assertEqual(fresh.rows(), 1)

    def test_idle_service_recovers_received_opening(self):
        self.miss_write()
        self.check_recovery()

    def test_idle_service_recovers_local_opening(self):
        self.miss_write(local=True)
        self.check_recovery()

    def test_owner_can_leave_before_first_step_even_with_another_writer(self):
        self.miss_write(local=True)
        fresh = self.restart()
        with closing(sqlite3.connect(self.path)) as writer:
            writer.execute("BEGIN IMMEDIATE")
            fresh.service.step()
            writer.rollback()
        fresh.service.step()  # Same head. No owner call, no new block.
        subject = self.opening.subject
        self.assertEqual(fresh.service.openings[subject][0], self.opening)
        self.assertEqual(fresh.rows(), 1)
        other = f.Fixture(self.path)
        self.addCleanup(other.service.stop)
        other.service.step()
        self.assertEqual(other.service.openings[subject][0], self.opening)
        self.assertEqual(other.rows(), 1)

    def test_no_ack_when_main_store_busy_and_fallback_cannot_write(self):
        connect = sqlite3.connect
        attempted = []

        def only_primary(path, *args, **kwargs):
            if Path(path) != self.path:
                attempted.append(path)
                raise sqlite3.OperationalError("disk unavailable")
            return connect(path, *args, **kwargs)

        service = self.node.service
        with closing(connect(self.path)) as writer, patch.object(sqlite3, "connect", only_primary):
            writer.execute("BEGIN IMMEDIATE")
            with self.assertRaises(CoreObservationError):
                service.miner_open(f.OWNER, self.owner_request())
            self.assertTrue(attempted)
            self.assertFalse(service.openings)
        self.assertTrue(service.miner_open(f.OWNER, self.owner_request())["opened"])

    def test_interruption_after_main_commit_replays_once(self):
        self.miss_write(local=True)
        service = self.node.service
        # Simulate termination just before deletion from the pending inbox.
        with service._lock:
            service._save_opening(*service.openings[self.opening.subject])
        fresh = self.restart()
        fresh.service.step()
        fresh.service.step()
        self.assertEqual(fresh.rows(), 1)
        self.assertEqual(fresh.service.openings[self.opening.subject][0], self.opening)
        with closing(sqlite3.connect(self.path)) as db:
            self.assertEqual(db.execute("SELECT COUNT(*) FROM open_audit_openings").fetchone()[0], 1)
        with closing(sqlite3.connect(fresh.service._opening_inbox)) as db:
            self.assertEqual(db.execute("SELECT COUNT(*) FROM pending").fetchone()[0], 0)

    def test_pending_delivery_rechecks_branch_before_recovering_place(self):
        self.miss_write(local=True)
        fresh = self.restart()
        fresh.chain[16] = "55"*32
        fresh.chain[18] = "66"*32
        fresh.service.step()
        self.assertEqual(fresh.rows(), 0)
        fresh.chain[16] = f.BLOCK
        fresh.chain[18] = f.TIP
        fresh.service.step()
        self.assertEqual(fresh.service.openings[self.opening.subject][0], self.opening)
        self.assertEqual(fresh.rows(), 1)

    def test_return_of_original_carrier_retries_without_miner_query(self):
        self.miss_write()
        self.node.chain[16] = "55"*32
        self.node.chain[18] = "66"*32
        self.node.service.step()
        self.assertEqual(self.node.rows(), 0)
        reads = self.node.calls.count("getblockheader")
        self.node.service.step()
        self.assertEqual(self.node.calls.count("getblockheader"), reads)
        self.node.chain[16] = f.BLOCK
        self.node.chain[18] = f.TIP
        self.check_recovery()

    def test_replaced_block_is_not_written_on_retry(self):
        self.miss_write()
        self.node.chain[16] = "55"*32
        self.node.chain[18] = "66"*32
        self.node.service.step()
        self.assertEqual(self.node.rows(), 0)
        self.assertEqual(self.restart().work()["open"], [])


if __name__ == "__main__":
    unittest.main()
