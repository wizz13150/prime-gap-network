"""Write Robert's ranges_NNNN.sqlite and awards_YYYY.sqlite from accepted work.

The local Core supplies every validated range, owner, rosette and payment. Core
has already verified each block, so this only decodes what those blocks carry.
Counts per gap length never enter the chain: they come from the miner's retained
observations, or from the raw range reports of other miners. A range without
counts is listed as missing; it is never written as a range without gaps.
"""
from collections import Counter
from contextlib import closing
from datetime import datetime, timezone
from decimal import Decimal, localcontext
from hashlib import sha256
from pathlib import Path
import argparse
import json
import sqlite3
import struct
import sys

import horizon_scientific_gaps as science
from gold_chain_rules import rules_for
from horizon_core_rpc import CoreRpc
from horizon_gold_proof import compact, push
from horizon_gold_publications import Reader
from horizon_ticket_archive import load as completed_ticket
from pgn_paths import state_path

RANGE_SIZE = 250_000_000_000_000
RANGES_PER_FILE = 40_000
RANGE_ORIGIN = 0
SEGMENTS = 100  # Core PartitionCount: the hundredths a report commits
COIN_SCALE = 10**10
RED, BRONZE, SILVER, GOLD, QUADRIGANTIUM = range(5)
AWARD_COLOURS = dict(silver=SILVER, bronze=BRONZE, red=RED)
MAX_REPORTS = 64 * 2**20

COMMON = """
CREATE TABLE meta (k TEXT PRIMARY KEY, v TEXT NOT NULL) WITHOUT ROWID;
CREATE TABLE miner (id INTEGER PRIMARY KEY, nick TEXT NOT NULL UNIQUE CHECK(length(nick) = 12));
"""
DATE = """year INTEGER NOT NULL CHECK(year >= 2000),
  month INTEGER NOT NULL CHECK(month BETWEEN 1 AND 12),
  day INTEGER NOT NULL CHECK(day BETWEEN 1 AND 31)"""
RANGES = COMMON + f"""
CREATE TABLE range (range_no INTEGER PRIMARY KEY, start TEXT NOT NULL,
  miner INTEGER NOT NULL REFERENCES miner(id), {DATE});
CREATE TABLE gapcount (range_no INTEGER NOT NULL REFERENCES range(range_no), gap INTEGER NOT NULL,
  cnt INTEGER NOT NULL CHECK(cnt >= 1), PRIMARY KEY (range_no, gap)) WITHOUT ROWID;
"""
# Two limits of the specification are wider here, or real rows could not be
# stored: primes have 21 digits or more above 1.5e20 (29 at the chain's range
# limit), and a Quadrigantium pays 1171 coins within the XXXX.XXXXXXXXXX format.
AWARDS = COMMON + f"""
CREATE TABLE award (id INTEGER PRIMARY KEY, {DATE},
  miner INTEGER NOT NULL REFERENCES miner(id),
  rosette INTEGER NOT NULL CHECK(rosette BETWEEN 0 AND 4),
  coin INTEGER NOT NULL CHECK(coin BETWEEN 0 AND 99999999999999),
  gap INTEGER NOT NULL, prime TEXT NOT NULL CHECK(length(prime) BETWEEN 1 AND 29));
"""


class ChainChanged(RuntimeError):
    pass


def nick(script):
    """First 12 characters of the miner identity shown in Horizon's leaderboard."""
    return sha256(bytes.fromhex(script)).hexdigest()[:12]


def scientific(start):
    digits = str(start)
    mantissa = digits.rstrip("0")
    return mantissa[0] + ("." + mantissa[1:] if len(mantissa) > 1 else "") + f"e{len(digits) - 1}"


def utc_date(seconds):
    return datetime.fromtimestamp(seconds, timezone.utc).date()


# Chain decoding

def coinbase_outputs(raw):
    reader = Reader(raw)
    reader.take(4)
    if raw[4:6] == b"\0\1":
        reader.take(2)
    for _ in range(reader.count()):
        reader.take(36)
        reader.field(10_000)
        reader.take(4)
    return [(int.from_bytes(reader.take(8), "little"), reader.field(len(raw)))
            for _ in range(reader.count())]


