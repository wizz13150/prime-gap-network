"""A report received in time but with no audit on the best chain goes back to the pool at E.

WIZZ, 7 December 2026: 22 tickets issued between 7:51 and 10:18 had their report in time, then their audits
settled in blocks of a branch that was later abandoned (WIZZ's old beta56 Core). The issuer had retired their
audit dialogue, so no path closed them: neither returned, nor settled, nor in a block, held for good.
The rule (Alex): one hour E = issue + 1 h, never moved; after E an unsettled ticket goes back to the pool,
except a Gold already in a block of the best chain, which keeps its audits.

Run against another copy of the engine: PGN_GOLD_SOURCE=<folder> python test_report_without_audit.py
The whole WIZZ database copy is also checked when it is present (PGN_WIZZ_DB, default below).
"""
from contextlib import closing
import json
import os
from pathlib import Path
import shutil
import sqlite3
from struct import pack
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest import mock

SOURCE = Path(os.environ.get("PGN_GOLD_SOURCE") or Path(__file__).resolve().parents[1] / "src/engine/gold")
sys.path[:0] = [str(SOURCE), str(SOURCE.parents[1] / "protocol"), str(SOURCE.parent / "runtime_host")]

from compact_audit_relay import CompactAuditRelay  # noqa: E402
from early_gold_challenges import ChallengeStore  # noqa: E402
import epoch_issuance  # noqa: E402
from epoch_issuance import EpochIssuance  # noqa: E402
from light_gateway import InvalidScope, LightGateway  # noqa: E402
from native_active_work import NativeActiveWork  # noqa: E402
from open_ticket_assignments import OpenTicketAssignments  # noqa: E402
from planned_gold_settlement import PlannedGoldSettlement  # noqa: E402

GENESIS, TIP, EPOCH = "7" * 64, "a" * 64, "epoch"
REQUEST = "c" * 64
ISSUER, OWNER, OTHER = "0014" + "1" * 40, "0014" + "2" * 40, "0014" + "3" * 40
HOUR, START = 3600, 1_800_000_000
MTP = START + HOUR - 25 * 60
FIXTURE = Path(__file__).resolve().parent / "data/wizz_report_without_audit_20261207.json"
WIZZ_DB = Path(os.environ.get("PGN_WIZZ_DB", "C:/PGN/atelier/tirage/base-wizz-1940.sqlite"))


def lease_proof(deadline, ordinal, filler=0):
    return (pack("<Q", deadline) + bytes([filler]) * 52 + pack("<Q", ordinal)).hex()


PROOF = lease_proof(START + 24 * HOUR, 77)
NEW = lease_proof(MTP + 24 * HOUR, 77, 1)


class Issuer(unittest.TestCase):
    """An issuer database with the early audit dialogue, and a Core that answers from self.audited/self.best."""

    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.database = Path(folder.name) / "publications.sqlite"
        self.now = START
        self.audited, self.best, self.calls, self.core_down = set(), {90: TIP}, [], False
        gateway = self.gateway = object.__new__(LightGateway)
        gateway.genesis, gateway.archive_free_gold = GENESIS, True
        gateway.rpc = SimpleNamespace(call=self.core)
        gateway._ready_head = lambda *args: self.head
        gateway.gold_lease_epoch_at = lambda head: None
        gateway.early_audit_challenges = SimpleNamespace()  # this issuer runs the early audit dialogue
        self.head = {"genesis": GENESIS, "head_hash": TIP, "head_height": 90, "ready": True}
        self.tickets = OpenTicketAssignments(self.database, SimpleNamespace(script=ISSUER), clock=lambda: self.now)
        gateway.gold_settlement = PlannedGoldSettlement(gateway, self.database)
        ChallengeStore(self.database)
        CompactAuditRelay(gateway, gateway.gold_settlement, self.database)

    def core(self, method, arguments=None):
        self.calls.append(method)
        if self.core_down:
            raise ConnectionError("Core is restarting")
        if method == "getpgnauditstate":
            return [{"request_id": request, "audited": request in self.audited} for request in arguments[3]]
        if method == "getblockhash":
            return self.best.get(arguments[0], "0" * 64)
        if method == "pgnpreviewticketlane" and self.lane is not None:
            return self.lane(arguments)
        raise AssertionError(f"Unexpected Core call {method}")

    lane = None

    def write(self, sql, values=()):
        with closing(sqlite3.connect(self.database)) as db, db:
            db.execute(sql, values)

    def rows(self, sql, values=()):
        with closing(sqlite3.connect(self.database)) as db:
            return db.execute(sql, values).fetchall()

    def at(self, after):
        self.now = START + after
        return self.tickets.expire_audits(self.gateway, self.head, GENESIS)


