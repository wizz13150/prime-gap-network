"""Every ticket has one deadline E, one hour after its issue on its issuer's clock, fixed for good.

Without a report the ticket goes back to the pool at E; a report never moves E and cannot arrive after it;
neither an audit restart, a restart nor the other node moves it. The signed 24-hour lease is left as it is.
Run against another copy of the engine: PGN_GOLD_SOURCE=<folder> python test_unreported_ticket_hour.py
"""
from contextlib import closing
import os
from pathlib import Path
import sqlite3
from struct import pack
import sys
import tempfile
from threading import Event
from time import monotonic, time
from types import SimpleNamespace
import unittest
from unittest import mock

SOURCE = Path(os.environ.get("PGN_GOLD_SOURCE") or Path(__file__).resolve().parents[1] / "src/engine/gold")
sys.path[:0] = [str(SOURCE), str(SOURCE.parents[1] / "protocol"), str(SOURCE.parent / "runtime_host")]
for extra in os.environ.get("PGN_GOLD_EXTRA", "").split(os.pathsep):
    if extra:
        sys.path.append(extra)

from compact_audit_relay import CompactAuditRelay  # noqa: E402
import desktop_light_worker as worker  # noqa: E402
import early_gold_challenges  # noqa: E402
from early_gold_challenges import ChallengeStore  # noqa: E402
import epoch_issuance  # noqa: E402
from epoch_issuance import EpochIssuance, _NoEpochRanges  # noqa: E402
from gold_audit_proof import EarlyAuditScope  # noqa: E402
from light_gateway import InvalidScope, LightGateway  # noqa: E402
import light_ticket_cycle as cycle  # noqa: E402
import light_work_client as client  # noqa: E402
from native_active_work import NativeActiveWork  # noqa: E402
from open_ticket_assignments import OpenTicketAssignments  # noqa: E402
from planned_gold_settlement import PlannedGoldSettlement  # noqa: E402
from planned_work_gateway import PlannedWorkGateway  # noqa: E402

GENESIS, TIP, EPOCH = "7" * 64, "a" * 64, "epoch"
REQUEST = "c" * 64
ISSUER, OWNER, OTHER = "0014" + "1" * 40, "0014" + "2" * 40, "0014" + "3" * 40
HOUR, START = 3600, 1_800_000_000
MTP = START + HOUR - 25 * 60  # the chain median clock runs at least 25 minutes behind (measured)


def lease_proof(deadline, ordinal, filler=0):
    """Signed deadline first, epoch lease ordinal last, as in a native Work lease."""
    return (pack("<Q", deadline) + bytes([filler]) * 52 + pack("<Q", ordinal)).hex()


PROOF = lease_proof(START + 24 * HOUR, 77)
NEW = lease_proof(MTP + 24 * HOUR, 77, 1)


