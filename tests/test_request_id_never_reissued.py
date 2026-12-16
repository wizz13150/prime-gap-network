"""A known request id is never issued again, and a report that cannot be published never stops the GPU.

7 December 2026: the chain was rebuilt on the same genesis, so the lease epoch and its ranges stayed the
same. At 22:07 WIZZ gave out again request be2b01bc..., reported at 09:42 and published before the rebuild.
Its new report could not be published, four reports filled the queue and the GPU stopped from 22:16 to 22:40.

Run against another copy of the engine: PGN_GOLD_SOURCE=<folder> python test_request_id_never_reissued.py
"""
import json
from pathlib import Path
import sys
import tempfile
from threading import Event, Thread
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_light_miner_keeps_going as keeps  # noqa: E402
import test_unreported_ticket_hour as hour  # noqa: E402

cycle, client = keeps.cycle, keeps.client


class KnownRequestId(hour.IssuerBase):
    """The pooled draw of the issuer over a one-range window, once the ticket's hour is over."""

    def expire(self):
        self.at(hour.HOUR)
        self.assertEqual(self.rows("SELECT count(*) FROM expired_gold_reports"), [(1,)])

    def assert_never_reissued(self):
        with self.assertRaises(hour._NoEpochRanges):
            self.draw(hour.OTHER, 9)
        self.assertEqual(self.lease()[:3], (hour.OWNER, -78, hour.PROOF), "the known request id was given out again")
        self.assertEqual(self.rows("SELECT replacement_proof FROM expired_gold_reports"), [(None,)])

    def test_unreported_ticket_still_goes_back_to_the_pool(self):
        self.expire()
        self.assertEqual(self.draw(hour.OTHER, 9), (77, hour.NEW))

    def test_request_published_on_an_older_chain_is_never_reissued(self):
        self.expire()
        self.write("""CREATE TABLE IF NOT EXISTS genesis_gold_publications (
            genesis TEXT NOT NULL, request_id TEXT NOT NULL, parent TEXT NOT NULL, root TEXT NOT NULL)""")
        self.write("INSERT INTO genesis_gold_publications (genesis,request_id,parent,root) VALUES (?,?,?,?)",
                   (hour.GENESIS, hour.REQUEST, "9" * 64, "8" * 64))
        self.assert_never_reissued()

    def test_request_in_an_old_gold_batch_is_never_reissued(self):
        self.expire()
        self.write("""CREATE TABLE IF NOT EXISTS compact_gold_batch_members (
            genesis TEXT NOT NULL, parent TEXT NOT NULL, winner TEXT NOT NULL, request_id TEXT NOT NULL,
            position INTEGER, path TEXT, signature TEXT)""")
        self.write("""INSERT INTO compact_gold_batch_members (genesis,parent,winner,request_id,position,path,signature)
                      VALUES (?,?,?,?,0,'[]','s')""", (hour.GENESIS, "9" * 64, hour.REQUEST, hour.REQUEST))
        self.assert_never_reissued()

    def test_given_back_report_without_publication_still_goes_back(self):
        # Alex's rule (test_report_without_audit): a report without audit goes back to the pool at its hour.
        self.expire()
        self.write("""UPDATE expired_gold_reports SET evidence=json_set(evidence,'$.submitted',json(?))""",
                   (json.dumps([hour.GENESIS, hour.REQUEST]),))
        self.assertEqual(self.draw(hour.OTHER, 9), (77, hour.NEW))