class ReportWithoutAudit(Issuer):
    def setUp(self):
        super().setUp()
        # The report came in time; its audits were settled on a branch that left, and their dialogue retired.
        self.write("""INSERT INTO work_epoch_leases (epoch,owner,client_round,ordinal,proof,genesis,anchor,issuer,
            request_id,expires,submitted,issued_time) VALUES (?,?,?,?,?,?,?,?,?,?,?,?)""",
                   (EPOCH, OWNER, 1, pack("<Q", 77), PROOF, GENESIS, GENESIS, ISSUER, REQUEST,
                    START + 24 * HOUR, 1, START))
        self.write("INSERT INTO compact_gold_reports VALUES (?,?,?,?,?,?,?,?,?,?)",
                   (GENESIS, REQUEST, GENESIS, "0" * 16, 1, OWNER, "d" * 64, "e" * 64, TIP, "s"))
        self.write("INSERT INTO compact_gold_assignments VALUES (?,?,?)", (GENESIS, REQUEST, PROOF))

    def lease(self):
        return self.rows("SELECT owner,client_round,proof,expires,submitted FROM work_epoch_leases WHERE request_id=?",
                         (REQUEST,))[0]

    def archived(self):
        return self.rows("SELECT lease_proof,expired_at,replacement_proof FROM expired_gold_reports")

    def evidence(self):
        return json.loads(self.rows("SELECT evidence FROM expired_gold_reports")[0][0])

    def gold_block(self, block, height=80):
        self.write("INSERT INTO compact_gold_batches VALUES (?,?,?,?,?,?)", (GENESIS, TIP, REQUEST, "root", block, height))
        self.write("INSERT INTO compact_gold_batch_members VALUES (?,?,?,?,?,?,?)",
                   (GENESIS, TIP, REQUEST, REQUEST, 0, "[]", "s"))

    def draw(self, owner, client_round):
        """The issuer's pooled draw over a one-range window, with the chain clock behind the wall clock."""
        active = object.__new__(NativeActiveWork)
        active._released_proofs = frozenset()
        active.scope = SimpleNamespace(genesis=GENESIS, epoch=EPOCH, head=TIP, mtp=MTP)
        active.authority = SimpleNamespace(script=ISSUER)
        active.require_head = lambda: None
        active.retry_is_live = lambda db, proof, owner: False
        active.window = lambda db: (active._release_expired_reports(db), {77: "5000"})[1]
        store = object.__new__(EpochIssuance)
        store.path, store.epoch, store.issuer = self.database, SimpleNamespace(identity=EPOCH, genesis=GENESIS), ISSUER

        def record(db, key):
            db.execute("""UPDATE work_epoch_leases SET genesis=?,anchor=?,issuer=?,request_id=?,expires=?
                          WHERE (epoch,owner,client_round)=(?,?,?)""",
                       (GENESIS, GENESIS, ISSUER, REQUEST, MTP + 24 * HOUR, *key))

        with mock.patch.object(epoch_issuance, "time", lambda: self.now):
            return store._reserve(owner, client_round, lambda ordinal, physical: NEW, record=record,
                                  reuse_at=MTP, active=active)

    def report(self, owner, proof):
        claim = SimpleNamespace(chain=GENESIS, request=REQUEST, owner=owner, assigned_ticket=proof,
                                identity=bytes(range(32)))
        with closing(sqlite3.connect(self.database)) as db:
            self.tickets.require_current(db, claim, early=True)

    def test_goes_back_exactly_at_its_hour(self):
        self.at(HOUR - 1)
        self.assertEqual(self.archived(), [], "closed before its hour")
        self.assertEqual(self.lease(), (OWNER, 1, PROOF, START + 24 * HOUR, 1))
        self.at(HOUR)
        self.assertEqual(self.archived(), [(PROOF, START + HOUR, None)])
        evidence = self.evidence()
        self.assertEqual((evidence["reason"], evidence["deadline"], evidence["owner"]),
                         ("report_without_audit", START + HOUR, OWNER))
        self.assertEqual(evidence["submitted"][6:8], ["d" * 64, "e" * 64], "the miner's report was not kept")
        self.assertEqual(self.lease(), (OWNER, -78, PROOF, START + HOUR, 0))
        self.assertEqual(self.rows("SELECT count(*) FROM compact_gold_reports"), [(0,)])
        self.assertEqual(self.rows("SELECT count(*) FROM compact_gold_assignments"), [(0,)])
        self.at(HOUR + 600)
        self.assertEqual(len(self.archived()), 1, "archived twice")

    def test_its_range_is_drawn_again(self):
        self.at(HOUR)
        self.assertEqual(self.draw(OTHER, 9), (77, NEW))
        self.assertEqual(self.archived(), [(PROOF, START + HOUR, NEW)])
        self.report(OTHER, NEW)  # the next miner's report is taken
        with self.assertRaisesRegex(InvalidScope, "reissued to a different lease"):
            self.report(OWNER, PROOF)

    def test_audited_ticket_stays_and_core_is_asked_once_per_chain(self):
        self.audited = {REQUEST}
        for after in (HOUR, HOUR + 10, 30 * HOUR):
            self.at(after)
        self.assertEqual(self.archived(), [])
        self.assertEqual(self.lease()[4], 1)
        self.assertEqual(self.calls.count("getpgnauditstate"), 1)
        self.head = {"genesis": GENESIS, "head_hash": "b" * 64, "head_height": 91, "ready": True}
        self.best[91] = "b" * 64  # one more block on the same chain: still settled, Core is not asked again
        self.at(31 * HOUR)
        self.assertEqual(self.calls.count("getpgnauditstate"), 1)
        self.assertEqual(self.archived(), [])
        self.best[90], self.best[91], self.audited = "9" * 64, "6" * 64, set()  # reorganized: the settlement left
        self.head = {"genesis": GENESIS, "head_hash": "8" * 64, "head_height": 92, "ready": True}
        self.at(32 * HOUR)
        self.assertEqual(self.calls.count("getpgnauditstate"), 2)
        self.assertEqual(self.archived(), [(PROOF, START + 32 * HOUR, None)])
        self.assertEqual(self.evidence()["deadline"], START + HOUR, "closing late moved the ticket's hour")

    def test_gold_in_a_block_of_the_best_chain_keeps_its_audits(self):
        self.best[80] = "b" * 64
        self.gold_block("b" * 64)
        for after in (HOUR, 2 * HOUR, 30 * HOUR):
            self.at(after)
        self.assertEqual(self.archived(), [])
        self.assertEqual(self.lease()[4], 1)
        self.assertEqual(self.rows("SELECT count(*) FROM compact_gold_reports"), [(1,)])

    def test_gold_only_on_an_abandoned_branch_goes_back(self):
        self.best[80] = "b" * 64
        self.gold_block("e" * 64)  # WIZZ's beta56 branch: heights 122 to 128, none in the best chain
        self.at(HOUR)
        self.assertEqual(self.archived(), [(PROOF, START + HOUR, None)])
        self.assertEqual(self.evidence()["submitted"][6:8], ["d" * 64, "e" * 64])
        self.assertEqual(self.rows("SELECT block,height FROM compact_gold_batches"), [("e" * 64, 80)],
                         "the trace of the first find on the abandoned branch was erased")

    def test_live_audit_dialogue_keeps_its_own_path(self):
        self.write("""INSERT INTO challenges (chain,request,head,owner,challenger,nonce,report,pledge,audit_deadline)
                      VALUES (?,?,?,?,?,?,?,?,?)""",
                   (GENESIS, REQUEST, TIP, OWNER, ISSUER, "f" * 64, "d" * 64, "p", START + HOUR))
        self.now = START + 2 * HOUR
        with closing(sqlite3.connect(self.database)) as db:
            self.assertEqual(self.tickets.close_unaudited_hours(db, self.gateway, self.head, GENESIS, self.now), [])
        self.assertNotIn("getpgnauditstate", self.calls)

    def test_core_unavailable_closes_nothing_and_issuance_goes_on(self):
        self.core_down = True
        self.assertEqual(self.at(HOUR), [])
        self.assertTrue(self.tickets.unaudited_hour_error)
        self.assertEqual(self.archived(), [])
        self.assertEqual(self.lease()[4], 1)
        self.core_down = False
        self.at(HOUR + 5)
        self.assertIsNone(self.tickets.unaudited_hour_error)
        self.assertEqual(self.archived(), [(PROOF, START + HOUR + 5, None)])

    def test_gold_published_by_another_node_keeps_its_audits(self):
        # This node never recorded the block, Core knows it: the ticket stays, like a Gold in a block.
        self.gateway.gold_lease_epoch_at = lambda head: SimpleNamespace(locator=lambda issuer, ordinal: (0, ordinal))
        self.lane = lambda terms: {"request_id": REQUEST, "published_gold_block": "b" * 64}
        self.at(2 * HOUR)
        self.at(3 * HOUR)
        self.assertEqual(self.archived(), [])
        self.assertEqual(self.calls.count("pgnpreviewticketlane"), 1, "asked again on the same chain")
        self.lane = lambda terms: {"request_id": REQUEST}  # a reorganization took that block away
        self.best[90] = "9" * 64
        self.head = {"genesis": GENESIS, "head_hash": "8" * 64, "head_height": 91, "ready": True}
        self.at(4 * HOUR)
        self.assertEqual(self.archived(), [(PROOF, START + 4 * HOUR, None)])

    def test_one_undecided_ticket_does_not_hold_up_the_others(self):
        other, proof = "9" * 64, lease_proof(START + 24 * HOUR, 78)
        self.write("""INSERT INTO work_epoch_leases (epoch,owner,client_round,ordinal,proof,genesis,anchor,issuer,
            request_id,expires,submitted,issued_time) VALUES (?,?,?,?,?,?,?,?,?,?,?,?)""",
                   (EPOCH, OTHER, 2, pack("<Q", 78), proof, GENESIS, GENESIS, ISSUER, other, START + 24 * HOUR, 1, START))
        self.gateway.gold_lease_epoch_at = lambda head: SimpleNamespace(locator=lambda issuer, ordinal: (0, ordinal))

        def lane(terms):
            if terms["lease_ordinal"] == 77:
                raise ConnectionError("lane unavailable")
            return {"request_id": other}

        self.lane = lane
        self.at(HOUR)
        self.assertEqual(self.archived(), [(proof, START + HOUR, None)])
        self.assertIn(REQUEST, self.tickets.unaudited_hour_error)
        self.assertEqual(self.lease()[4], 1, "an undecided ticket was given back")
        self.lane = lambda terms: {"request_id": REQUEST}
        self.at(HOUR + 30)
        self.assertEqual(sorted(self.archived()), sorted([(proof, START + HOUR, None), (PROOF, START + HOUR + 30, None)]))

    def test_issuer_without_the_early_audit_dialogue_is_unchanged(self):
        # Without the dialogue a staged report waits for its batch: this path does not apply.
        self.gateway.early_audit_challenges = None
        self.at(3 * HOUR)
        self.assertEqual(self.archived(), [])
        self.assertEqual(self.calls, [])


