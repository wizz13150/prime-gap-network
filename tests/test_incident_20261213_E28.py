"""Simulated competing owner and host exit. No hardware diagnosis is implied."""
from pathlib import Path
import sqlite3
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / sub) for sub in ('src/engine/gold', 'src/engine/runtime_host', 'src/protocol')]
from compact_receipt_queue import CompactReceiptQueue
from pgn_session import SessionControllerBusy, SessionControllerLock


class E28(unittest.TestCase):
    def test_measurement_must_yield_to_active_session_and_preserve_pending_receipt(self):
        req, block, genesis = 'a' * 64, 'b' * 64, 'c' * 64
        entry = req + '11' * 100
        scope = dict(genesis=genesis, head_hash=block)

        def rpc(method, args):
            self.assertEqual((method, args), ('getpgncompactreceipts', [block, 'script', '01']))
            return dict(scope, entries=[dict(request_id=req, entry=entry)])

        gateway = SimpleNamespace(genesis=genesis, _ready_head=lambda head, task: scope,
                                  rpc=SimpleNamespace(call=rpc))
        db_uri = 'file:incident-e28?mode=memory&cache=shared'
        connect = sqlite3.connect
        keeper = connect(db_uri, uri=True)
        self.addCleanup(keeper.close)
        with tempfile.TemporaryDirectory() as data, patch.object(
                sqlite3, 'connect', side_effect=lambda name: connect(name, uri=True)):
            folder = Path(data)
            active = SessionControllerLock(folder)
            self.addCleanup(active.release)
            try:
                queue = CompactReceiptQueue(gateway, db_uri)
                self.assertEqual(queue.stage(dict(head_hash=block, receipt='01'))['staged'], [req])
                # Simulated measurement uses the real session lock, no subprocess.
                with self.assertRaises(SessionControllerBusy):
                    SessionControllerLock(folder)
            finally:
                active.release()
            restored = SessionControllerLock(folder)
            try:
                reopened = CompactReceiptQueue(gateway, db_uri)
                self.assertEqual(reopened._collect(block), {req: bytes.fromhex(entry)})
                with self.assertRaises(SessionControllerBusy):
                    SessionControllerLock(folder)
            finally:
                restored.release()
