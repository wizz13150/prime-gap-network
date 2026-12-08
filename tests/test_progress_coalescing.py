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
        self.store.recovery_rewind(30, 3)
        tail = self.events()[before:]
        self.assertEqual([event['type'] for event in tail], ['progress', 'rewind'])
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

    def gap(self, k):
        lower = self.first+1+7*k
        return lower, lower+self.store.original_floor

    @classmethod
    def without_sequences(cls, value):
        """The projection names each find by its journal sequence; fewer progress events shift those numbers only."""
        if isinstance(value, dict):
            return {key: cls.without_sequences(item) for key, item in value.items()}
        if isinstance(value, list):
            if len(value) == 3 and isinstance(value[1], str) and isinstance(value[2], int):
                return value[:2]
            return [cls.without_sequences(item) for item in value]
        return value

    def minute_of_search(self, store):
        """Twelve worker lines a second for a minute, one find a second; returns the index transactions used."""
        transactions = []
        many, one = store.gaps.apply_many, store.gaps.apply
        store.gaps.apply_many = lambda records: (transactions.append(len(tuple(records))), many(records))[1]
        for n in range(1, 12*60+1):
            self.clock += 1/12
            if n % 12 == 0:
                self.assertTrue(store.record_gap(*self.gap(n//12), 'Native_verified'))
            store.accepted_progress(n*10, n)
        store.closed('PAUSED', 60.0, 0.0)
        store.gaps.apply_many, store.gaps.apply = many, one
        return transactions

    def test_finds_are_committed_with_the_progress_point(self):
        self.store.progress_coalesce_seconds = 5.0
        before = len(self.events())
        transactions = self.minute_of_search(self.store)
        tail = self.events()[before:]
        self.assertEqual(sum(event['type'] == 'gap' for event in tail), 60)
        self.assertLessEqual(len(transactions), 2*13+2)  # each flush, then its metadata save
        self.assertEqual([event['sequence'] for event in self.events()], list(range(1, len(self.events())+1)))
        # A find is never behind a later progress point of another batch: within a batch, finds come first.
        kinds = ''.join('g' if event['type'] == 'gap' else 'p' if event['type'] == 'progress' else '.' for event in tail)
        self.assertNotIn('pg' * 2, kinds)
        reopened = self.reopen()
        self.assertEqual(len(reopened.gaps), 60)
        self.assertEqual(reopened.gaps[self.gap(60)[0]], self.gap(60)[1])
        self.assertEqual(reopened.meta['positions'], 7200)

    def test_grouped_writing_gives_the_same_ticket_as_writing_every_line(self):
        other = Path(self.tmp.name)/'reference'
        reference = session.SessionStore.create(other, self.config, {'uuid': 'NO-DEVICE-QA'})
        self.addCleanup(lambda: reference.close())
        self.minute_of_search(reference)
        self.clock = 1000.0
        self.store.progress_coalesce_seconds = 5.0
        self.minute_of_search(self.store)
        self.assertLess(len(self.events()), 100)
        self.assertEqual(dict(self.store.gaps.items()), dict(reference.gaps.items()))
        self.assertEqual(self.without_sequences(self.store.gaps.projection.value),
                         self.without_sequences(reference.gaps.projection.value))
        self.assertEqual({k: self.store.meta[k] for k in ('positions', 'tests', 'state')},
                         {k: reference.meta[k] for k in ('positions', 'tests', 'state')})
        grouped = self.reopen()
        self.assertEqual(dict(grouped.gaps.items()), dict(reference.gaps.items()))
        self.assertEqual(self.without_sequences(grouped.gaps.projection.value),
                         self.without_sequences(reference.gaps.projection.value))

    def test_a_held_find_is_known_before_it_is_written(self):
        self.store.progress_coalesce_seconds = 5.0
        self.store.accepted_progress(10, 1)
        self.clock += 0.1
        before = len(self.events())
        lower, upper = self.gap(1)
        self.assertTrue(self.store.record_gap(lower, upper, 'Native_verified'))
        self.assertEqual(len(self.events()), before)  # held, not written yet
        self.assertFalse(self.store.record_gap(lower, upper, 'Native_verified'))
        with self.assertRaises(ValueError):
            self.store.record_gap(lower, upper+2, 'Native_verified')
        self.store.closed('PAUSED', 1.0, 0.0)
        self.assertEqual(self.kinds()[before:], ['gap', 'state'])
        self.assertEqual(self.reopen().gaps[lower], upper)

    def test_crash_loses_held_finds_and_their_progress_together(self):
        self.store.progress_coalesce_seconds = 5.0
        self.store.accepted_progress(10, 1)
        self.clock += 0.1
        self.assertTrue(self.store.record_gap(*self.gap(1), 'Native_verified'))
        self.assertFalse(self.store.accepted_progress(20, 2))
        # The process dies here: nothing flushes what is held.
        self.store._pending_progress, self.store._held_gaps = None, {}
        reopened = self.reopen()
        self.assertEqual((reopened.meta['positions'], len(reopened.gaps)), (10, 0))
        reopened.progress_coalesce_seconds = 5.0
        self.assertTrue(reopened.record_gap(*self.gap(1), 'Native_verified'))  # found again on the way
        reopened.accepted_progress(20, 2)
        reopened.closed('PAUSED', 1.0, 0.0)
        self.assertEqual((self.reopen().meta['positions'], len(self.store.gaps)), (20, 1))

    def test_a_refused_write_keeps_what_is_held_for_the_next_one(self):
        self.store.progress_coalesce_seconds = 5.0
        self.store.accepted_progress(10, 1)
        self.clock += 0.1
        self.assertTrue(self.store.record_gap(*self.gap(1), 'Native_verified'))
        self.assertFalse(self.store.accepted_progress(20, 2))
        with patch.object(self.store.gaps, 'reserve_write', side_effect=RuntimeError('index busy')):
            with self.assertRaises(RuntimeError):
                self.store.flush_progress()
        self.assertTrue(self.store.flush_progress())
        self.assertEqual(self.kinds()[-2:], ['gap', 'progress'])
        self.assertEqual((self.reopen().meta['positions'], len(self.store.gaps)), (20, 1))


    def test_held_finds_are_shown_live_before_they_are_written(self):
        """The display lists a held find at once, in order, and only below the accepted point."""
        self.store.progress_coalesce_seconds = 5.0
        self.store.accepted_progress(10, 1)
        self.clock += 0.1
        near, far = self.gap(1), self.gap(5)
        before = len(self.events())
        self.assertTrue(self.store.record_gap(*near, 'Native_verified'))
        self.assertTrue(self.store.record_gap(*far, 'Native_verified'))
        self.assertEqual(len(self.events()), before)  # still held
        self.assertEqual(self.store.held_finds(), [near])  # the far one is past the accepted point
        self.clock += 0.1
        self.assertFalse(self.store.accepted_progress(40, 2))
        self.assertEqual(self.store.held_finds(), [near, far])
        self.store.closed('PAUSED', 1.0, 0.0)
        self.assertEqual(self.store.held_finds(), [])  # written: the index shows them now

    def test_accepted_progress_and_held_finds_belong_to_the_coordinator(self):
        import threading
        errors = []
        def other_thread():
            for call in (lambda: self.store.accepted_progress(10, 1), self.store.held_finds):
                try:
                    call()
                except RuntimeError as error:
                    errors.append(str(error))
        thread = threading.Thread(target=other_thread)
        thread.start()
        thread.join()
        self.assertEqual(len(errors), 2)

if __name__ == '__main__':
    unittest.main()
