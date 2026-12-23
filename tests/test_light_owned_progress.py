"""What the light miner shows while it works: light_owned_progress.OwnedTicketProgress.

This module turns the engine's status files into the progress lines Horizon displays: the
ticket being searched, its audits, the best gaps so far. It must never stop mining and
never freeze: a damaged status file, a damaged result index or a failed early preparation
of the next ticket only costs a line of display. The audit "rails" saved on disk restore
the display after a restart and are refused when they do not match the ticket exactly.
(Code audit I13: the module had no direct test.)

Run against another copy of the engine: PGN_GOLD_SOURCE=<folder> python test_light_owned_progress.py
"""
from contextlib import closing
import json
import os
from pathlib import Path
import sqlite3
import sys
import tempfile
import threading
import time
import unittest

SOURCE = Path(os.environ.get("PGN_GOLD_SOURCE") or Path(__file__).resolve().parents[1] / "src/engine/gold")
sys.path[:0] = [str(SOURCE), str(SOURCE.parents[1] / "protocol"), str(SOURCE.parent / "runtime_host")]

from light_owned_progress import OwnedTicketProgress  # noqa: E402
from pgn_session import atomic_bytes  # noqa: E402

NATIVE = "0a" + "bc" * 31
REQUEST = "de" * 32
GENESIS = "f1" * 32
START, WIDTH = 2**66, 1_000_000


def read_object(path, maximum):
    with Path(path).open("rb") as stream:
        raw = stream.read(maximum + 1)
    if not 0 < len(raw) <= maximum:
        raise ValueError("size")
    value = json.loads(raw)
    if type(value) is not dict:
        raise ValueError("object")
    return value


def work(**changes):
    value = dict(ticket=NATIVE, request_id=REQUEST, start=str(START), length=str(WIDTH), range="41",
                 target_numerator="21", target_denominator="2", genesis=GENESIS)
    value.update(changes)
    return value


def audit_step(n, state="computed"):
    return dict(state=state, positions="500", audit_ref=dict(request="1" * 64, slot=n % 2, attempt=0,
                                                              audit_id=f"{n:02x}" * 32, ticket=NATIVE,
                                                              subject="1" * 64, seed="5a" * 32))


