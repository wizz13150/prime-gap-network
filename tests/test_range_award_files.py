"""Robert's SQLite files: exact format, accepted work only and nothing invented."""
from contextlib import closing
from datetime import date
from decimal import Decimal
from pathlib import Path
from unittest.mock import patch
import json
import sqlite3
import struct
import sys
import tempfile
from types import SimpleNamespace
import unittest
import zipfile

P = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(P / "tools"), str(P / "src/engine/runtime_host"), str(P / "src/protocol"), str(P / "src/engine/gold"), str(P / "tests")]
import horizon_range_awards as files
import horizon_result_export
from horizon_gold_proof import compact, push
import test_gap_observation_export as source

GENESIS = source.GENESIS
COIN = files.COIN_SCALE
ORIGIN = 150 * 10**18
ALICE, BOB = "0014" + "a1" * 20, "0014" + "b2" * 20
TARGET = 55 * 65536 // 2
PRIME = ORIGIN + 12345


def script(tag, payload):
    return b"\x6a" + push(tag) + push(payload)


def field(value):
    return compact(len(value)) + value


def certified(lower, gap):
    raw = [number.to_bytes((number.bit_length() + 7) // 8, "big") for number in (lower, gap)]
    return b"PGN certified gap V2\0" + b"".join(map(field, raw)) + b"rest"


def gold(gap):
    return script(b"PGNPROOF-UNAPPROVED-1", b"PGN/SCIENCE-BLOCK/1\0" + bytes(64) + field(b"s") + field(b"g")
                  + bytes(4) + compact(1) + bytes(32) + bytes(8) + field(certified(PRIME, gap)))


def rosettes(*claims):
    body = b"".join(bytes.fromhex(request)[::-1] + (1 << 31).to_bytes(4, "little") + compact(0) + compact(1)
                    + bytes(32) + field(b"s") + field(certified(lower, gap)) + bytes(64)
                    for request, lower, gap in claims)
    return script(b"PGN-GOLD-ROSETTE-CLAIMS-1", b"PGN/GOLD-ROSETTE-CLAIMS/2\0" + compact(len(claims)) + body)


def coinbase(*outputs):
    raw = bytes(4) + b"\0\1" + compact(1) + bytes(36) + field(b"c") + bytes(4) + compact(len(outputs))
    for value, target in outputs:
        raw += value.to_bytes(8, "little") + field(target if type(target) is bytes else bytes.fromhex(target))
    return (raw + bytes(8)).hex()


class Rpc:
    """Two validated ranges; block 2 pays the rosettes claimed by block 1."""
    genesis = GENESIS

    def __init__(self):
        policy = struct.pack("<BIIqqqqqqI", 1, 1000, 10, 171 * COIN, 32 * COIN, 24 * COIN, 8 * COIN,
                             750 * COIN, 1000 * COIN, 40 * 65536)
        # ln(1.5e20) is about 46.46: merits 27.12 (S), 26.26 (B, B) and 24.97 (R).
        claims = rosettes(("1" * 64, PRIME + 2, 1260), ("1" * 64, PRIME + 4, 1220),
                          ("2" * 64, PRIME + 6, 1220), ("2" * 64, PRIME + 8, 1160))
        self.blocks = [
            coinbase((0, script(b"PGNTESTNET-REWARDS-1", policy))),
            coinbase((0, gold(1300)), (0, claims), (171 * COIN, ALICE)),
            coinbase((0, gold(1900)), (1171 * COIN, BOB), (88 * COIN, ALICE), (40 * COIN, BOB)),
        ]
        self.reports = [("1" * 64, "3" * 64, ALICE, ORIGIN), ("2" * 64, "4" * 64, BOB, ORIGIN + files.RANGE_SIZE)]

    def call(self, method, params=()):
        if method == "getblockhash":
            return f"hash{params[0]}" if params[0] else GENESIS
        if method == "getblock":
            if params == [GENESIS, 2]:
                return dict(tx=[dict(hex=self.blocks[0])])
            height = int(params[0][4:])
            return dict(hash=params[0], tx=[f"tx{height}"], time=1796443977 + height * 86400, merit_target_q16=TARGET)
        if method == "getrawtransaction":
            return self.blocks[int(params[0][2:])]
        assert method == "getpgnworkview"
        return dict(
            state=dict(bestblockhash="hash2", height=2, leases=[
                dict(request=request, start=str(start), end=str(start + files.RANGE_SIZE))
                for request, _, _, start in self.reports]),
            reports=[dict(request_id=request, ticket=ticket, miner_script=owner, height=1,
                          state="audits_passed", scientific_accepted=True)
                     for request, ticket, owner, _ in self.reports],
            audits=[dict(request_id=request, audited=True, jobs=[
                dict(slot=slot, state="passed", passed_height=1, issued=1) for slot in (0, 1)])
                for request, *_ in self.reports])

    def verify(self):
        pass

    def cancel_all(self):
        pass


def report(owner, start, counts):
    return files.range_report(owner, start, date(2026, 12, 4), counts)


class RangeAwardFileTests(unittest.TestCase):
    ticket = source.GapObservationExportTests.ticket
    write_compact = source.GapObservationExportTests.write_compact

    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.output = self.root / "out"
        self.output.mkdir()
        self.rpc = Rpc()

    def query(self, name, sql):
        with closing(sqlite3.connect(self.output / name)) as db:
            return db.execute(sql).fetchall()

    def test_awards_match_the_coins_paid_by_the_chain(self):
        _, summary = files.export(self.rpc, None, self.output)
        self.assertEqual((summary["awards_written"], summary["rosettes_awaiting_payment"]), (6, 0))
        rows = self.query("awards_2026.sqlite", "SELECT nick,rosette,coin,gap,prime,year,month,day FROM award"
                          " JOIN miner ON miner.id=miner ORDER BY award.id")
        day = lambda height: (2026, 12, 5 + height)
        a, b = files.nick(ALICE), files.nick(BOB)
        self.assertEqual(rows[0], (a, files.GOLD, 171 * COIN, 1300, str(PRIME), *day(1)))
        # Block 2 carries the pots of two Gold blocks, and a Quadrigantium is one row.
        self.assertEqual(rows[1], (b, files.QUADRIGANTIUM, 1171 * COIN, 1900, str(PRIME), *day(2)))
        self.assertEqual(set(rows[2:]), {
            (a, files.SILVER, 64 * COIN, 1260, str(PRIME + 2), *day(2)),
            (a, files.BRONZE, 24 * COIN, 1220, str(PRIME + 4), *day(2)),
            (b, files.BRONZE, 24 * COIN, 1220, str(PRIME + 6), *day(2)),
            (b, files.RED, 16 * COIN, 1160, str(PRIME + 8), *day(2))})
        self.assertEqual({len(row[4]) for row in rows}, {21})
        self.assertEqual(dict(self.query("awards_2026.sqlite", "SELECT * FROM meta")), dict(
            format_version="1", coin_scale="10000000000", rosette_map="0=R,1=B,2=S,3=G,4=Q",
            gap_expected="1130-3000"))

    def test_payments_that_differ_from_the_claims_are_refused(self):
        self.rpc.blocks[2] = coinbase((0, gold(1300)), (171 * COIN, BOB), (87 * COIN, ALICE), (41 * COIN, BOB))
        with self.assertRaisesRegex(ValueError, "payments differ"):
            files.export(self.rpc, None, self.output)
        self.assertEqual(list(self.output.iterdir()), [])

    def test_gold_and_rosettes_owed_by_the_chain_are_read_without_a_claim(self):
        numbers = b"".join(field(number.to_bytes((number.bit_length() + 7) // 8, "big")) for number in (PRIME, 1300))
        payload = files.DUE_GOLD + bytes(32) + numbers
        self.rpc.blocks[1] = coinbase((0, gold(1300)), (171 * COIN, ALICE))
        self.rpc.blocks[2] = coinbase((0, script(b"PGNPROOF-UNAPPROVED-1", payload)), (171 * COIN, BOB), (64 * COIN, ALICE))
        owed = dict(hash1=[], hash2=[
            dict(award="gold", request_id="2" * 64, owner=BOB, lower_prime=str(PRIME), gap="1300"),
            dict(award="silver", request_id="1" * 64, owner=ALICE, lower_prime=str(PRIME + 2), gap="1260")])
        original = self.rpc.call
        self.rpc.call = lambda method, params=(): (owed[params[0]] if method == "getpgnduepayments"
                                                   else original(method, params))
        with patch.object(files, "rules_for", lambda chain: SimpleNamespace(payable_gaps_known=lambda at: True)):
            files.export(self.rpc, None, self.output)
        rows = self.query("awards_2026.sqlite", "SELECT nick,rosette,coin,gap,prime FROM award"
                          " JOIN miner ON miner.id=miner ORDER BY award.id")
        a, b = files.nick(ALICE), files.nick(BOB)
        self.assertEqual(rows, [(a, files.GOLD, 171 * COIN, 1300, str(PRIME)), (b, files.GOLD, 171 * COIN, 1300, str(PRIME)),
                                (a, files.SILVER, 64 * COIN, 1260, str(PRIME + 2))])
        with self.assertRaises(ValueError):
            files.gold_gap(payload + b"\0")

    def test_claims_of_the_last_block_wait_for_their_payment(self):
        self.rpc.blocks[2] = self.rpc.blocks[1]
        self.rpc.blocks[1] = coinbase((0, gold(1300)), (171 * COIN, ALICE))
        _, summary = files.export(self.rpc, None, self.output)
        self.assertEqual((summary["awards_written"], summary["rosettes_awaiting_payment"]), (2, 4))

    def test_remainder_follows_the_core_order_without_losing_a_unit(self):
        claims = [("1" * 64, PRIME + 2 * index, 1260) for index in range(3)]
        first = min(claims, key=lambda claim: files.gap_identity(*claim[1:]))
        total = 64 * COIN
        self.assertTrue(total % 3)
        self.rpc.blocks[1] = coinbase((0, gold(1300)), (0, rosettes(*claims)), (171 * COIN, ALICE))
        self.rpc.blocks[2] = coinbase((0, gold(1300)), (171 * COIN, BOB), (total, ALICE))
        files.export(self.rpc, None, self.output)
        rows = self.query("awards_2026.sqlite", "SELECT prime,coin FROM award WHERE rosette=2")
        self.assertEqual(sum(coin for _, coin in rows), total)
        self.assertEqual([prime for prime, coin in rows if coin == total // 3 + 1], [str(first[1])])

    def test_ranges_follow_the_specification(self):
        received = [report(BOB, ORIGIN + files.RANGE_SIZE, {976: 3, 1244: 15}), report(ALICE, ORIGIN, {})]
        _, summary = files.export(self.rpc, None, self.output, received)
        self.assertEqual((summary["ranges_written"], summary["ranges_without_counts"]), (2, []))
        self.assertEqual(self.query("ranges_0015.sqlite", "SELECT range_no,start,year,month,day FROM range"),
                         [(600000, "1.5e20", 2026, 12, 4)])
        self.assertEqual(self.query("ranges_0015.sqlite", "SELECT * FROM gapcount"), [])
        name = "ranges_0016.sqlite"
        self.assertEqual(self.query(name, "SELECT range_no,start,nick FROM range JOIN miner ON miner.id=miner"),
                         [(600001, "1.5000025e20", files.nick(BOB))])
        self.assertEqual(self.query(name, "SELECT * FROM gapcount"), [(600001, 976, 3), (600001, 1244, 15)])
        self.assertEqual(dict(self.query(name, "SELECT * FROM meta")), dict(
            format_version="1", file_no="16", range_size="250000000000000", ranges_per_file="40000",
            range_origin="0", first_start="150000250000000000000", last_start="160000000000000000000",
            first_range_no="600001", last_range_no="640000", min_gap_reported="976"))
        self.assertEqual(self.query(name, "PRAGMA journal_mode"), [("wal",)])
        self.assertEqual(self.query(name, "PRAGMA page_size"), [(4096,)])
        lines = (self.output / "range-reports.jsonl").read_text().splitlines()
        self.assertEqual([json.loads(line) for line in lines], received[::-1])

    def test_example_of_the_specification(self):
        files.write_ranges(self.output, [dict(miner="AbcdEfghIjkl", start="2.5e14", date="03/12/26",
                                             counts="1244:15, 1246:21", total_gaps=36)])
        self.assertEqual(self.query("ranges_0001.sqlite", "SELECT * FROM range"), [(1, "2.5e14", 1, 2026, 12, 3)])
        self.assertEqual(self.query("ranges_0001.sqlite", "SELECT * FROM gapcount"), [(1, 1244, 15), (1, 1246, 21)])

    def test_a_range_without_counts_is_missing_rather_than_empty(self):
        _, summary = files.export(self.rpc, None, self.output, [report(ALICE, ORIGIN, {976: 1})])
        self.assertEqual(summary["ranges_without_counts"], [dict(miner=files.nick(BOB), start="1.5000025e20")])
        self.assertFalse((self.output / "ranges_0016.sqlite").exists())

    def test_foreign_duplicate_and_damaged_reports_are_noted(self):
        good = report(ALICE, ORIGIN, {976: 1})
        received = [good, report(ALICE, ORIGIN, {976: 2}), report(BOB, ORIGIN, {976: 2}),
                    report(ALICE, ORIGIN + 10 * files.RANGE_SIZE, {976: 1}), dict(good, total_gaps=2),
                    dict(good, start="1e999999999"), dict(miner="x")]
        _, summary = files.export(self.rpc, None, self.output, received)
        self.assertEqual(len(summary["notes"]), 6)
        self.assertEqual(self.query("ranges_0015.sqlite", "SELECT * FROM gapcount"), [(600000, 976, 1)])

    def test_only_two_passed_audits_validate_a_range(self):
        original = self.rpc.call

        def call(method, params=()):
            page = original(method, params)
            if method == "getpgnworkview":
                page["audits"][0]["jobs"][1]["state"] = "assigned"
            return page
        self.rpc.call = call
        reports, _, _ = files.read_reports(self.rpc)
        self.assertEqual([row["validated"] for row in reports.values()], [False, True])

    def test_a_report_without_gold_is_read_under_its_audit_key(self):
        # lot131b-4h, 18 Dec 2026: the export stopped with a KeyError on such a report.
        original = self.rpc.call

        def call(method, params=()):
            page = original(method, params)
            if method == "getpgnworkview":
                row = page["reports"][0]
                row["ticket_request"], row["request_id"] = row["request_id"], "audit-key"
                page["audits"][0]["request_id"] = "audit-key"
            return page
        self.rpc.call = call
        reports, _, _ = files.read_reports(self.rpc)
        self.assertIn("audit-key", reports)
        self.assertEqual(reports["audit-key"]["start"], self.rpc.reports[0][3])

    def test_retained_gaps_must_match_the_audited_counts(self):
        folder, body, _ = self.ticket(count=11)
        start, counts, _ = files.retained_counts(folder)
        self.assertEqual((start, counts), (int(body["configuration"]["start"]), {2000: 11}))
        body["report"]["body"]["counts"][:2] = ["10", "1"]
        body["report"]["sha256"] = files.sha256(files.science.canonical(body["report"]["body"])).hexdigest()
        self.write_compact(folder, body)
        with self.assertRaisesRegex(ValueError, "audited counts"):
            files.retained_counts(folder)

    def test_existing_export_button_carries_both_files(self):
        state = self.root / "light-worker"
        (state / "range-reports").mkdir(parents=True)
        (state / "range-reports/alice.jsonl").write_text(json.dumps(report(ALICE, ORIGIN, {976: 1})) + "\n")
        target = self.output / "results.zip"
        with patch.object(files, "open_rpc", return_value=self.rpc):
            horizon_result_export.export(state, GENESIS, target, self.root / "wallet-core.json")
        with zipfile.ZipFile(target) as package:
            self.assertLessEqual({"range-awards/ranges_0015.sqlite", "range-awards/awards_2026.sqlite",
                                  "range-awards/range-reports.jsonl", "range-awards/summary.json"},
                                 set(package.namelist()))

    def test_scientific_notation_is_exact(self):
        for start in (files.RANGE_SIZE, ORIGIN, ORIGIN + files.RANGE_SIZE, 160 * 10**18, 10**20):
            self.assertEqual(int(Decimal(files.scientific(start))), start)
        self.assertEqual(files.scientific(files.RANGE_SIZE), "2.5e14")

    def test_tagged_payload_reads_every_push_and_refuses_other_opcodes(self):
        tag = b"PGN-GOLD-ROSETTE-CLAIMS-1"
        for payload in (b"", b"\xab" * 75, b"\xcd" * 76, b"\xef" * 300, b"\x5a" * 70000):
            self.assertEqual(files.tagged([(0, b"\x6a" + push(tag) + push(payload))], tag), payload)
        self.assertIsNone(files.tagged([(0, b"\x6a" + push(b"OTHER") + push(b"\xab"))], tag))
        for damaged in (b"\x4f", b"\x51\xab", b"\xff", b"\x4c", b"\x05\xab", push(b"\xab") + b"\xcd"):
            with self.subTest(damaged.hex()), self.assertRaises(ValueError):
                files.tagged([(0, b"\x6a" + push(tag) + damaged)], tag)


if __name__ == "__main__":
    unittest.main()
