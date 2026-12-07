"""Search progress is made durable every few seconds, not at every worker line (SSD wear, Dejan 7 Dec).

Real SessionStore, journal and index; no worker or GPU.
"""
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT/'src/engine/runtime_host'), str(ROOT/'src/protocol')]
import pgn_session as session
from pgn_native_contract import fields


class ProgressCoalescingTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.folder = Path(self.tmp.name)/'session'
        first = 1 << 66
        self.first = first
        self.config = dict(start=str(first), end=str(first+10000), bins=1, report_top=10, **fields(first, first+10000))
        self.store = session.SessionStore.create(self.folder, self.config, {'uuid': 'NO-DEVICE-QA'})
        self.addCleanup(lambda: self.store.close())
        self.clock = 1000.0
        patcher = patch.object(session.time, 'monotonic', lambda: self.clock)
        patcher.start()
        self.addCleanup(patcher.stop)

    def events(self):
        return [json.loads(line) for line in self.store.journal.read_bytes().splitlines()]

    def kinds(self):
        return [event['type'] for event in self.events()]

    def reopen(self):
        self.store.close()
        self.store = session.SessionStore.load(self.folder)
        return self.store

    def test_default_keeps_every_point_durable(self):
        before = len(self.events())
        for n in range(1, 6):
            self.assertTrue(self.store.accepted_progress(n*10, n))
        self.assertEqual(self.kinds()[before:], ['progress']*5)
        self.assertEqual(self.reopen().meta['positions'], 50)

    def test_twelve_points_a_second_write_one_point_per_interval(self):
        self.store.progress_coalesce_seconds = 5.0
        before = len(self.events())
        size = self.store.journal.stat().st_size
        durable = 0
        for n in range(1, 12*60+1):  # one minute of worker lines
            self.clock += 1/12
            durable += self.store.accepted_progress(n*10, n)
            self.assertEqual(self.store.meta['positions'], n*10)  # memory always has the latest point
        self.assertLessEqual(durable, 13)
        self.assertGreaterEqual(durable, 11)
        self.assertEqual(len(self.events())-before, durable)
        self.assertLess(self.store.journal.stat().st_size-size, 2000)

    def test_held_point_reaches_the_journal_before_any_other_event(self):
        self.store.progress_coalesce_seconds = 5.0
        self.assertTrue(self.store.accepted_progress(10, 1))
        self.clock += 0.1
        self.assertFalse(self.store.accepted_progress(20, 2))
        self.clock += 0.1
        self.assertFalse(self.store.accepted_progress(30, 3))
        before = len(self.events())
        self.assertTrue(self.store.record_gap(self.first+1, self.first+1+self.store.original_floor, 'Native_verified'))
        tail = self.events()[before:]
        self.assertEqual([event['type'] for event in tail], ['progress', 'gap'])
        self.assertEqual((tail[0]['positions'], tail[0]['tests']), (30, 3))
        self.assertEqual([event['sequence'] for event in self.events()], list(range(1, len(self.events())+1)))

    def test_save_and_close_of_a_ticket_write_the_held_point(self):
        self.store.progress_coalesce_seconds = 5.0
        self.store.accepted_progress(10, 1)
        self.clock += 0.1
        self.assertFalse(self.store.accepted_progress(40, 4))
        self.store.closed('PAUSED', 1.0, 0.0)
        self.assertEqual(self.kinds()[-2:], ['progress', 'state'])
        reopened = self.reopen()
        self.assertEqual((reopened.meta['positions'], reopened.meta['tests'], reopened.meta['state']), (40, 4, 'PAUSED'))

    def test_crash_resumes_from_the_last_durable_point(self):
        self.store.progress_coalesce_seconds = 5.0
        self.store.accepted_progress(10, 1)
        self.clock += 0.1
        self.assertFalse(self.store.accepted_progress(20, 2))
        # The process dies here: nothing flushes the held point.
        self.store._pending_progress = None
        reopened = self.reopen()
        self.assertEqual((reopened.meta['positions'], reopened.meta['tests']), (10, 1))
        self.assertTrue(reopened.accepted_progress(20, 2))  # the worker searches that stretch again

    def test_progress_still_cannot_retreat_while_a_point_is_held(self):
        self.store.progress_coalesce_seconds = 5.0
        self.store.accepted_progress(10, 1)
        self.clock += 0.1
        self.store.accepted_progress(30, 3)
        with self.assertRaises(ValueError):
            self.store.accepted_progress(20, 2)
        self.clock += 5
        self.assertTrue(self.store.accepted_progress(31, 3))
        self.assertEqual(self.reopen().meta['positions'], 31)

    def test_display_snapshot_can_skip_the_forced_write(self):
        target = self.folder/'engine-status.json'
        with patch.object(session.os, 'fsync') as forced:
            session.atomic_bytes(target, b'{"a":1}\n', durable=False)
            self.assertEqual(forced.call_count, 0)
            session.atomic_bytes(target, b'{"a":2}\n')
            self.assertGreaterEqual(forced.call_count, 1)
        self.assertEqual(target.read_bytes(), b'{"a":2}\n')
        self.assertEqual([p.name for p in self.folder.iterdir() if '.pending-' in p.name], [])


if __name__ == '__main__':
    unittest.main()
