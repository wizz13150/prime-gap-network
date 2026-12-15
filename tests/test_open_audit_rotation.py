"""Offline queue checks using the real handoff and a local dialogue double."""
from pathlib import Path
from types import SimpleNamespace
import sys
import unittest
from unittest.mock import patch

sys.dont_write_bytecode = True
SOURCE = Path(__file__).resolve().parent.parent
sys.path[:0] = [str(SOURCE / "src/engine/gold"), str(SOURCE / "src/engine/runtime_host"), str(SOURCE / "src/protocol")]
from compact_audit_worker import CompactAuditHandoff, WorkServiceUnavailable  # noqa: E402


CHAIN = "61589578f155ffb8dd337592e76a11519a726e7154845296afd6a4e18180b37c"


def key(index):
    return f"{index:064x}"


def record(index, ticket="active"):
    report = SimpleNamespace(request=key(index), range_number=index, chain=CHAIN, owner="owner",
                             count_root="c", scientific_root="s", assigned_ticket=ticket, round_index=0)
    return SimpleNamespace(is_file=lambda: True), {"early_proof": True}, report


class Queue(unittest.TestCase):
    def setUp(self):
        cycle = SimpleNamespace(client=SimpleNamespace(genesis=CHAIN), script="owner", _report_state_lock=None)
        self.worker = CompactAuditHandoff(cycle, None, None, lambda *args: None)
        self.worker._active = lambda: iter(self.active)
        self.archive = None
        self.worker._archive_candidate = lambda head: self.archive
        self.response = {}
        self.worker._open_audit_exchange = self.exchange

    def exchange(self, head, action, body):
        self.assertEqual(action, "work")
        page = [(r["range"], r["ticket"]) for r in body["reports"]]
        self.assertLessEqual(len(page), 8)
        self.assertEqual(len({n for n, _ in page}), len(page))
        self.pages.append(page)
        if isinstance(self.response, Exception):
            raise self.response
        return self.response

    def turn(self):
        self.pages = []
        self.assertEqual(self.worker.open_audit_round("head"), ())
        self.assertTrue(self.pages)
        self.sent = self.pages[0]  # The first exchange alone rotates and hands out jobs.
        self.assertLessEqual(len(self.worker._open_asked), 4096)
        self.assertLessEqual(len(self.worker._open_marks), 4096)
        return [n for n, _ in self.sent]


