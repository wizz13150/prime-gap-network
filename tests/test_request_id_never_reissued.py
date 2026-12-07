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
    def test_unpublishable_report_never_stops_the_gpu(self):
        limit = cycle.MAX_PENDING_REPORTS + 2
        with tempfile.TemporaryDirectory() as folder:
            work = mock.Mock(genesis=keeps.GENESIS)
            miner = keeps.MiningLoop.prepare(None, folder, work)
            rounds, attempts, done, stop = [], [], Event(), Event()

            def publish(anchor, number, assignment, root, announce):
                attempts.append(number)
                if number == 0:  # refused for ever, and no time passes: only setting it aside frees the GPU
                    raise client.WorkConnectionError("Work service returned HTTP 400")
                if number == limit - 1:
                    done.set()

            def compute(assignment, run_job, *ignored):
                rounds.append(assignment["number"])
                return assignment, "root"

            work.observe_planned_work = lambda anchor, script, number, **ignored: (
                keeps.HEAD, {"ticket": f"{number:x}" * 64, "number": number})
            work.status = lambda: {"ready": True, "ticket_plan": {"anchor": keeps.ANCHOR}, "head_hash": keeps.HEAD}
            miner.compute_planned = compute
            miner._planned_report_path = lambda ticket: mock.Mock(is_file=lambda: True)
            failures = []

            def run():
                try:
                    miner.stream_planned(keeps.ANCHOR, 0, None, lambda: done.is_set() or stop.is_set(),
                                         publish_report=publish, follow_gold_plan=True, round_limit=limit)
                except Exception as caught:  # noqa: BLE001
                    failures.append(caught)

            with mock.patch.object(cycle, "monotonic", keeps.Clock()), mock.patch.object(cycle, "uniform", lambda a, b: 0.01):
                miner_thread = Thread(target=run, daemon=True)
                miner_thread.start()
                miner_thread.join(20)
                stopped = miner_thread.is_alive()
                stop.set()
                miner_thread.join(20)
            self.assertFalse(stopped, f"the GPU stopped after rounds {rounds}")
            self.assertEqual(failures, [])
            self.assertEqual(rounds, list(range(limit)))
            self.assertEqual(miner.messages.count(cycle.REPORT_SET_ASIDE), 1, miner.messages)
            cursor = json.loads((Path(miner.outbox.root) / "planned-work-cursor.json").read_bytes())
            self.assertEqual(cursor["round"], limit)

    def test_slow_report_is_not_set_aside(self):
        failure, rounds, attempts, cursor, messages = keeps.MiningLoop.publish(
            keeps.MiningLoop(), client.WorkConnectionError("Work service returned HTTP 400"), forgive_after=3)
        self.assertIsNone(failure)
        self.assertEqual(cursor, 2)
        self.assertNotIn(cycle.REPORT_SET_ASIDE, messages)


if __name__ == "__main__":
    unittest.main(verbosity=1)