def tagged(outputs, tag):
    prefix = b"\x6a" + push(tag)
    for _, script in outputs:
        if script.startswith(prefix):
            reader = Reader(script[len(prefix):])
            payload = reader.pushed()
            reader.end()
            return payload
    return None


def certified_gap(evidence):
    reader = Reader(evidence)
    reader.domain(b"PGN certified gap V" + (b"2" if evidence[19:20] == b"2" else b"1") + b"\0")
    return reader.integer(), reader.integer()


DUE_GOLD = b"PGN/DUE-GOLD-PAYMENT/1\0"  # a block that pays a Gold the chain owed (Core pgn/due_payments.h)


def gold_gap(payload):
    reader = Reader(payload)
    if payload.startswith(DUE_GOLD):
        reader.take(len(DUE_GOLD) + 32)
        found = reader.integer(), reader.integer()
        reader.end()
        return found
    membership = payload.startswith(b"PGN/SCIENCE-BLOCK/2\0")
    reader.domain(b"PGN/SCIENCE-BLOCK/2\0" if membership else b"PGN/SCIENCE-BLOCK/1\0")
    reader.take(64)
    reader.field(10_000)
    if membership:
        reader.take(48)
        reader.take(32 * reader.count())
    else:
        reader.field(len(payload))
        reader.take(4)
        reader.take(32 * reader.count())
        reader.take(8)
    evidence = reader.field(len(payload))
    reader.end()
    return certified_gap(evidence)


def rosette_claims(payload):
    """Yield the (request, lower prime, gap) of each near miss in a Gold block."""
    for request, lower, gap, _ in rosette_proofs(payload):
        yield request, lower, gap


def rosette_proofs(payload):
    """The same, with the place each near miss proves in its report: (segment index, siblings, segment, roots)."""
    reader = Reader(payload)
    combined = payload.startswith(b"PGN/GOLD-ROSETTE-CLAIMS/2\0")
    reader.domain(b"PGN/GOLD-ROSETTE-CLAIMS/2\0" if combined else b"PGN/GOLD-ROSETTE-CLAIMS/1\0")
    for _ in range(reader.count()):
        request = reader.take(32)[::-1].hex()
        index = int.from_bytes(reader.take(4), "little")
        reader.count()
        siblings = [reader.take(32) for _ in range(reader.count())]
        segment = reader.field(len(payload))
        lower, gap = certified_gap(reader.field(len(payload)))
        roots = (reader.take(32), reader.take(32)) if index >> 31 else None
        yield request, lower, gap, (index & 0x7fff_ffff, siblings, segment, roots)
    reader.end()