class Case(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.state = Path(tmp.name)
        self.lines = []
        self.lock = threading.Lock()
        self.progress = self.fresh()

    def fresh(self):
        def emit(message, **fields):
            with self.lock:
                self.lines.append((message, fields))
        return OwnedTicketProgress(self.state, read_object, emit)

    def messages(self):
        with self.lock:
            return [message for message, _ in self.lines]

    def ticket_folder(self, native=NATIVE):
        folder = self.state / "tickets" / native
        folder.mkdir(parents=True, exist_ok=True)
        return folder

    def write_status(self, folder, **packet):
        # Use the host's snapshot writer. Windows readers may briefly keep the
        # previous file open while the monitor and this producer run together.
        atomic_bytes(folder / "engine-status.json", (json.dumps(packet) + "\n").encode(), durable=False)

    def rails(self):
        return self.state / "completed-audit-rails.json"


class Announce(Case):
    def test_a_new_ticket_opens_its_frame(self):
        self.progress.announce("computing", work())
        message, fields = self.lines[-1]
        self.assertEqual((message, fields), ("Light Miner preparing the ticket", {}))
        frame = self.progress.frame
        self.assertEqual(frame["ticket_id"], bytes.fromhex(NATIVE)[::-1].hex())
        self.assertEqual((frame["start"], frame["end"], frame["positions_total"]),
                         (str(START), str(START + WIDTH), str(WIDTH)))
        self.assertEqual((frame["ticket_number"], frame["target_merit"], frame["request_id"]), ("42", 10.5, REQUEST))

    def test_odd_display_fields_are_left_out_not_guessed(self):
        self.progress.announce("computing", work(range="x", target_numerator="21", target_denominator="0"))
        self.assertNotIn("ticket_number", self.progress.frame)
        self.assertNotIn("target_merit", self.progress.frame)

    def test_a_computed_ticket_reports_its_engine_measurements(self):
        self.progress.announce("computing", work())
        self.write_status(self.ticket_folder(), ticket_id=NATIVE, phase="COMPUTED", positions=str(WIDTH),
                          tests="12345", speed_rate=8.5, average_rate=float("nan"), eta_rate=-1,
                          completed_search_timing=dict(schema="PGN_COMPLETE_SEARCH_TIMING_V1", ticket_id=NATIVE,
                                                       active_time_ns="270000000000"))
        self.progress.audit_steps = [audit_step(1)]
        self.progress.announce("computed", work(), root="ab" * 32)
        message, fields = self.lines[-1]
        self.assertEqual(message, "Light Miner ticket computed")
        self.assertEqual((fields["tests"], fields["speed_rate"]), ("12345", 8.5))
        self.assertNotIn("average_rate", fields)
        self.assertNotIn("eta_rate", fields)
        self.assertEqual(fields["completed_compute_time_ns"], "270000000000")
        self.assertEqual(fields["audit_service"]["cycle"]["audits"][0]["state"], "computed")
        # The next search cycle starts empty.
        self.assertEqual(self.progress.audit_steps, [])

    def test_a_status_file_of_another_ticket_is_ignored(self):
        self.progress.announce("computing", work())
        self.write_status(self.ticket_folder(), ticket_id="ff" * 32, phase="COMPUTED", positions=str(WIDTH), tests="9")
        self.progress.announce("staged", work(), root="ab" * 32)
        message, fields = self.lines[-1]
        self.assertEqual(message, "Light Miner report received by the full node")
        self.assertNotIn("tests", fields)

    def test_a_damaged_status_file_costs_only_the_measurements(self):
        self.progress.announce("computing", work())
        (self.ticket_folder() / "engine-status.json").write_bytes(b"{not json")
        self.progress.announce("computed", work(), root="ab" * 32)
        self.assertEqual(self.lines[-1][0], "Light Miner ticket computed")

    def test_a_replayed_report_carries_no_audit_service(self):
        self.progress.announce("computing", work())
        self.progress.announce("computed", work(report_replayed=True), root="ab" * 32)
        _, fields = self.lines[-1]
        self.assertTrue(fields["report_replayed"])
        self.assertNotIn("audit_service", fields)


class AuditService(Case):
    def test_shape_while_idle_and_while_auditing(self):
        idle = self.progress.audit_service(number="3", width="10")["cycle"]
        self.assertEqual([a["state"] for a in idle["audits"]], ["unavailable", "unavailable"])
        self.assertEqual((idle["active_index"], idle["active_audit_id"], idle["catch_up"]), (2, "", False))
        self.assertEqual(idle["physical_slots"], 2)  # audit 1 and audit 2 of a ticket, no catch-up segment
        self.progress.audit_steps = [audit_step(2), audit_step(1, "computing")]
        busy = self.progress.audit_service(active=1)["cycle"]
        self.assertFalse(busy["catch_up"])
        self.assertEqual(busy["active_audit_id"], "01" * 32)
        self.assertEqual((busy["extra_audit_ids"], busy["completed_extra_audit_ids"]), ([], []))

    def test_a_completed_step_is_checked_field_by_field(self):
        good = audit_step(1)
        self.assertEqual(OwnedTicketProgress.completed_audit_step(good)["audit_ref"]["audit_id"], "01" * 32)
        for bad in (None, dict(good, state="computing"), dict(good, audit_ref=None),
                    dict(good, audit_ref=dict(good["audit_ref"], slot=2)),
                    dict(good, audit_ref=dict(good["audit_ref"], slot=True)),
                    dict(good, audit_ref=dict(good["audit_ref"], attempt=-1)), dict(good, positions="0")):
            with self.subTest(bad=str(bad)[:60]):
                self.assertIsNone(OwnedTicketProgress.completed_audit_step(bad))
        for bad in (dict(good, positions="x"), dict(good, audit_ref=dict(good["audit_ref"], audit_id="zz"))):
            with self.subTest(bad=str(bad)[:60]), self.assertRaises((ValueError, TypeError)):
                OwnedTicketProgress.completed_audit_step(bad)


class Rails(Case):
    def test_completed_audits_survive_a_restart_of_the_same_ticket(self):
        self.progress.audit_steps = [audit_step(1), audit_step(2)]
        self.progress.announce("computing", work())
        saved = json.loads(self.rails().read_text(encoding="ascii"))
        self.assertEqual(saved["schema"], "PGN_COMPLETED_AUDIT_RAILS_V1")
        restarted = self.fresh()
        restarted.announce("computing", work())
        # each in the box of its slot: audit_step(2) is slot 0, audit_step(1) slot 1
        self.assertEqual([s["audit_ref"]["audit_id"] for s in restarted.audit_steps], ["02" * 32, "01" * 32])
        self.assertEqual(restarted.cycle_id, self.progress.cycle_id)

    def test_rails_of_another_ticket_or_tampered_rails_are_not_shown(self):
        self.progress.audit_steps = [audit_step(1)]
        self.progress.announce("computing", work())
        good = json.loads(self.rails().read_text(encoding="ascii"))
        tampered = {
            "other ticket": dict(good, scope=dict(good["scope"], start=str(START + 1))),
            "other testnet": dict(good, scope=dict(good["scope"], genesis="a0" * 32)),
            "other schema": dict(good, schema="X"),
            "same audit twice": dict(good, audits=[audit_step(1), audit_step(1)]),
            "four audits": dict(good, audits=[audit_step(n) for n in range(1, 5)]),
            "unfinished audit": dict(good, audits=[audit_step(1, "computing")]),
            "bad cycle": dict(good, cycle_id="nope"),
        }
        for name, packet in tampered.items():
            self.rails().write_text(json.dumps(packet), encoding="ascii")
            restarted = self.fresh()
            with self.subTest(name):
                restarted.announce("computing", work())
                self.assertEqual(restarted.audit_steps, [])
        for name, raw in {"not json": b"{", "too large": b" " * 5000, "a list": b"[]"}.items():
            self.rails().write_bytes(raw)
            restarted = self.fresh()
            with self.subTest(name):
                restarted.announce("computing", work())
                self.assertEqual(restarted.audit_steps, [])

    def test_an_unwritable_rail_cache_never_stops_mining(self):
        self.rails().mkdir()
        self.progress.audit_steps = [audit_step(1)]
        self.progress.announce("computing", work())
        self.assertEqual(self.lines[-1][0], "Light Miner preparing the ticket")
        self.assertTrue(self.rails().is_dir())

    def test_no_genesis_no_rails(self):
        self.progress.audit_steps = [audit_step(1)]
        self.progress.announce("computing", work(genesis=None))
        self.assertFalse(self.rails().exists())


class ResultRows(Case):
    def index(self, rows):
        folder = self.ticket_folder()
        with closing(sqlite3.connect(folder / "session-index.sqlite3")) as db, db:
            db.execute("CREATE TABLE gaps (seq INTEGER, lo, hi, gap, visible INTEGER, count_ok INTEGER)")
            db.executemany("INSERT INTO gaps VALUES (?,?,?,?,?,?)", rows)
        return folder

    @staticmethod
    def row(seq, lo, gap, visible=1, ok=1, hi=None):
        return (seq, lo.to_bytes(12, "big"), (lo + gap if hi is None else hi).to_bytes(12, "big"), gap, visible, ok)

    def test_best_and_recent_rows_inside_the_ticket(self):
        folder = self.index([self.row(1, START + 1, 100), self.row(2, START + 3, 300), self.row(3, START + 5, 200),
                             self.row(4, START - 1, 900), self.row(5, START + WIDTH + 1, 800),
                             self.row(6, START + 7, 990, visible=0), self.row(7, START + 9, 980, ok=0),
                             self.row(8, START + 11, 970, hi=START + 11 + 2)])
        rows = self.progress.result_rows(folder, START, START + WIDTH)
        self.assertEqual([r["gap"] for r in rows["best"]], [300, 200, 100])
        self.assertEqual([r["gap"] for r in rows["recent"]], [200, 300, 100])
        self.assertEqual(rows["best"][0]["lower_prime"], str(START + 3))

    def test_no_index_or_a_damaged_index_shows_nothing(self):
        self.assertIsNone(self.progress.result_rows(self.ticket_folder(), START, START + WIDTH))
        (self.ticket_folder() / "session-index.sqlite3").write_bytes(b"not a database" * 10)
        self.assertIsNone(self.progress.result_rows(self.ticket_folder(), START, START + WIDTH))

    def test_a_row_of_the_wrong_type_shows_nothing_instead_of_raising(self):
        folder = self.index([self.row(1, START + 1, 100), (2, 12345, 12645, 300, 1, 1)])
        self.assertIsNone(self.progress.result_rows(folder, START, START + WIDTH))


class LiveTicket(Case):
    def job(self):
        return dict(ticket_id=NATIVE, start=str(START), end=str(START + WIDTH))

    def drive(self, samples, *, prepare=None, check=None, audits=None, pause=0.35):
        folder = self.ticket_folder()
        self.progress.announce("computing", work())
        context = (self.progress.prepare_before_search_finishes(prepare, check, audits)
                   if prepare is not None else None)
        if context is not None:
            context.__enter__()
        try:
            with self.progress.monitor(self.job()):
                for positions, rate in samples:
                    time.sleep(0.05)
                    self.write_status(folder, type="progress", ticket_id=NATIVE, phase="SEARCHING", native_pid=4242,
                                      positions=str(positions), eta_rate=rate,
                                      sample_monotonic_ns=str(time.monotonic_ns()))
                    time.sleep(pause)
        finally:
            if context is not None:
                context.__exit__(None, None, None)

    def live(self):
        with self.lock:
            return [fields for message, fields in self.lines if message == "Light Miner calculating the ticket"]

    def test_samples_become_progress_lines(self):
        self.drive([(1000, 10.0), (2000, 10.0)])
        live = self.live()
        self.assertGreaterEqual(len(live), 2)
        self.assertEqual(live[-1]["positions"], "2000")
        self.assertEqual(live[-1]["ticket_number"], "42")

    def test_a_sample_that_goes_backwards_is_ignored(self):
        self.drive([(5000, 10.0), (3000, 10.0)])
        self.assertEqual({line["positions"] for line in self.live()}, {"5000"})

    def test_the_next_ticket_is_prepared_near_the_end(self):
        calls = []
        self.drive([(1000, 1.0), (WIDTH - 5, 1.0), (WIDTH - 1, 10.0)],
                   prepare=lambda: calls.append("prepare"), check=lambda: calls.append("check"))
        self.assertEqual(calls, ["prepare", "check"])

    def test_the_next_audits_are_taken_with_three_minutes_left(self):
        """Taken as the ticket began, an audit stayed closed to everybody for a whole ticket (ticket 412, bench 76)."""
        calls = []
        self.drive([(1000, 1.0), (WIDTH - 190, 1.0)], prepare=lambda: calls.append("prepare"),
                   audits=lambda: calls.append("audits"))
        self.assertEqual(calls, [])
        self.drive([(WIDTH - 170, 1.0), (WIDTH - 100, 1.0), (WIDTH - 5, 1.0)], prepare=lambda: calls.append("prepare"),
                   audits=lambda: calls.append("audits"))
        self.assertEqual(calls, ["audits", "prepare"])

    def test_a_failed_early_preparation_does_not_freeze_the_display(self):
        def broken():
            raise ConnectionError("relay unreachable")

        self.drive([(WIDTH - 5, 1.0), (WIDTH - 4, 1.0), (WIDTH - 3, 1.0)], prepare=broken, check=broken)
        self.assertEqual([line["positions"] for line in self.live()][-1], str(WIDTH - 3))

    def test_another_ticket_is_not_monitored(self):
        self.progress.announce("computing", work())
        with self.progress.monitor(dict(self.job(), start=str(START + 1))):
            pass
        self.assertEqual(self.live(), [])


class LiveAudit(Case):
    def jobs(self):
        return [dict(ticket_id=f"{i:02x}" + "ab" * 31, start=str(START + 100 * i), end=str(START + 100 * i + 50),
                     threshold_policy={"sha256": "c" * 64}) for i in range(5)]

    def assignment(self):
        return dict(request_id=REQUEST, ticket_id=NATIVE, slot=1, attempt=0, range="7",
                    audit_seed="f0" * 32, audit_subject=REQUEST, audit_beacon="ab" * 32)

    def test_a_finished_audit_is_announced_and_kept_for_the_cycle(self):
        with self.progress.monitor_audit(self.assignment(), self.jobs()):
            pass
        message, fields = self.lines[-1]
        self.assertEqual(message, "Light Miner audit calculation finished")
        self.assertEqual((fields["audit_slot"], fields["ticket_number"], fields["positions_total"]), (1, "8", "250"))
        self.assertEqual(self.progress.audit_steps[1]["state"], "computed")  # audit 2 of its ticket (slot 1)

    def test_an_audit_finished_during_the_search_survives_a_restart(self):
        # Alex, 14 Dec 2026: after a restart the ticket came back without the audit bars of audits already done.
        self.progress.announce("computing", work())
        with self.progress.monitor_audit(self.assignment(), self.jobs()):
            pass
        restarted = self.fresh()
        restarted.announce("computing", work())
        self.assertEqual(restarted.audit_steps[1]["state"], "computed")
        self.assertEqual(restarted.audit_steps[1]["audit_ref"]["slot"], 1)

    def test_an_audit_between_two_tickets_is_not_saved_on_the_finished_one(self):
        self.progress.announce("computing", work())
        self.progress.announce("computed", work(), root="ab" * 32)
        with self.progress.monitor_audit(self.assignment(), self.jobs()):
            pass
        self.assertFalse(self.rails().exists())

    def test_an_interrupted_audit_is_announced_as_such(self):
        with self.assertRaises(KeyboardInterrupt):
            with self.progress.monitor_audit(self.assignment(), self.jobs()):
                raise KeyboardInterrupt
        self.assertEqual(self.lines[-1][0], "Light Miner audit calculation interrupted")
        self.assertEqual(self.progress.audit_steps[1]["state"], "interrupted")

    def test_an_audit_is_shown_as_audit_1_or_2_of_its_ticket_however_many_came_before(self):
        # 12 Dec 2026 (Robert): the third audit in a row was shown as "EXTRA AUDIT" / "Catch-up audit 1" although
        # it was audit 1 or 2 of another miner's ticket.
        for slot in (1, 0, 1, 1, 0):
            with self.progress.monitor_audit(dict(self.assignment(), slot=slot), self.jobs()):
                pass
            service = self.lines[-1][1]["audit_service"]["cycle"]  # "audit calculation finished"
            self.assertEqual((service["active_index"], service["catch_up"], service["extra_audit_ids"]), (slot, False, []))
            self.assertEqual(service["ticket_number"], "8")
            self.assertEqual(self.progress.audit_steps[slot]["audit_ref"]["slot"], slot)  # in the box of its slot
        self.assertEqual(len(self.progress.audit_steps), 2)

    def test_audit_2_alone_leaves_audit_1_unknown_and_survives_a_restart(self):
        with self.progress.monitor_audit(self.assignment(), self.jobs()):  # slot 1
            pass
        self.assertEqual([s["state"] for s in self.progress.audit_steps], ["unavailable", "computed"])
        self.assertEqual([a["state"] for a in self.progress.audit_service()["cycle"]["audits"]], ["unavailable", "computed"])
        frame = dict(ticket_id="cd" * 32, request_id=REQUEST, start=str(START), end=str(START + WIDTH))
        self.progress.retain_audit_rails(work(), frame)
        restarted = self.fresh()
        restarted.retain_audit_rails(work(), frame)
        self.assertEqual([s["state"] for s in restarted.audit_steps], ["unavailable", "computed"])
        self.assertEqual(restarted.audit_steps[1]["audit_ref"]["slot"], 1)

    def pair(self, **changes):
        first = self.jobs()
        first[0]["ticket_id"] = "df" * 32
        with self.progress.monitor_audit(dict(self.assignment(), slot=0), first):
            pass
        with self.progress.monitor_audit(dict(self.assignment(), **changes), self.jobs()):
            pass
        stages = self.lines[-1][1]["audit_service"]["cycle"]["audits"]
        self.assertEqual(stages[1]["audit_ref"]["slot"], 1)
        return stages

    def test_no_pair_across_requests(self):
        self.assertNotIn("audit_ref", self.pair(request_id="ea" * 32)[0])

    def test_no_pair_across_draws_of_the_same_request(self):
        for field in ("attempt", "ticket_id", "audit_seed", "audit_beacon", "audit_subject"):
            with self.subTest(field=field):
                stages = self.pair(**{field: 1 if field == "attempt" else "ef" * 32})
                self.assertNotIn("audit_ref", stages[0])
                self.assertEqual(stages[0]["state"], "unavailable")

    def test_the_cache_cannot_replace_the_latest_draw(self):
        self.pair()
        self.progress.announce("computing", work())
        restarted = self.fresh()
        with restarted.monitor_audit(dict(self.assignment(), audit_seed="ed" * 32), self.jobs()):
            pass
        live_cycle = restarted.cycle_id
        restarted.announce("computing", work())
        self.assertEqual(restarted.cycle_id, live_cycle)
        self.assertNotIn("audit_ref", restarted.audit_steps[0])
        self.assertEqual(restarted.audit_steps[1]["audit_ref"]["seed"], "ed" * 32)

    def test_unscoped_legacy_rails_never_make_a_pair(self):
        self.pair()
        self.progress.announce("computing", work())
        saved = json.loads(self.rails().read_text(encoding="ascii"))
        for step in saved["audits"]:
            for key in ("ticket", "subject", "beacon", "seed"):
                step["audit_ref"].pop(key, None)
        self.rails().write_text(json.dumps(saved), encoding="ascii")
        restarted = self.fresh()
        restarted.announce("computing", work())
        self.assertEqual(sum("audit_ref" in s for s in restarted.audit_steps), 1)

    def test_a_fresh_step_wins_over_beta100_rails(self):
        self.pair()
        self.progress.announce("computing", work())
        saved = json.loads(self.rails().read_text(encoding="ascii"))
        for step in saved["audits"]:
            for key in ("ticket", "subject", "beacon", "seed"):
                step["audit_ref"].pop(key, None)
        self.rails().write_text(json.dumps(saved), encoding="ascii")
        restarted = self.fresh()
        with restarted.monitor_audit(self.assignment(), self.jobs()):
            pass
        restarted.announce("computing", work())
        self.assertNotIn("audit_ref", restarted.audit_steps[0])
        self.assertEqual(restarted.audit_steps[1]["audit_ref"].get("beacon"), "ab" * 32)

    def test_real_handoff_keeps_subject_and_signed_answers(self):
        from dataclasses import replace
        from types import SimpleNamespace
        from compact_audit_worker import CompactAuditHandoff, OpenAuditJob, answer_open_audit
        from open_gold_audits import OpenGoldAuditOpening
        import test_relay_open_audits as fake
        report = replace(fake.report(), chain="61589578f155ffb8dd337592e76a11519a726e7154845296afd6a4e18180b37c")
        opening = OpenGoldAuditOpening(report, fake.BEACON, fake.CHALLENGER, "11" * 32, "-", "-",
                                       "4b" + "00" * 160, place=("ee" * 32, 0, ("ff" * 32,)))
        self.assertNotEqual(opening.subject, report.request)
        source = dict(ticket=NATIVE, start=str(fake.START), end=str(fake.END),
                      target_numerator="6", target_denominator="1")
        sign = lambda message: fake.sign(fake.AUDITOR, message)
        expected = answer_open_audit(opening.audit, source, fake.AUDITOR, fake.run_jobs, sign)
        cycle = SimpleNamespace(script=fake.AUDITOR, client=SimpleNamespace(genesis=report.chain), _report_state_lock=threading.Lock(),
                                sign=sign, note_completed_computation=lambda: None, _ready_head=lambda: fake.HEAD)
        handoff = CompactAuditHandoff(cycle, fake.run_jobs, fake.verify, lambda *_: None,
                                      observe=self.progress.monitor_audit)
        sent = []
        def acknowledge(head, action, body):
            sent.append((head, action, body))
            return dict(request=body["request"], accepted=True)
        handoff._open_audit_exchange = acknowledge
        handoff._compute_open(OpenAuditJob(opening, source))
        answers = [{k: row[k] for k in ("slot", "counts", "signature")} for row in expected]
        self.assertEqual(sent, [(fake.HEAD, "answer", dict(request=opening.subject, answers=answers))])
        self.assertNotIn("display_audit_subject", source)
        steps = self.lines[-1][1]["audit_service"]["cycle"]["audits"]
        self.assertEqual([s["audit_ref"].get("subject") for s in steps], [opening.subject] * 2)
        self.assertEqual([s["audit_ref"]["seed"] for s in steps], [opening.seed] * 2)
        self.assertEqual([s["audit_ref"]["beacon"] for s in steps], [opening.beacon] * 2)

    def test_same_draw_retains_both_slots(self):
        stages = self.pair()
        self.assertEqual([s["audit_ref"]["slot"] for s in stages], [0, 1])
        self.assertEqual([s["state"] for s in stages], ["computed", "computed"])
        self.assertEqual(stages[1]["audit_ref"]["beacon"], "ab" * 32)
        self.progress.announce("computing", work())
        restarted = self.fresh()
        restarted.announce("computing", work())
        self.assertEqual(restarted.audit_steps, stages)

    def test_malformed_audits_are_refused_before_any_thread(self):
        for jobs, assignment in ((self.jobs()[:3], self.assignment()), (self.jobs(), dict(self.assignment(), slot=2)),
                                 ([dict(job, end=job["start"]) for job in self.jobs()], self.assignment())):
            with self.subTest(jobs=len(jobs)), self.assertRaises(ValueError):
                with self.progress.monitor_audit(assignment, jobs):
                    pass
        self.assertEqual(self.lines, [])


if __name__ == "__main__":
    unittest.main()