class IssuerBase(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.database = Path(folder.name) / "publications.sqlite"
        self.now = START
        gateway = self.gateway = object.__new__(LightGateway)
        gateway.genesis, gateway.archive_free_gold = GENESIS, True
        gateway.rpc = SimpleNamespace(call=self.core)
        gateway._ready_head = lambda *args: self.head
        gateway.gold_lease_epoch_at = lambda head: None
        self.head = {"genesis": GENESIS, "head_hash": TIP, "head_height": 90, "ready": True}
        self.tickets = OpenTicketAssignments(self.database, SimpleNamespace(script=ISSUER), clock=lambda: self.now)
        gateway.gold_settlement = PlannedGoldSettlement(gateway, self.database)
        ChallengeStore(self.database)
        CompactAuditRelay(gateway, gateway.gold_settlement, self.database)
        self.issue(OWNER, 1, 77, PROOF, REQUEST, START)
        # The issuer offered its pledge when the ticket was issued; no report ever came.
        self.write("""INSERT INTO challenges (chain,request,head,owner,challenger,nonce,pledge)
                      VALUES (?,?,?,?,?,?,?)""", (GENESIS, REQUEST, TIP, OWNER, ISSUER, "f" * 64, "p"))

    def core(self, method, arguments=None):
        if method == "getpgnauditstate":
            return []
        raise AssertionError(f"Unexpected Core call {method}")

    def write(self, sql, values=()):
        with closing(sqlite3.connect(self.database)) as db, db:
            db.execute(sql, values)

    def rows(self, sql, values=()):
        with closing(sqlite3.connect(self.database)) as db:
            return db.execute(sql, values).fetchall()

    def issue(self, owner, client_round, ordinal, proof, request, issued, submitted=0):
        self.write("""INSERT INTO work_epoch_leases (epoch,owner,client_round,ordinal,proof,genesis,anchor,issuer,
            request_id,expires,submitted,issued_time) VALUES (?,?,?,?,?,?,?,?,?,?,?,?)""",
                   (EPOCH, owner, client_round, pack("<Q", ordinal), proof, GENESIS, GENESIS, ISSUER, request,
                    issued + 24 * HOUR, submitted, issued))

    def at(self, after):
        self.now = START + after
        return self.tickets.expire_audits(self.gateway, self.head, GENESIS)

    def lease(self, ordinal=77):
        return self.rows("""SELECT owner,client_round,proof,expires,submitted,request_id FROM work_epoch_leases
                            WHERE ordinal=?""", (pack("<Q", ordinal),))[0]

    def draw(self, owner, client_round, *, live_retry=False):
        """The issuer's pooled draw over a one-range window, with the chain clock behind the wall clock."""
        active = object.__new__(NativeActiveWork)
        active._released_proofs = frozenset()
        active.scope = SimpleNamespace(genesis=GENESIS, epoch=EPOCH, head=TIP, mtp=MTP)
        active.authority = SimpleNamespace(script=ISSUER)
        active.require_head = lambda: None
        active.retry_is_live = lambda db, proof, owner: live_retry
        active.window = lambda db: (active._release_expired_reports(db), {77: "5000"})[1]
        store = object.__new__(EpochIssuance)
        store.path, store.epoch, store.issuer = self.database, SimpleNamespace(identity=EPOCH, genesis=GENESIS), ISSUER

        def record(db, key):  # what the native issuer records once Core verified the new lease
            db.execute("""UPDATE work_epoch_leases SET genesis=?,anchor=?,issuer=?,request_id=?,expires=?
                          WHERE (epoch,owner,client_round)=(?,?,?)""",
                       (GENESIS, GENESIS, ISSUER, REQUEST, MTP + 24 * HOUR, *key))

        with mock.patch.object(epoch_issuance, "time", lambda: self.now):
            return store._reserve(owner, client_round, lambda ordinal, physical: NEW, record=record,
                                  reuse_at=MTP, active=active)

    def late_report(self, owner=OWNER, proof=PROOF):
        claim = SimpleNamespace(chain=GENESIS, request=REQUEST, owner=owner, assigned_ticket=proof,
                                identity=bytes(range(32)))
        with closing(sqlite3.connect(self.database)) as db:
            self.tickets.require_current(db, claim, early=True)



class IssuerSide(IssuerBase):
    def test_ticket_goes_back_exactly_at_its_hour(self):
        self.at(HOUR - 1)
        self.assertEqual(self.rows("SELECT count(*) FROM expired_gold_reports"), [(0,)])
        self.assertEqual(self.rows("SELECT count(*) FROM challenges"), [(1,)])
        self.assertEqual(self.lease(), (OWNER, 1, PROOF, START + 24 * HOUR, 0, REQUEST))
        self.at(HOUR)
        self.assertEqual(self.rows("SELECT lease_proof,expired_at,replacement_proof FROM expired_gold_reports"),
                         [(PROOF, START + HOUR, None)])
        self.assertIn(f'"deadline":{START + HOUR}', self.rows("SELECT evidence FROM expired_gold_reports")[0][0])
        self.assertEqual(self.rows("SELECT count(*) FROM challenges"), [(0,)], "the old pledge still answers")
        self.assertEqual(self.lease(), (OWNER, -78, PROOF, START + HOUR, 0, REQUEST))
        self.at(HOUR + 600)
        self.assertEqual(self.rows("SELECT count(*) FROM expired_gold_reports"), [(1,)], "archived twice")

    def test_any_miner_draws_it_after_the_hour(self):
        self.at(HOUR - 1)
        with self.assertRaises(_NoEpochRanges):
            self.draw(OTHER, 9)
        self.at(HOUR)
        self.assertEqual(self.draw(OTHER, 9), (77, NEW))
        self.assertEqual(self.lease(), (OTHER, 9, NEW, MTP + 24 * HOUR, 0, REQUEST))
        self.assertEqual(self.rows("SELECT replacement_proof FROM expired_gold_reports"), [(NEW,)])
        reissued = self.tickets.certify_reissue.__func__  # the link the other nodes check
        self.assertIsNotNone(reissued)

    def test_same_miner_same_round_draws_again(self):
        self.now = START + HOUR - 1
        self.assertEqual(self.draw(OWNER, 1, live_retry=True), (77, PROOF), "the ticket was lost before its hour")
        self.at(HOUR)
        self.assertEqual(self.draw(OWNER, 1, live_retry=True), (77, NEW), "the signed day kept the ticket")

    def test_late_report_is_refused(self):
        self.now = START + HOUR - 1
        self.late_report()
        self.now = START + HOUR  # refused at once, even before the issuer archives the ticket
        with self.assertRaisesRegex(InvalidScope, "expired before the report"):
            self.late_report()
        self.at(HOUR)
        with self.assertRaisesRegex(InvalidScope, "expired before the report"):
            self.late_report()
        self.draw(OTHER, 9)
        with self.assertRaisesRegex(InvalidScope, "reissued to a different lease"):
            self.late_report()
        self.late_report(OTHER, NEW)

    def test_report_staged_in_time_stays(self):
        self.now = START + HOUR - 1
        self.write("INSERT INTO compact_gold_reports VALUES (?,?,?,?,?,?,?,?,?,?)",
                   (GENESIS, REQUEST, GENESIS, "0" * 16, 1, OWNER, "d" * 64, "e" * 64, TIP, "s"))
        with closing(sqlite3.connect(self.database)) as db, db:
            self.tickets.mark_submitted(db, GENESIS, REQUEST)
        self.at(3 * HOUR)
        self.assertEqual(self.rows("SELECT count(*) FROM expired_gold_reports"), [(0,)])
        self.assertEqual(self.lease()[:2], (OWNER, 1))
        self.late_report()  # the same report may be staged again

    def test_owner_rights_end_with_the_hour(self):
        scope = SimpleNamespace(chain=GENESIS, request=REQUEST, owner=OWNER)
        self.now = START + HOUR - 1
        self.assertTrue(self.tickets.assigned_owner(scope))
        self.now = START + HOUR
        self.assertFalse(self.tickets.assigned_owner(scope))
        self.write("UPDATE challenges SET report=?", ("d" * 64,))
        self.assertTrue(self.tickets.assigned_owner(scope), "a report received in time lost its owner")

    def test_miner_is_told_the_time_left(self):
        self.now = START + 100
        self.assertEqual(self.tickets.ticket_hour_left(GENESIS, PROOF), HOUR - 100)
        self.now = START + HOUR + 7
        self.assertEqual(self.tickets.ticket_hour_left(GENESIS, PROOF), 0)
        self.at(HOUR + 7)
        self.assertIsNone(self.tickets.ticket_hour_left(GENESIS, PROOF))
        self.assertIsNone(self.tickets.ticket_hour_left(GENESIS, NEW))
        self.issue(OWNER, 2, 78, lease_proof(START + 24 * HOUR, 78), "e" * 64, START, submitted=1)
        self.assertIsNone(self.tickets.ticket_hour_left(GENESIS, lease_proof(START + 24 * HOUR, 78)))

    def test_other_tickets_do_not_move(self):
        # Both audits passed in time: the report waits for its block, whatever the hour.
        self.issue(OWNER, 2, 78, lease_proof(START + 24 * HOUR, 78), "1" * 64, START, submitted=1)
        self.write("""INSERT INTO challenges (chain,request,head,owner,challenger,nonce,report,pledge,receipt,
                      verified_auditors,audit_deadline) VALUES (?,?,?,?,?,?,?,?,?,?,?)""",
                   (GENESIS, "1" * 64, TIP, OWNER, ISSUER, "f" * 64, "d" * 64, "p", b"receipt", "[]", START + HOUR))
        self.issue(OTHER, 3, 79, lease_proof(START + 24 * HOUR, 79), "2" * 64, START + 11)
        self.write("""INSERT INTO challenges (chain,request,head,owner,challenger,nonce,report,pledge,audit_deadline)
                      VALUES (?,?,?,?,?,?,?,?,?)""", (GENESIS, "2" * 64, TIP, OTHER, ISSUER, "f" * 64, "d" * 64, "p",
                                                    START + 11 + HOUR))
        self.issue(OTHER, 4, 80, lease_proof(START + 24 * HOUR, 80), "3" * 64, START)
        self.write("INSERT INTO work_epoch_verified_ranges VALUES (?,?)", (EPOCH, pack("<Q", 80)))
        self.issue(OTHER, 5, 81, lease_proof(START + 24 * HOUR, 81), "4" * 64, START + 11)
        others = "SELECT * FROM work_epoch_leases WHERE ordinal<>? ORDER BY ordinal"
        before = self.rows(others, (pack("<Q", 77),)), self.rows("SELECT * FROM challenges WHERE request<>?", (REQUEST,))
        self.at(HOUR)
        after = self.rows(others, (pack("<Q", 77),)), self.rows("SELECT * FROM challenges WHERE request<>?", (REQUEST,))
        self.assertEqual(after, before)
        self.assertEqual(self.rows("SELECT request_id FROM expired_gold_reports"), [(REQUEST,)])
        self.at(HOUR + 11)
        self.assertEqual(sorted(self.rows("SELECT request_id FROM expired_gold_reports")),
                         [("2" * 64,), ("4" * 64,), (REQUEST,)], "a report kept its ticket past the hour")
        self.assertEqual(self.rows("SELECT receipt FROM challenges"), [(b"receipt",)])

    def test_broken_database_never_stops_issuance(self):
        with closing(sqlite3.connect(self.database)) as db:
            db.execute("DROP TABLE compact_gold_audit_slots")
            db.commit()
            self.now = START + HOUR
            self.assertEqual(self.tickets.close_unreported_hours(db, GENESIS, GENESIS, self.now), [])
        self.assertIn("compact_gold_audit_slots", self.tickets.unreported_hour_error)
        self.assertEqual(self.rows("SELECT count(*) FROM expired_gold_reports"), [(0,)])
        self.assertEqual(self.lease()[:2], (OWNER, 1))
        with self.assertRaisesRegex(InvalidScope, "expired before the report"):
            self.late_report()


class OneHourForGood(IssuerBase):
    """E is fixed at issue and never moves: report, audit restart, restart, other node."""

    def setUp(self):
        super().setUp()
        self.write("DELETE FROM challenges")
        self.store = ChallengeStore(self.database)
        self.scope = EarlyAuditScope(GENESIS, TIP, REQUEST, OWNER, ISSUER)

    def clock(self, after):
        self.now = START + after
        return mock.patch.object(early_gold_challenges, "time", lambda: self.now)

    def hour(self, database=None):
        with closing(sqlite3.connect(database or self.database)) as db:
            return db.execute("SELECT audit_deadline FROM challenges WHERE request=?", (REQUEST,)).fetchone()[0]

    def pledge(self, after=5):
        with self.clock(after):
            return self.store.issue(self.scope, lambda value: "pledge")

    def report(self, after, report="d" * 64, store=None):
        with self.clock(after):
            return (store or self.store).reveal(self.scope, report, "ack", lambda signature, value: True)

    def test_hour_is_fixed_at_issue_and_kept_by_the_report(self):
        self.pledge(5)
        self.assertEqual(self.hour(), START + HOUR, "the hour does not start at the issue")
        self.report(HOUR - 60)
        self.assertEqual(self.hour(), START + HOUR, "the report moved the ticket's hour")
        self.report(HOUR + 60)  # the same report, acknowledged again
        self.assertEqual(self.hour(), START + HOUR)
        self.assertEqual(self.store.ticket_deadline(GENESIS, REQUEST), START + HOUR)

    def test_report_after_the_hour_is_refused(self):
        self.pledge(5)
        with self.assertRaisesRegex(ValueError, "hour ended before its report"):
            self.report(HOUR)
        self.assertEqual(self.rows("SELECT report FROM challenges"), [(None,)])

    def test_audit_restart_keeps_the_hour(self):
        self.pledge(5)
        self.report(HOUR - 60)
        self.gateway._call = self.core_with_block
        self.gateway.gold_lease_epoch_at = lambda head: None
        self.write("INSERT INTO compact_gold_batches VALUES (?,?,?,?,?,?)", (GENESIS, TIP, REQUEST, "root", "b" * 64, 80))
        self.write("INSERT INTO compact_gold_batch_members VALUES (?,?,?,?,?,?,?)",
                   (GENESIS, TIP, REQUEST, REQUEST, 0, "[]", "s"))
        relay = CompactAuditRelay(self.gateway, self.gateway.gold_settlement, self.database)
        job = {"early": True, "request_id": REQUEST, "report_block": "d" * 64, "seed_block": TIP}
        for after in (HOUR, 2 * HOUR, 2 * HOUR + 10, 3 * HOUR):
            self.at(after)
            self.assertEqual(self.hour(), START + HOUR, "an audit restart moved the ticket's hour")
            self.assertEqual(self.rows("SELECT count(*) FROM expired_gold_reports"), [(0,)], "its other Golds are lost")
            with closing(sqlite3.connect(self.database)) as db:
                self.assertTrue(relay._reply_window_open(db, job, self.now), "the auditors of a ticket in a block stopped")
                self.assertGreater(relay._lease_deadline(db, OWNER, job, self.now), self.now)
        self.assertEqual(self.rows("SELECT audit_relaunch FROM challenges"), [(START + 3 * HOUR,)])
        self.assertEqual(self.store.reports_in_block(GENESIS, [REQUEST]), {REQUEST})

    def test_ticket_in_block_closes_a_day_after_its_hour(self):
        """Only its miner can file the final receipt. A day after E without it, the ticket is closed (FV, 288 and 301)."""
        from lease_epoch import FINAL_RECEIPT_GRACE_SECONDS
        self.pledge(5)
        self.report(HOUR - 60)
        self.gateway._call = self.core_with_block
        self.gateway.gold_lease_epoch_at = lambda head: None
        self.write("INSERT INTO compact_gold_batches VALUES (?,?,?,?,?,?)", (GENESIS, TIP, REQUEST, "root", "b" * 64, 80))
        self.write("INSERT INTO compact_gold_batch_members VALUES (?,?,?,?,?,?,?)",
                   (GENESIS, TIP, REQUEST, REQUEST, 0, "[]", "s"))
        last = HOUR + FINAL_RECEIPT_GRACE_SECONDS - HOUR  # the last relaunch before the day is over
        for after in range(HOUR, last + 1, HOUR):
            self.at(after)
        self.assertEqual(self.rows("SELECT audit_relaunch FROM challenges"), [(START + last,)])
        self.assertEqual(self.store.reports_in_block(GENESIS, [REQUEST], closed_before=START + last - FINAL_RECEIPT_GRACE_SECONDS),
                         set(), "closed before its day was over")
        for after in (last + HOUR, last + 2 * HOUR, last + 30 * HOUR):
            self.at(after)
            self.assertEqual(self.rows("SELECT audit_relaunch FROM challenges"), [(START + last,)],
                             "its auditors are still relaunched a day after its hour")
            self.assertEqual(self.hour(), START + HOUR, "closing moved the ticket's hour")
        closed_before = self.now - FINAL_RECEIPT_GRACE_SECONDS
        self.assertEqual(self.store.reports_in_block(GENESIS, [REQUEST], closed_before=closed_before), {REQUEST})
        self.assertEqual(self.store.reports_in_block(GENESIS, [REQUEST]), {REQUEST}, "closing deleted the ticket")
        self.assertEqual(self.rows("SELECT count(*) FROM expired_gold_reports"), [(0,)], "its other Golds are lost")
        self.assertEqual(self.rows("SELECT receipt IS NULL FROM challenges"), [(1,)])

    def core_with_block(self, method, arguments=None):
        if method == "getblockhash":
            return "b" * 64
        return self.core(method, arguments)

    def test_hour_survives_a_restart(self):
        self.pledge(5)
        self.report(HOUR - 60)
        for _ in range(2):
            self.store = ChallengeStore(self.database)
            self.tickets = OpenTicketAssignments(self.database, SimpleNamespace(script=ISSUER), clock=lambda: self.now)
            self.at(HOUR - 30)
            self.assertEqual(self.hour(), START + HOUR, "a restart moved the ticket's hour")

    def test_same_hour_on_the_other_node(self):
        self.pledge(5)
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        peer_database = Path(folder.name) / "peer.sqlite"
        peer = ChallengeStore(peer_database)
        nonce = self.rows("SELECT nonce FROM challenges")[0][0]
        issuer_hour = self.store.ticket_deadline(GENESIS, REQUEST)
        with self.clock(7):
            peer.retain_pledge(self.scope, nonce, "pledge", lambda signature, value: True, deadline=issuer_hour)
        self.assertEqual(self.hour(peer_database), self.hour())
        self.report(HOUR - 60)
        with self.clock(HOUR - 59):  # the report reaches the other node a second later
            peer.retain_replica(self.scope, nonce, "d" * 64, "ack", "attestation", lambda *a: True, lambda *a: True,
                                deadline=issuer_hour)
        self.assertEqual(self.hour(peer_database), self.hour(), "the other node has another hour")
        sent = []
        client_side = object.__new__(client.LightWorkClient)
        client_side._exchange = lambda method, route, schema, payload: sent.append(payload) or {
            "request_id": REQUEST, "retained": True}
        client_side.mirror_early_audit(self.scope, nonce, "pledge", deadline=issuer_hour)
        self.assertEqual(sent[0]["deadline"], START + HOUR)

    def test_older_tickets_come_back_to_their_hour(self):
        # Before this rule the report, then each audit restart, pushed the hour (tickets 301 and 288).
        self.pledge(5)
        self.report(HOUR - 60)
        self.write("UPDATE challenges SET audit_deadline=?", (START + 3 * HOUR,))
        self.at(HOUR - 30)
        self.assertEqual(self.hour(), START + HOUR)
        self.write("UPDATE challenges SET audit_deadline=NULL")
        self.at(HOUR - 20)
        self.assertEqual(self.hour(), START + HOUR)


class Display(unittest.TestCase):
    def times(self, report_root=None):
        gateway = object.__new__(PlannedWorkGateway)
        gateway.genesis = GENESIS
        gateway.ticket_assignments = SimpleNamespace(public_deadlines=lambda genesis, requests, display: {
            (REQUEST, OWNER): (START + 24 * HOUR, START, True, PROOF, report_root)})
        gateway._add_report_display_times = lambda leases, roots: None
        lease = {"request": REQUEST, "miner_script": OWNER}
        if report_root:
            lease["report_root"] = report_root
        gateway._add_ticket_issue_times({"state": {"leases": [lease], "ticket_lease_seconds": 24 * HOUR}}, {})
        return lease

    def test_unreported_ticket_shows_its_hour(self):
        lease = self.times()
        self.assertEqual((lease["deadline_time"], lease["compute_deadline_source"], lease["issued_time"]),
                         (START + HOUR, "issuer_hour", START))

    def test_reported_ticket_shows_the_same_hour(self):
        unreported, reported = self.times(), self.times("d" * 64)
        self.assertEqual((reported["deadline_time"], reported["compute_deadline_source"]), (START + HOUR, "issuer_hour"))
        self.assertEqual(reported["deadline_time"], unreported["deadline_time"], "the report moved the ticket's hour")


class MinerSide(unittest.TestCase):
    @staticmethod
    def self_ticket():
        from self_reservations import SelfReservation
        genesis = "61589578f155ffb8dd337592e76a11519a726e7154845296afd6a4e18180b37c"
        piece = SelfReservation(genesis, OWNER, 7, REQUEST, START + HOUR, "01" * 16, "c2ln")
        return piece, {"assigned_ticket": piece.lease_wire(), "genesis": genesis, "request": REQUEST}

    def test_self_reservation_wire_is_the_beta_100_report_clock(self):
        # Beta 100 retained the scope (genesis, assigned_ticket) along with the report.
        piece, scope = self.self_ticket()
        wire = bytes.fromhex(scope["assigned_ticket"])
        self.assertEqual(wire[:8], pack("<Q", piece.deadline))
        self.assertEqual(cycle.signed_ticket_hour(scope["genesis"], scope["assigned_ticket"]), piece.deadline)
        for value in (0, HOUR, 1 << 63, (1 << 64) - 1):
            with self.assertRaises(cycle.WorkServiceUnavailable):
                cycle.signed_ticket_hour(piece.genesis, pack("<Q", value).hex() + piece.lease_wire()[16:])
        # Old issuer leases can encode 24 hours. Their relative hour must stay separate.
        self.assertIsNone(cycle.signed_ticket_hour(client.PRIVATE_FRESH_GOLD_GENESIS, PROOF))
        self.assertIsNone(cycle.signed_ticket_hour(None, None))

    def test_signed_stop_through_stream_after_delay(self):
        piece, quote = self.self_ticket()
        with tempfile.TemporaryDirectory() as folder:
            work = mock.Mock(genesis=piece.genesis)
            work.observe_planned_work.return_value = (TIP, dict(quote, ticket=REQUEST, ticket_hour_left=30))
            miner = cycle.LightTicketCycle(work, actor="actor", actor_script=OWNER, sign=None, state=Path(folder))
            stops = []

            def compute(assignment, *_):
                stops.append(assignment.get(cycle.TICKET_HOUR_ENDS))
                return assignment, REQUEST

            miner.compute_planned = compute
            with mock.patch.object(cycle, "time", return_value=piece.deadline - 3.25), \
                    mock.patch.object(cycle, "monotonic", return_value=40.0):
                miner.stream_planned(TIP, 0, None, lambda: False, follow_gold_plan=True,
                                    round_limit=1, publish_report=lambda *a, **k: None)
            self.assertEqual(stops, [43.25])

    def test_report_hour_exact_even_after_clock_step(self):
        piece, quote = self.self_ticket()
        with tempfile.TemporaryDirectory() as folder:
            work = mock.Mock(genesis=piece.genesis)
            miner = cycle.LightTicketCycle(work, actor="actor", actor_script=OWNER, sign=None, state=Path(folder))
            path = cycle.compact_report_path(Path(folder), REQUEST)
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(cycle.canonical_bytes(quote))
            with mock.patch.object(cycle, "time", return_value=piece.deadline - 80), \
                    mock.patch.object(cycle, "monotonic", return_value=140):
                self.assertTrue(miner._remember_ticket_hour(REQUEST, 160))
            self.assertEqual(cycle.read_state(path)["ticket_hour_ends"], piece.deadline)
            stale = dict(quote, ticket_hour_ends=piece.deadline + 1)
            path.write_bytes(cycle.canonical_bytes(stale))
            self.assertTrue(miner._remember_ticket_hour(REQUEST, 1000))
            self.assertEqual(cycle.read_state(path)["ticket_hour_ends"], piece.deadline)

    def test_signed_hour_on_resume_without_relative_timer(self):
        piece, quote = self.self_ticket()
        with mock.patch.object(cycle, "time", return_value=piece.deadline - 3), \
                mock.patch.object(cycle, "monotonic", return_value=100):
            resumed = cycle.with_ticket_hour(quote, piece.genesis)
            self.assertEqual(resumed[cycle.TICKET_HOUR_ENDS], 103)
        with mock.patch.object(cycle, "time", return_value=piece.deadline - 90), \
                mock.patch.object(cycle, "monotonic", return_value=103):
            self.assertTrue(cycle.ticket_hour_over(resumed))
        with mock.patch.object(cycle, "time", return_value=piece.deadline):
            self.assertTrue(cycle.ticket_hour_over(cycle.with_ticket_hour(quote, piece.genesis)))

    def test_hour_left_becomes_a_local_stop(self):
        planned = cycle.with_ticket_hour({"ticket_hour_left": 30})
        self.assertAlmostEqual(planned[cycle.TICKET_HOUR_ENDS], monotonic() + 30, delta=1)
        self.assertFalse(cycle.ticket_hour_over(planned))
        self.assertTrue(cycle.ticket_hour_over(cycle.with_ticket_hour({"ticket_hour_left": 0})))
        for older in ({}, {"ticket_hour_left": True}, {"ticket_hour_left": -1}, {"ticket_hour_left": 24 * HOUR + 1},
                      {"ticket_hour_left": "30"}, {"ticket_hour_left": 1.5}):
            self.assertEqual(cycle.with_ticket_hour(older), older)
            self.assertFalse(cycle.ticket_hour_over(older))
        self.assertIsNone(cycle.with_ticket_hour(None))

    def test_next_ticket_is_asked_only_once_and_on_demand(self):
        calls = []
        later = cycle._OnDemand(lambda number: calls.append(number) or number * 2, 4)
        self.assertEqual(calls, [])
        self.assertEqual((later.result(), later.result(), calls), (8, 8, [4]))
        failing = cycle._OnDemand(lambda: calls.append("x") or 1 / 0)
        for _ in range(2):
            with self.assertRaises(ZeroDivisionError):
                failing.result()
        self.assertEqual(calls, [4, "x"])

    def mine(self, folder, planned):
        events, done = [], Event()
        work = mock.Mock(genesis=client.PRIVATE_FRESH_GOLD_GENESIS)
        miner = cycle.LightTicketCycle(work, actor="actor", actor_script="5120" + "1" * 64, sign=None, state=Path(folder))
        anchor = client.PRIVATE_FRESH_GOLD_GENESIS

        def observe(anchor, script, number, **ignored):
            events.append(("issued", number))
            return "a" * 64, {"ticket": f"{number}" * 64, "number": number, **planned}

        def compute(assignment, run_job, *ignored):
            events.append(("computed", assignment["number"]))
            return assignment, "root"

        def publish(anchor, number, assignment, root, announce):
            if number == 1:
                done.set()

        work.observe_planned_work = observe
        work.status = lambda: {"ready": True, "ticket_plan": {"anchor": anchor}, "head_hash": "a" * 64}
        miner.compute_planned = compute
        miner._planned_report_path = lambda ticket: mock.Mock(is_file=lambda: False)
        miner.stream_planned(anchor, 0, None, done.is_set, publish_report=publish, follow_gold_plan=True, round_limit=2)
        return events

    def test_next_ticket_starts_its_hour_after_this_one(self):
        with tempfile.TemporaryDirectory() as folder:
            self.assertEqual(self.mine(folder, {}), [("issued", 0), ("computed", 0), ("issued", 1), ("computed", 1)])

    def test_ticket_given_back_is_not_started(self):
        ticket = {"assigned_ticket": lease_proof(int(time()) + 24 * HOUR, 5), "ticket_hour_left": 0}
        with tempfile.TemporaryDirectory() as folder:
            with self.assertRaisesRegex(client.WorkServiceUnavailable, "expired before calculation"):
                self.mine(folder, ticket)

    def test_engine_stops_when_the_ticket_goes_back(self):
        class Engine:
            def __init__(self):
                self.stdin, self.stopped = mock.Mock(), []

            def poll(self):
                return None if not self.stopped else -15

            def terminate(self):
                self.stopped.append("terminate")

            def kill(self):
                self.stopped.append("kill")

            def wait(self, timeout=None):
                return -15

        with tempfile.TemporaryDirectory() as folder:
            result = Path(folder) / "report.json"
            engine, now = Engine(), [100.0]

            def clock():
                now[0] += 0.5
                return now[0]

            with mock.patch.object(worker, "sleep", lambda seconds: None):
                with self.assertRaises(cycle.TicketHourOver):
                    worker.wait_for_engine_result(result, engine, ["engine"], Event(), hour_ends=103.0, clock=clock)
            self.assertEqual(engine.stopped, ["terminate"])
            engine.stdin.close.assert_called_once()
            self.assertGreaterEqual(now[0], 103.0)
            self.assertTrue(issubclass(cycle.TicketHourOver, client.WorkServiceUnavailable),
                            "the miner would stop instead of asking for a new ticket")
            done = Engine()
            result.write_text("{}", encoding="utf-8")
            worker.wait_for_engine_result(result, done, ["engine"], Event(), hour_ends=0.0, clock=clock)
            self.assertEqual(done.stopped, [], "a finished report was thrown away")


if __name__ == "__main__":
    unittest.main(verbosity=1)