def in_report(proof, report):
    """True when a near miss proves its place in this report (Core verifySegment and CombinedGoldScientificRoot)."""
    def integer(value):
        raw = value.to_bytes((value.bit_length() + 7) // 8, "big")
        return compact(len(raw)) + raw

    index, siblings, segment, roots = proof
    expected = bytes.fromhex(report["details_root"])
    if roots is not None:
        if sha256(b"PGN/GOLD-SCIENTIFIC-ROOT/2\0" + roots[0] + roots[1]).digest() != expected:
            return False
        expected = roots[0]
    node = sha256(segment).digest()
    for sibling in siblings:
        pair = sibling + node if index % 2 else node + sibling
        node, index = sha256(b"PGN result node V1\0" + pair).digest(), index // 2
    identity = (bytes.fromhex(report["ticket"]) + integer(report["start"]) + integer(report["end"] - report["start"])
                + compact(SEGMENTS))
    return sha256(b"PGN range root V1\0" + identity + node).digest() == expected


def gap_identity(lower, gap):
    """Core's gap identity: it orders the claims that share a remainder."""
    encoded = b"PGN/UNAPPROVED/GLOBAL-GAP-FACT/1\0"
    for value in (lower, gap):
        raw = value.to_bytes((value.bit_length() + 7) // 8, "big")
        encoded += bytes([len(raw)]) + raw
    return sha256(encoded).digest()


def rosette(lower, gap, target_q16):
    """Colour of a near miss: one, two or three below its report's Gold target."""
    with localcontext() as context:
        context.prec = 60
        scaled = Decimal(gap * 65536) / Decimal(lower).ln()
    for below, colour in enumerate((SILVER, BRONZE, RED), 1):
        if target_q16 - below * 65536 <= scaled < target_q16:
            return colour
    raise ValueError("A rosette merit differs from its Gold target")


def reward_policy(genesis_outputs):
    payload = tagged(genesis_outputs, b"PGNTESTNET-REWARDS-1")
    if payload is None or len(payload) != 61 or payload[0] != 1:
        raise ValueError("This chain has no known reward policy")
    era, _, gold, silver, bronze, red, _, exceptional, target = struct.unpack("<IIqqqqqqI", payload[1:])
    return era, {GOLD: gold, SILVER: silver, BRONZE: bronze, RED: red}, exceptional, target


def read_reports(rpc):
    """Read every report of the current chain, with its range and both audits."""
    reports, tip, height = {}, None, 0
    while True:
        page = rpc.call("getpgnworkview", ["tickets", len(reports), 100])
        state = page["state"]
        if tip not in (None, state["bestblockhash"]):
            raise ChainChanged("A new block arrived during the export; try again")
        tip, height = state["bestblockhash"], state["height"]
        leases = {row["request"]: row for row in state["leases"]}
        audits = {row["request_id"]: row for row in page["audits"]}
        for row in page["reports"]:
            request = row["request_id"]
            # A ticket without a Gold is listed under its audit key, and leased under its own request.
            lease, audit = leases[row.get("ticket_request", request)], audits[request]
            jobs = audit["jobs"]
            validated = (row["state"] == "audits_passed" and row["scientific_accepted"] is True
                         and audit["audited"] is True
                         and [job["slot"] for job in jobs if job["state"] == "passed"] == [0, 1])
            # A report audited before its block keeps the target it was audited under.
            early = validated and {job["passed_height"] for job in jobs} == {row["height"]}
            reports[request] = dict(
                ticket=row["ticket"], owner=row["miner_script"], height=row["height"],
                target_height=jobs[0]["issued"] if early else row["height"],
                ticket_target=audit.get("ticket_target_q16"),  # the one of its start, once it judges the ticket's gaps
                start=int(lease["start"]), end=int(lease["end"]), validated=validated,
                **{name: source[name] for source, name in ((row, "ticket_request"), (audit, "details_root"))
                   if name in source})
        if len(page["reports"]) < 100:
            return reports, tip, height


def read_genesis(rpc):
    # Core does not serve the genesis coinbase as an ordinary transaction.
    return coinbase_outputs(bytes.fromhex(rpc.call("getblock", [rpc.genesis, 2])["tx"][0]["hex"]))


def read_block(rpc, height):
    block = rpc.call("getblock", [rpc.call("getblockhash", [height]), 1])
    raw = bytes.fromhex(rpc.call("getrawtransaction", [block["tx"][0], False, block["hash"]]))
    return block, coinbase_outputs(raw)


def read_awards(rpc, reports, height):
    """Read every Gold and paid rosette. Claims are paid by the following Gold block.

    The amounts are recomputed with Core's rule and must match the coinbase.
    """
    era, rewards, exceptional, exceptional_target = reward_policy(read_genesis(rpc))
    awards, times, targets = [], {}, {}
    payable_gaps_known = rules_for(rpc.genesis).payable_gaps_known
    pots, pending, golds = Counter(), [], 0
    tickets = {report["ticket_request"]: report for report in reports.values() if "ticket_request" in report}
    for at in range(1, height + 1):
        block, outputs = read_block(rpc, at)
        times[at], targets[at] = block["time"], block.get("merit_target_q16")
        proof = tagged(outputs, b"PGNPROOF-UNAPPROVED-1")
        if proof is None:
            continue
        grant = {colour: amount >> golds // era for colour, amount in rewards.items()}
        golds += 1
        payments = [(value, script.hex()) for value, script in outputs if not script.startswith(b"\x6a")]
        date = utc_date(block["time"])

        lower, gap = gold_gap(proof)
        with localcontext() as context:
            context.prec = 60
            record = Decimal(gap * 65536) / Decimal(lower).ln() >= exceptional_target
        value, winner = payments.pop(0)
        if record and value >= grant[GOLD] + exceptional:
            awards.append((date, winner, QUADRIGANTIUM, grant[GOLD] + exceptional, gap, lower))
        elif value >= grant[GOLD]:
            awards.append((date, winner, GOLD, grant[GOLD], gap, lower))
        else:
            raise ValueError(f"Block {at} pays less than its Gold award")

        if payable_gaps_known(block["time"]):
            # Core pays the rosettes of an audited report without a claim, in the very next block.
            pending += [(gap_identity(int(row["lower_prime"]), int(row["gap"])), AWARD_COLOURS[row["award"]], row["owner"],
                         int(row["gap"]), int(row["lower_prime"]))
                        for row in rpc.call("getpgnduepayments", [block["hash"]]) if row["award"] != "gold"]
        owed = Counter()
        for colour in (SILVER, BRONZE, RED):
            pots[colour] += grant[colour]
            claims = sorted(claim for claim in pending if claim[1] == colour)
            for index, (_, _, owner, claim_gap, prime) in enumerate(claims):
                coin = pots[colour] // len(claims) + (index < pots[colour] % len(claims))
                awards.append((date, owner, colour, coin, claim_gap, prime))
                owed[owner] += coin
            if claims:
                pots[colour] = 0
        if Counter((value, owner) for owner, value in owed.items()) - Counter(payments):
            raise ValueError(f"Block {at} rosette payments differ from its claims")

        pending = []
        payload = tagged(outputs, b"PGN-GOLD-ROSETTE-CLAIMS-1")
        for request, lower, gap, proof in rosette_proofs(payload) if payload else ():
            report, ticket = reports.get(request), tickets.get(request)
            # A ticket and a later Gold of another miner can share a request: the proof names the report, as in Core.
            if ticket is not None and (report is None or in_report(proof, ticket)):
                report = ticket
            if report is None:
                raise ValueError(f"Block {at} pays a rosette of an unknown report")
            colour = rosette(lower, gap, report["ticket_target"] or targets[report["target_height"]])
            pending.append((gap_identity(lower, gap), colour, report["owner"], gap, lower))
    return awards, times, len(pending)


# Counts per gap length

def retained_counts(folder):
    """Count one search's retained gaps; they must match its audited counts."""
    body = completed_ticket(folder)
    if body is None or "scientific_gap_archive" not in body or "scientific_finalization" in body:
        return None
    science.verify(folder, body["scientific_gap_archive"], body["configuration"])
    from export_gap_observations import rows
    counts, centiles = Counter(), Counter()
    for row in rows(folder, body["scientific_gap_archive"], body["configuration"]):
        if row[6] != 0:
            counts[row[2]] += 1
            centiles[row[4]] += 1
    computed = body["report"]["body"]
    if [str(centiles[index]) for index in range(100)] != computed["counts"]:
        raise ValueError("Retained gaps differ from the audited counts")
    return int(computed["start"]), counts, body["frame"].get("observed_utc")


def mined_date(folder, observed, recorded):
    """UTC day of the search. Each known time can only be later than its end."""
    times = [recorded]
    if observed:
        times.append(datetime.fromisoformat(observed).timestamp())
    if (folder / "report.json").is_file():
        times.append((folder / "report.json").stat().st_mtime)
    return utc_date(min(times))


def range_report(owner, start, date, counts):
    """One raw report in the specification's JSON form."""
    return dict(miner=nick(owner), start=scientific(start), date=date.strftime("%d/%m/%y"),
                counts=", ".join(f"{gap}:{count}" for gap, count in sorted(counts.items())),
                total_gaps=sum(counts.values()))


def checked_report(value):
    start = Decimal(value["start"])
    if not 0 < start < 2**128 or start % 1 or scientific(int(start)) != value["start"]:
        raise ValueError("A range start is not exact")
    if (int(start) - RANGE_ORIGIN) % RANGE_SIZE:
        raise ValueError("A range does not start on a multiple of its size")
    pairs = [pair.split(":") for pair in value["counts"].split(",") if pair.strip()]
    counts = {int(gap): int(count) for gap, count in pairs}
    if (len(counts) != len(pairs) or any(not 0 < number < 2**63 for pair in counts.items() for number in pair)
            or sum(counts.values()) != value.get("total_gaps", sum(counts.values()))):
        raise ValueError("A range report is truncated or has invalid counts")
    return int(start), counts, datetime.strptime(value["date"], "%d/%m/%y").date()


def collect_reports(reports, times, root, received=()):
    """Return raw reports for the validated ranges, and the ranges without counts."""
    validated = {row["start"]: row for row in reports.values() if row["validated"]}
    found, notes = {}, []
    for row in validated.values():
        if row["end"] - row["start"] != RANGE_SIZE or (row["start"] - RANGE_ORIGIN) % RANGE_SIZE:
            raise ValueError("A validated range is not one whole range")
        folder = root / "tickets" / row["ticket"] if root else None
        if folder is None or not folder.is_dir():
            continue
        try:
            result = retained_counts(folder)
        except (KeyError, OSError, ValueError) as error:
            notes.append(f"Range {scientific(row['start'])} was skipped: {error}")
            continue
        if result is None or result[0] != row["start"]:
            continue
        _, counts, observed = result
        date = mined_date(folder, observed, times[row["height"]])
        found[row["start"]] = range_report(row["owner"], row["start"], date, counts)
    for value in received:
        try:
            start = checked_report(value)[0]
        except (ArithmeticError, AttributeError, KeyError, TypeError, ValueError) as error:
            notes.append(f"A received range report was skipped: {error}")
            continue
        row = validated.get(start)
        if row is None or nick(row["owner"]) != value.get("miner"):
            notes.append(f"Range {value['start']} from {value.get('miner')} is not validated for this miner")
        elif start in found:
            if value != found[start]:
                notes.append(f"Range {value['start']} was reported twice; the first report is kept")
        else:
            found[start] = value
    missing = sorted(start for start in validated if start not in found)
    return [found[start] for start in sorted(found)], missing, notes


# SQLite files

def create(path, schema, journal):
    if path.exists():
        raise ValueError(f"{path.name} already exists; choose an empty folder")
    db = sqlite3.connect(path, isolation_level=None)
    db.execute("PRAGMA page_size = 4096")
    db.execute(f"PRAGMA journal_mode = {journal}")
    db.execute("PRAGMA foreign_keys = ON")
    db.executescript(schema)
    return db


def miner_id(db, name):
    db.execute("INSERT OR IGNORE INTO miner(nick) VALUES (?)", (name,))
    return db.execute("SELECT id FROM miner WHERE nick = ?", (name,)).fetchone()[0]


def write_ranges(folder, reports):
    files = {}
    for value in reports:
        start, counts, date = checked_report(value)
        number = (start - RANGE_ORIGIN) // RANGE_SIZE
        files.setdefault((number - 1) // RANGES_PER_FILE + 1, []).append((number, value, counts, date))
    written = []
    for file_no, rows in sorted(files.items()):
        path = folder / f"ranges_{file_no:04d}.sqlite"
        first = (file_no - 1) * RANGES_PER_FILE + 1
        last = first + RANGES_PER_FILE - 1
        with closing(create(path, RANGES, "WAL")) as db:
            smallest = min((gap for row in rows for gap in row[2]), default=950)
            db.executemany("INSERT INTO meta VALUES (?, ?)", [(key, str(value)) for key, value in (
                ("format_version", 1), ("file_no", file_no), ("range_size", RANGE_SIZE),
                ("ranges_per_file", RANGES_PER_FILE), ("range_origin", RANGE_ORIGIN),
                ("first_start", RANGE_ORIGIN + first * RANGE_SIZE),
                ("last_start", RANGE_ORIGIN + last * RANGE_SIZE),
                ("first_range_no", first), ("last_range_no", last), ("min_gap_reported", smallest))])
            for number, value, counts, date in rows:
                with db:
                    db.execute("BEGIN")
                    miner = miner_id(db, value["miner"])
                    db.execute("INSERT INTO range VALUES (?, ?, ?, ?, ?, ?)",
                               (number, value["start"], miner, date.year, date.month, date.day))
                    db.executemany("INSERT INTO gapcount VALUES (?, ?, ?)",
                                   [(number, gap, count) for gap, count in sorted(counts.items())])
            if len(rows) == RANGES_PER_FILE:
                db.execute("PRAGMA wal_checkpoint(TRUNCATE)")
                db.execute("PRAGMA journal_mode = DELETE")
                db.execute("VACUUM")
        written.append(path)
    return written


def write_awards(folder, awards):
    years = {}
    for award in awards:
        years.setdefault(award[0].year, []).append(award)
    written = []
    for year, rows in sorted(years.items()):
        path = folder / f"awards_{year}.sqlite"
        with closing(create(path, AWARDS, "OFF")) as db:
            db.execute("BEGIN")
            db.executemany("INSERT INTO meta VALUES (?, ?)", [
                ("format_version", "1"), ("coin_scale", str(COIN_SCALE)),
                ("rosette_map", "0=R,1=B,2=S,3=G,4=Q"), ("gap_expected", "1130-3000")])
            for date, owner, colour, coin, gap, prime in rows:
                db.execute("INSERT INTO award(year, month, day, miner, rosette, coin, gap, prime)"
                           " VALUES (?, ?, ?, ?, ?, ?, ?, ?)",
                           (date.year, date.month, date.day, miner_id(db, nick(owner)), colour, coin, gap, str(prime)))
            db.execute("COMMIT")
            db.execute("VACUUM")
        written.append(path)
    return written


def export(rpc, root, folder, received=()):
    """Write both formats, the raw range reports and a summary into a folder."""
    for attempt in range(3):
        try:
            reports, tip, height = read_reports(rpc)
            awards, times, unpaid = read_awards(rpc, reports, height)
            if rpc.call("getblockhash", [height]) != tip:
                raise ChainChanged("The chain changed during the export; try again")
            break
        except ChainChanged:
            if attempt == 2:
                raise
    ranges, missing, notes = collect_reports(reports, times, root, received)
    folder = Path(folder)
    written = write_ranges(folder, ranges) + write_awards(folder, awards)
    raw = folder / "range-reports.jsonl"
    raw.write_bytes("".join(json.dumps(value) + "\n" for value in ranges).encode())
    owners = {row["start"]: nick(row["owner"]) for row in reports.values() if row["validated"]}
    summary = dict(
        schema="PGN_RANGE_AWARD_FILES_V1", genesis=rpc.genesis, tip=tip, height=height,
        validated_ranges=len(owners), ranges_written=len(ranges), awards_written=len(awards),
        rosettes_awaiting_payment=unpaid,
        ranges_without_counts=[dict(miner=owners[start], start=scientific(start)) for start in missing],
        notes=notes)
    (folder / "summary.json").write_bytes((json.dumps(summary, indent=2) + "\n").encode())
    return written + [raw, folder / "summary.json"], summary


def open_rpc(profile):
    profile = Path(profile)
    if profile.stat().st_size > 32768:
        raise ValueError("Core profile exceeds its byte budget")
    value = json.loads(profile.read_bytes())
    rpc = CoreRpc(value["rpc_port"], Path(value["data_directory"]) / "testnet/.cookie", value["genesis_hash"], "")
    rpc.verify()
    return rpc


def read_received(paths):
    for path in paths:
        if path.stat().st_size > MAX_REPORTS:
            raise ValueError("Range reports exceed their byte budget")
        for line in path.read_text("utf-8").splitlines():
            if line.strip():
                yield json.loads(line)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--profile", required=True, type=Path, help="Local Core profile (wallet-core.json)")
    parser.add_argument("--state-root", type=Path, help="Mining folder that contains tickets")
    parser.add_argument("--reports", action="append", type=Path, default=[],
                        help="range-reports.jsonl received from another miner; may be repeated")
    parser.add_argument("--output", required=True, type=Path, help="Existing empty folder")
    args = parser.parse_args(argv)
    rpc = open_rpc(args.profile)
    try:
        root = state_path(args.state_root) if args.state_root else None
        _, summary = export(rpc, root, args.output, read_received(args.reports))
    finally:
        rpc.cancel_all()
    print(json.dumps(summary))
    return 0


if __name__ == "__main__":
    project = Path(__file__).resolve().parents[3]
    sys.path[:0] = [str(project / "tools"), str(project / "src/protocol")]
    raise SystemExit(main())