class Rotation(Queue):
    def test_only_first_jobs_even_if_a_later_page_loses_the_head(self):
        self.active = [record(i) for i in range(25)]
        opening = SimpleNamespace(report=SimpleNamespace(chain=CHAIN, owner="other"))
        first = dict(answer=[dict(opening="first", work={"slot": 1})])
        later = dict(answer=[dict(opening="later", work={"slot": 2})])
        for moved in (False, True):
            with self.subTest(moved=moved):
                replies = [first, later, WorkServiceUnavailable("head changed")] if moved else [first, later, {}, {}]
                with patch.object(self.worker, "_open_audit_exchange", side_effect=replies) as exchange, \
                        patch("compact_audit_worker.OpenGoldAuditOpening.from_wire", return_value=opening) as decode:
                    jobs = self.worker.open_audit_round("head")
                self.assertEqual([job.work for job in jobs], [{"slot": 1}])
                decode.assert_called_once_with("first")
                self.assertEqual(exchange.call_count, len(replies))
                self.assertTrue(all(call.args[:2] == ("head", "work") for call in exchange.call_args_list))
                self.assertEqual(self.worker._round_reached, not moved)

    def test_waiting_overflow(self):
        self.active = [record(i) for i in range(4105)]
        # Reconstruct the cache just after 512 full batches without 512 directory walks.
        self.worker._open_asked.update((key(i), i//8 + 1) for i in range(4096))
        self.assertEqual(self.turn(), list(range(4096, 4104)))
        self.assertEqual(self.turn(), [4104, *range(7)])
        self.assertEqual(self.turn(), list(range(7, 15)))
        self.assertEqual(len(self.worker._open_asked), 4096)

    @patch("compact_audit_worker.monotonic", return_value=10.0)
    def test_independent_ties(self, clock):
        self.active = [record(i) for i in reversed(range(24))]
        for i in range(19, 24):
            self.worker._mark_open(key(i), "opened")
        self.worker._open_asked.update((key(i), 10.0) for i in range(24))
        for t in range(8):
            self.assertEqual(self.turn(), [(7*t+j) % 19 for j in range(7)] + [19+t % 5])

    def test_oldest_first_and_only_eligible(self):
        self.active = [record(i) for i in range(13)]
        self.active[0][1].pop("early_proof")
        self.active[1][2].assigned_ticket = None
        self.worker._open_asked.update((key(i), 13-i) for i in range(13))
        self.assertEqual(self.turn(), list(range(12, 4, -1)))
        self.worker._mark_open(key(12), "opened")
        self.assertEqual(self.turn()[:3], [4, 3, 2])

    def test_retry_and_independent_openings(self):
        self.active = [record(i) for i in range(16)]
        self.response = WorkServiceUnavailable("head changed")
        self.assertEqual(self.turn(), list(range(8)))
        self.assertFalse(self.worker._open_asked)
        self.response = dict(challenger="c", open=[dict(request=key(i), beacon="b") for i in (0, 1)])

        def open_one(head, state, report, beacon, challenger):
            if report.request == key(0):
                raise ValueError("refused")
        self.worker._open_own_gold = open_one
        self.assertEqual(self.turn(), list(range(8)))
        self.assertNotIn(key(0), self.worker._open_marks)
        self.assertEqual(self.worker._open_marks[key(1)], "opened")
        self.response = {}
        self.assertEqual(self.turn(), [*range(8, 15), 1])
        self.assertIn(0, self.turn())


if hasattr(CompactAuditHandoff, "_archive_candidate"):
    class ArchiveRotation(Queue):
        def test_archive_does_not_refresh_reissued_active_copy(self):
            self.active = [record(i) for i in range(16)]
            self.archive = record(15, "archive")
            self.worker._mark_open(key(15), "settled")
            self.turn()
            self.assertIn((15, "archive"), self.sent)
            self.turn()
            self.turn()
            self.assertIn((15, "active"), self.sent)

        def test_archived_and_opened_keep_their_places(self):
            self.active = [record(i) for i in range(18)]
            self.archive = record(50, "archive")
            for i in (16, 17):
                self.worker._mark_open(key(i), "opened")
            self.assertEqual(self.turn(), [*range(6), 16, 50])
            self.assertEqual(self.turn(), [*range(6, 12), 17, 50])
            self.assertEqual(self.turn()[:4], list(range(12, 16)))
            self.assertEqual(self.sent[-1], (50, "archive"))
            self.assertNotIn(key(50), self.worker._open_asked)

        def test_displaced_copy_is_next_on_a_tie(self):
            # 4130 active files plus 10 archives give 64 directory pauses
            # and one end-of-scan pause. Seven scans consume 4130 active
            # places. Advancing past a hidden #0 would repeat the same clash.
            self.active = [record(i) for i in range(4130)]
            self.worker._open_asked.update((key(i), i) for i in range(34, 4130))
            self.archive = record(0, "archive")
            self.turn()
            self.assertIn((0, "archive"), self.sent)
            self.archive = record(5000, "archive")
            self.turn()
            self.assertIn((0, "active"), self.sent)
            self.assertIn((5000, "archive"), self.sent)

        def test_displaced_active_proof_and_place_are_used_in_the_same_round(self):
            self.active = [record(0)]
            self.archive = record(0, "archive")
            self.archive[2].count_root = "old"
            place = {"block": "block", "position": 0, "path": []}

            def work(head, action, body):
                self.exchange(head, action, body)
                if body["reports"][0]["count_root"] == "old":
                    return {}
                return dict(challenger="c", open=[dict(request=key(0), beacon="b", place=place)])

            self.worker._open_audit_exchange = work
            with patch.object(self.worker, "_open_own_gold") as offered:
                self.turn()
            self.assertEqual(self.pages, [[(0, "archive")], [(0, "active")]])
            offered.assert_called_once_with("head", self.active[0][1], self.active[0][2], "b", "c", place=place)
            self.assertNotIn(key(0), self.worker._open_asked)

        def test_same_id_both_copies_make_progress(self):
            self.active = [record(0)]
            self.archive = record(0, "archive")
            for version in ("archive", "active", "archive", "active"):
                self.turn()
                self.assertEqual(self.sent, [(0, version)])

        @patch("compact_audit_worker.monotonic", return_value=10.0)
        def test_collision_does_not_stop_the_other_queue(self, clock):
            self.active = [record(i) for i in range(20)]
            self.worker._open_asked.update((key(i), 10.0) for i in range(20))
            for i in range(15, 20):
                self.worker._mark_open(key(i), "opened")
            self.archive = record(0, "archive")
            self.turn()
            self.assertIn((15, "active"), self.sent)
            self.archive = record(50, "archive")
            self.turn()
            self.assertIn((0, "active"), self.sent)
            self.assertIn((16, "active"), self.sent)
            self.archive = record(17, "archive")
            self.turn()
            self.assertIn((17, "archive"), self.sent)
            self.archive = record(50, "archive")
            self.turn()
            self.assertIn((17, "active"), self.sent)

        def use_scanner(self, records):
            del self.worker._archive_candidate
            self.worker.cycle.outbox = SimpleNamespace(root=None)
            self.worker._archives = lambda root: iter(records)

        def test_every_archived_version_is_sent_in_order(self):
            for size in (1, 7, 17, 65):
                with self.subTest(active=size):
                    self.setUp()
                    self.active = [record(i) for i in range(size)]
                    versions = [(i, f"old-{j}") for i in range(size) for j in range(4)]
                    self.use_scanner([record(i, version) for i, version in versions])
                    sent = []
                    for _ in range(2*len(versions) + 1):
                        self.turn()
                        sent.extend(self.sent)
                    self.assertEqual([entry for entry in sent if entry[1] != "active"], versions)
                    self.assertEqual({i for i, ticket in sent if ticket == "active"}, set(range(size)))

        def test_deferred_archive_survives_failed_exchange(self):
            self.active = [record(0)]
            self.use_scanner([record(0, version) for version in ("A", "B", "C")])
            self.turn()
            self.assertEqual(self.sent, [(0, "A")])
            self.turn()
            self.assertEqual(self.sent, [(0, "active")])
            self.response = WorkServiceUnavailable("head changed")
            self.turn()
            self.assertEqual(self.sent, [(0, "B")])
            self.response = {}
            delivered = []
            for _ in range(4):
                self.turn()
                delivered.extend(v for _, v in self.sent if v != "active")
            self.assertEqual(delivered, ["B", "C"])


if __name__ == "__main__":
    unittest.main()