class ReportSetAside(unittest.TestCase):
    LIMIT = cycle.MAX_PENDING_REPORTS + 2
    HOUR_E = 1000.0 + 3600  # keeps.Clock starts at 1000; the issuer gives the ticket its whole hour

    def mine(self, first_report, finished):
        """Mine LIMIT rounds; round 0's report meets first_report. Returns rounds, messages, cursor, stopped."""
        with tempfile.TemporaryDirectory() as folder:
            clock = keeps.Clock()
            work = mock.Mock(genesis=keeps.GENESIS)
            miner = keeps.MiningLoop.prepare(None, folder, work)
            rounds, published, stop = [], set(), Event()

            def publish(anchor, number, assignment, root, announce):
                if number == 0:
                    first_report(miner.messages, clock, assignment)
                published.add(number)

            def compute(assignment, run_job, *ignored):
                rounds.append(assignment["number"])
                return assignment, "root"

            work.observe_planned_work = lambda anchor, script, number, **ignored: (
                keeps.HEAD, {"ticket": f"{number:x}" * 64, "number": number, "gold": number == 0,
                             "ticket_hour_left": 3600})
            work.status = lambda: {"ready": True, "ticket_plan": {"anchor": keeps.ANCHOR}, "head_hash": keeps.HEAD}
            miner.compute_planned = compute
            miner._planned_report_path = lambda ticket: mock.Mock(is_file=lambda: True)
            failures = []

            def stopping():
                return stop.is_set() or (self.LIMIT - 1 in published and finished(miner.messages, published))

            def run():
                try:
                    miner.stream_planned(keeps.ANCHOR, 0, None, stopping, publish_report=publish,
                                         follow_gold_plan=True, round_limit=self.LIMIT)
                except Exception as caught:  # noqa: BLE001
                    failures.append(caught)

            with mock.patch.object(cycle, "monotonic", clock), mock.patch.object(cycle, "uniform", lambda a, b: 0.01):
                miner_thread = Thread(target=run, daemon=True)
                miner_thread.start()
                miner_thread.join(30)
                stopped = miner_thread.is_alive()
                # A report set aside outlives the stream of its plan: give it time to reach its state.
                for _ in range(200):
                    if finished(miner.messages, published):
                        break
                    Event().wait(0.05)
                stop.set()
                miner_thread.join(30)
            self.assertEqual(failures, [])
            cursor = json.loads((Path(miner.outbox.root) / "planned-work-cursor.json").read_bytes())["round"]
            return rounds, list(miner.messages), cursor, stopped, published

    def test_unpublishable_report_never_stops_the_gpu(self):
        def refused(messages, clock, work):  # refused for ever, and no time passes
            raise client.WorkConnectionError("Work service returned HTTP 400")

        rounds, messages, cursor, stopped, _ = self.mine(refused, lambda messages, published: True)
        self.assertFalse(stopped, f"the GPU stopped after rounds {rounds}")
        self.assertEqual((rounds, cursor), (list(range(self.LIMIT)), self.LIMIT))
        self.assertEqual(messages.count(cycle.REPORT_SET_ASIDE), 1, messages)
        self.assertNotIn(cycle.REPORT_FILED, messages, "a report was filed before its hour E")

    def test_gold_report_set_aside_is_published_before_its_hour(self):
        published_at = []

        def late(messages, clock, work):
            self.assertTrue(work["gold"])
            if cycle.REPORT_SET_ASIDE not in messages:
                raise client.WorkServiceUnavailable("issuer stopped")
            clock.forward(1800)  # half an hour after the report: still before E
            published_at.append(clock.now)

        rounds, messages, cursor, stopped, published = self.mine(
            late, lambda messages, published: 0 in published)
        self.assertFalse(stopped, messages)
        self.assertEqual((rounds, cursor), (list(range(self.LIMIT)), self.LIMIT))
        self.assertEqual(published, set(range(self.LIMIT)), "the Gold report was lost")
        self.assertEqual(len(published_at), 1)
        self.assertLess(published_at[0], self.HOUR_E)
        self.assertEqual([m for m in messages if m in (cycle.REPORT_SET_ASIDE, cycle.REPORT_PUBLISHED_LATE,
                                                      cycle.REPORT_FILED)],
                         [cycle.REPORT_SET_ASIDE, cycle.REPORT_PUBLISHED_LATE], "one line per change of state")

    def test_report_set_aside_is_filed_only_after_its_hour(self):
        def refused(messages, clock, work):
            if cycle.REPORT_SET_ASIDE in messages:
                self.assertNotIn(cycle.REPORT_FILED, messages)
                clock.forward(1200)  # retried in the background until E, then filed
            raise client.WorkServiceUnavailable("issuer stopped")

        rounds, messages, cursor, stopped, published = self.mine(
            refused, lambda messages, published: cycle.REPORT_FILED in messages)
        self.assertFalse(stopped, messages)
        self.assertEqual(messages.count(cycle.REPORT_SET_ASIDE), 1, messages)
        self.assertEqual(messages.count(cycle.REPORT_FILED), 1, messages)
        self.assertNotIn(cycle.REPORT_PUBLISHED_LATE, messages)
        self.assertEqual(cursor, self.LIMIT)

    def test_expiry_behind_a_slow_cursor_does_not_file_the_same_aside_again(self):
        # The foreground queue and the background sender share the same clock.
        # Hold the first cursor write until the whole queued cohort reaches E.
        elapsed = Event()
        write = cycle.atomic_bytes
        calls = []

        def hold_cursor(path, data):
            if Path(path).name == "planned-work-cursor.json" and json.loads(data)["round"] == 1:
                self.assertTrue(elapsed.wait(5), "the background sender was not started")
            return write(path, data)

        def refused(messages, clock, work):
            if cycle.REPORT_SET_ASIDE in messages:
                calls.append(work["number"])
                clock.forward(3600)
                elapsed.set()
            raise client.WorkServiceUnavailable("issuer stopped")

        with mock.patch.object(cycle, "atomic_bytes", hold_cursor):
            rounds, messages, cursor, stopped, published = self.mine(
                refused, lambda messages, published: cycle.REPORT_FILED in messages)
        self.assertFalse(stopped, messages)
        self.assertEqual(rounds, list(range(self.LIMIT)))
        self.assertEqual(calls, [0])
        self.assertEqual(published, set(range(cycle.MAX_PENDING_REPORTS, self.LIMIT)))
        self.assertEqual(cursor, self.LIMIT)
        self.assertEqual(messages.count(cycle.REPORT_SET_ASIDE), 1)
        self.assertEqual(messages.count(cycle.REPORT_FILED), 1, messages)
        self.assertEqual(messages.count("A report could not be delivered. Mining continues with the next ticket."),
                         cycle.MAX_PENDING_REPORTS - 1, messages)
        self.assertNotIn(cycle.REPORT_PUBLISHED_LATE, messages)

    def test_plan_change_does_not_claim_that_the_hour_has_passed(self):
        changed = Event()

        def refused(messages, clock, work):
            if cycle.REPORT_SET_ASIDE in messages:
                changed.set()
                raise client.WorkPlanChanged("another plan")
            raise client.WorkServiceUnavailable("issuer stopped")

        rounds, messages, cursor, stopped, published = self.mine(
            refused, lambda messages, published: changed.is_set() and
            any("plan changed" in m or m == cycle.REPORT_FILED for m in messages))
        self.assertFalse(stopped, messages)
        self.assertEqual((rounds, cursor), (list(range(self.LIMIT)), self.LIMIT))
        self.assertEqual(published, set(range(1, self.LIMIT)))
        self.assertEqual(messages.count(cycle.REPORT_SET_ASIDE), 1, messages)
        self.assertNotIn(cycle.REPORT_FILED, messages)
        self.assertEqual(sum("plan changed" in m for m in messages), 1, messages)
        self.assertNotIn(cycle.REPORT_PUBLISHED_LATE, messages)

    def test_slow_report_is_not_set_aside(self):
        failure, rounds, attempts, cursor, messages = keeps.MiningLoop.publish(
            keeps.MiningLoop(), client.WorkConnectionError("Work service returned HTTP 400"), forgive_after=3)
        self.assertIsNone(failure)
        self.assertEqual(cursor, 2)
        self.assertNotIn(cycle.REPORT_SET_ASIDE, messages)


if __name__ == "__main__":
    unittest.main(verbosity=1)