class Wizz7December(Issuer):
    """The WIZZ issuer at 19:38 on 7 December 2026, rebuilt from its database copy (tests/data)."""

    def setUp(self):
        super().setUp()
        self.fixture = json.loads(FIXTURE.read_text(encoding="utf-8"))
        shared = {key: self.fixture[key] for key in ("genesis", "anchor", "epoch", "issuer")}
        self.gateway.genesis = shared["genesis"]
        self.head = dict(self.fixture["head"], genesis=shared["genesis"], ready=True)
        self.audited = set(self.fixture["audited"])
        self.best = {int(height): block for height, block in self.fixture["best_chain"].items()}
        self.tickets = OpenTicketAssignments(self.database, SimpleNamespace(script=shared["issuer"]),
                                             clock=lambda: self.now)
        self.now = self.fixture["now"]
        with closing(sqlite3.connect(self.database)) as db, db:
            for table, rows in self.fixture["tables"].items():
                columns = [column[1] for column in db.execute(f"PRAGMA table_info({table})")]
                for row in rows:
                    row = {**{key: value for key, value in shared.items() if key in columns},
                           **{key: "" for key in ("root", "path", "signature") if key in columns}, **row}
                    if table == "work_epoch_leases":
                        row["ordinal"] = bytes.fromhex(row["ordinal"])
                    db.execute(f"INSERT INTO {table} ({','.join(row)}) VALUES ({','.join('?' for _ in row)})",
                               tuple(row.values()))

    def number(self, request):
        return self.fixture["ticket_numbers"].get(request)

    def test_the_22_tickets_go_back_and_nothing_else_moves(self):
        leases = "SELECT request_id,submitted FROM work_epoch_leases ORDER BY request_id"
        before = dict(self.rows(leases))
        closed = self.tickets.expire_audits(self.gateway, self.head, self.fixture["anchor"])
        self.assertEqual(closed, [], "an audit dialogue was expired")
        archived = {request for request, in self.rows(
            "SELECT request_id FROM expired_gold_reports WHERE json_extract(evidence,'$.reason')='report_without_audit'")}
        self.assertEqual(sorted(self.number(request) for request in archived),
                         [42, 69, 102, 189, 258, 268, 296, 310, 311, 342, 347, 362, 369, 370, 393, 394, 400, 417,
                          419, 430, 471, 479])
        after = dict(self.rows(leases))
        self.assertEqual({request for request in before if after[request] != before[request]}, archived)
        self.assertEqual(len(before), 240)
        self.assertEqual(sum(1 for request in after if request in self.audited and after[request] == 1), 216,
                         "a settled ticket was given back")
        kept = set(before) - archived - self.audited
        self.assertEqual(len(kept), 2, "Golds in a block of the best chain")
        for request in kept:
            blocks = self.rows("""SELECT b.height,b.block FROM compact_gold_batch_members m
                JOIN compact_gold_batches b USING(genesis,parent,winner) WHERE m.request_id=?""", (request,))
            self.assertTrue(any(self.best.get(height) == block for height, block in blocks))
        golds = {self.number(request): json.loads(evidence)["submitted"] for request, evidence in self.rows(
            "SELECT request_id,evidence FROM expired_gold_reports WHERE request_id IN (SELECT request_id "
            "FROM compact_gold_batch_members) AND json_extract(evidence,'$.reason')='report_without_audit'")}
        self.assertEqual(sorted(golds), [258, 268, 296, 417], "the four Golds of the abandoned branch")
        self.assertTrue(all(report and report[5].endswith("17b5f0") for report in golds.values()),
                        "the first finder's report was not kept")
        # The next pass on the same chain asks Core nothing more for the 216 settled tickets.
        asked = self.calls.count("getpgnauditstate")
        self.tickets.expire_audits(self.gateway, self.head, self.fixture["anchor"])
        self.assertEqual(self.calls.count("getpgnauditstate"), asked)

    @unittest.skipUnless(WIZZ_DB.is_file(), "the WIZZ database copy of 7 December is not on this computer")
    def test_whole_database_copy_releases_the_22_ranges(self):
        database = Path(self.database).with_name("wizz-copy.sqlite")
        with closing(sqlite3.connect(WIZZ_DB.resolve().as_uri() + "?mode=ro", uri=True)) as source, \
                closing(sqlite3.connect(database)) as target:
            source.backup(target)
        tickets = OpenTicketAssignments(database, SimpleNamespace(script=self.fixture["issuer"]), clock=lambda: self.now)
        with closing(sqlite3.connect(database)) as db:
            closed = tickets.close_unaudited_hours(db, self.gateway, self.head, self.fixture["anchor"], self.now)
            self.assertEqual(len(closed), 22, tickets.unaudited_hour_error)
            active = object.__new__(NativeActiveWork)
            active.scope = SimpleNamespace(epoch=self.fixture["epoch"], mtp=self.now - 3 * HOUR)
            active.authority = SimpleNamespace(script=self.fixture["issuer"])
            released = active._release_expired_reports(db)
            ordinals = {int.from_bytes(row[0], "little") for row in db.execute(
                f"SELECT ordinal FROM work_epoch_leases WHERE request_id IN ({','.join('?' for _ in closed)})", closed)}
            self.assertEqual(released & ordinals, ordinals, "a closed range stays out of the pool")
            self.assertEqual(active.deadline(db.execute("SELECT proof FROM work_epoch_leases WHERE request_id=?",
                                                        (closed[0],)).fetchone()[0]), 0)

    @unittest.skipUnless(WIZZ_DB.is_file(), "the WIZZ database copy of 7 December is not on this computer")
    def test_recovery_script_does_what_the_engine_does(self):
        """tools/horizon-work-recovery/report-without-audit/give_back_22.py, the one-time repair of the live issuer."""
        import importlib.util
        import io
        from contextlib import redirect_stdout
        script = Path(__file__).resolve().parents[1] / "tools/horizon-work-recovery/report-without-audit/give_back_22.py"
        spec = importlib.util.spec_from_file_location("give_back_22", script)
        tool = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(tool)
        folder = Path(self.database).parent
        by_hand, by_engine = folder / "publications.sqlite", folder / "engine.sqlite"
        for target in (by_hand, by_engine):
            if target.exists():
                target.unlink()
            with closing(sqlite3.connect(WIZZ_DB.resolve().as_uri() + "?mode=ro", uri=True)) as source, \
                    closing(sqlite3.connect(target)) as copy:
                source.backup(copy)
        leases = "SELECT request_id,owner,client_round,proof,expires,submitted FROM work_epoch_leases ORDER BY request_id"

        def state(path):
            with closing(sqlite3.connect(path)) as db:
                return [db.execute(sql).fetchall() for sql in (
                    leases, "SELECT request_id,lease_proof,expired_at,json_extract(evidence,'$.deadline'),"
                    "json_extract(evidence,'$.reason'),json_extract(evidence,'$.submitted') FROM expired_gold_reports "
                    "ORDER BY 1,2", "SELECT * FROM compact_gold_reports ORDER BY 2",
                    "SELECT * FROM compact_gold_assignments ORDER BY 2")]

        original = state(by_hand)
        run = lambda *arguments: mock.patch.object(sys, "argv", ["give_back_22.py", str(by_hand), *arguments])
        with run(), mock.patch.object(tool.time, "time", lambda: self.now), redirect_stdout(io.StringIO()) as out:
            tool.main()
        self.assertIn("22 to give back; not in the expected state, left alone: none", out.getvalue())
        self.assertEqual(state(by_hand), original, "the dry run wrote")
        with run("--apply"), mock.patch.object(tool.time, "time", lambda: self.now), redirect_stdout(io.StringIO()):
            tool.main()
        self.assertEqual(len(list(folder.glob("publications.avant-rendu-22-*.sqlite"))), 1, "no backup first")
        tickets = OpenTicketAssignments(by_engine, SimpleNamespace(script=self.fixture["issuer"]), clock=lambda: self.now)
        with closing(sqlite3.connect(by_engine)) as db:
            self.assertEqual(len(tickets.close_unaudited_hours(db, self.gateway, self.head, self.fixture["anchor"],
                                                               self.now)), 22)
        self.assertEqual(state(by_hand), state(by_engine), "the repair differs from the fixed engine")
        with closing(sqlite3.connect(by_hand)) as db:
            self.assertEqual(tickets.close_unaudited_hours(db, self.gateway, self.head, self.fixture["anchor"],
                                                           self.now), [], "the fixed engine would close them again")
        with run("--apply"), mock.patch.object(tool.time, "time", lambda: self.now + 60), \
                redirect_stdout(io.StringIO()) as out:
            tool.main()
        self.assertIn("0 to give back", out.getvalue())


if __name__ == "__main__":
    unittest.main(verbosity=1)
