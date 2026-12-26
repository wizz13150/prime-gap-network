"""Coherent historical audited tickets and scientific awards from local Core."""
from collections import defaultdict
from dataclasses import dataclass
from datetime import datetime, timezone
from decimal import Decimal, localcontext
from http.client import HTTPException
import re

from extra_corpus_store import ReportIdentity
from gold_chain_rules import rules_for
from horizon_gold_publications import Reader
from horizon_range_awards import (
    AWARD_COLOURS, DUE_GOLD, coinbase_outputs, gold_gap, in_report, rosette,
    rosette_proofs, tagged,
)


_HASH = re.compile(r"[0-9a-f]{64}")
_SCRIPT = re.compile(r"(?:[0-9a-f]{2})+")
_DECIMAL = re.compile(r"0|[1-9][0-9]{0,38}")
_COLOUR = {colour: name for name, colour in AWARD_COLOURS.items()}


class ScanIncomplete(RuntimeError):
    """Keep the previous complete inventory."""


def _require(condition, detail):
    if not condition:
        raise ScanIncomplete(detail)


def _hash(value):
    _require(isinstance(value, str) and _HASH.fullmatch(value) and int(value, 16), "Invalid chain identity")
    return value


def _script(value):
    _require(isinstance(value, str) and len(value) <= 20_000 and _SCRIPT.fullmatch(value), "Invalid owner script")
    return value


def _number(value, minimum=0, maximum=(1 << 31) - 1):
    _require(type(value) is int and minimum <= value <= maximum, "Invalid chain number")
    return value


def _decimal(value):
    _require(isinstance(value, str) and _DECIMAL.fullmatch(value), "Invalid decimal chain field")
    return int(value)


def _indexed(rows, key, size):
    _require(isinstance(rows, list) and len(rows) == size, "Incomplete ticket page")
    result = {key(row): row for row in rows}
    _require(len(result) == size, "Duplicate ticket page entry")
    return result


@dataclass(frozen=True)
class ChainReport:
    identity: ReportIdentity
    start: int
    end: int
    inclusion_block: str | None
    inclusion_height: int | None
    ticket_number: int
    metadata: dict


@dataclass(frozen=True)
class Inventory:
    tip: str
    height: int
    reports: dict
    events: tuple

    def is_current(self, rpc):
        """A child tip still contains this inventory's validated branch."""
        try:
            return rpc.call("getblockhash", [self.height]) == self.tip
        except (HTTPException, OSError, RuntimeError, TypeError, ValueError):
            return False


def _lease_key(row):
    return (_hash(row["request"]), _script(row["miner_script"]), _hash(row["report_root"]),
            _number(row["settlement_height"], 1))


def _ticket(genesis, height, row, audit, lease):
    key = _hash(row["request_id"])
    physical = _hash(row.get("ticket_request", key))
    owner, a2 = _script(row["miner_script"]), _hash(row["report_root"])
    settled, block = _number(row["height"], 1, height), _hash(row["block"])
    gold = row["gold"]
    _require(type(gold) is bool and gold == (key == physical) and lease["gold"] is gold and
             row["state"] == lease["state"] == "audits_passed" and row["scientific_accepted"] is True and
             audit["audited"] is True and audit.get("ticket_request", key) == physical and
             audit.get("certified_owner", owner) == owner and audit.get("certified_report", a2) == a2,
             "Audited report or lease identity differs")
    jobs = _indexed(audit["jobs"], lambda job: _number(job["slot"], 0, 1), 2)
    audits = []
    for slot in (0, 1):
        job = jobs[slot]
        passed = _number(job["passed_height"], 1, settled)
        _require(job["state"] == "passed", "An audit is unconfirmed")
        audits.append(dict(slot=slot, owner=_script(job["actor"]), height=passed))
    _require(max(job["height"] for job in audits) == settled, "Wrong settlement block")
    start, end = _decimal(lease["start"]), _decimal(lease["end"])
    number = _decimal(lease["ticket_number"])
    _require(start < end and 0 < number < 1 << 64, "Invalid ticket bounds")
    placed = row["deposit_block"]
    placed_at = row["deposit_height"]
    if placed is None:
        _require(placed_at is None, "Incomplete deposit location")
    else:
        placed = _hash(placed)
        placed_at = _number(placed_at, 1, settled)
    commitment_at = _number(row.get("commitment_height", settled), 1, settled)
    for slot in (0, 1):
        _number(jobs[slot]["issued"], 1, audits[slot]["height"])
    identity = ReportIdentity(genesis, physical, owner, a2)
    report = ChainReport(identity, start, end, placed, placed_at, number, dict(
        start=str(start), end=str(end), threshold=21, date=None, miner=owner,
        auditors=[job["owner"] for job in audits], version=None,
    ))
    event = dict(ticket_number=number, audit_request=key, height=settled, block=block, gold=gold,
                 inclusion_block=placed, inclusion_height=placed_at, audits=audits, golds=[], rosettes=[])
    award = dict(ticket=_hash(row["ticket"]), start=start, end=end, details_root=_hash(audit["details_root"]),
                 target=(row.get("rosette_target_numerator"), row.get("rosette_target_denominator")),
                 earliest=placed_at or commitment_at)
    return report, event, award


def _page(rpc, genesis, page_size):
    tip = height = count = None
    offset = 0
    while True:
        page = rpc.call("getpgnworkview", ["tickets", offset, page_size, None, True])
        _require(page["schema"] == "PGN_WORK_VIEW_V1" and page.get("corpus") is True and
                 page["kind"] == "tickets" and page["offset"] == offset and page["limit"] == page_size
                 and "request_id" not in page, "Unexpected ticket page")
        state = page["state"]
        anchor = _hash(state["bestblockhash"]), _number(state["height"]), _number(state["active_lease_count"])
        _require(state["genesis"] == genesis and state["lease_offset"] == offset, "Ticket page position differs")
        if tip is None:
            tip, height, count = anchor
        _require(anchor == (tip, height, count), "The tip or ticket count changed during paging")
        size = min(page_size, count - offset)
        reports = _indexed(page["reports"], lambda row: _hash(row["request_id"]), size)
        audits = _indexed(page["audits"], lambda row: _hash(row["request_id"]), size)
        leases = _indexed(state["leases"], _lease_key, size)
        _require(reports.keys() == audits.keys(), "Mismatched report and audit pages")
        yield tip, height, tuple(
            _ticket(genesis, height, row, audits[key], leases[
                (row.get("ticket_request", key), row["miner_script"], row["report_root"], row["height"])
            ]) for key, row in reports.items()
        )
        offset += size
        if offset == count:
            break


def _one(options):
    """Multiple chain events of one report share the same scientific owner."""
    options = list(options)
    _require(len({report.identity for report, _, _ in options}) <= 1, "Ambiguous scientific award report")
    return max(options, key=lambda row: row[1]["height"], default=None)


def _winning(payload):
    reader = Reader(payload)
    reader.domain(b"PGN/SCIENCE-BLOCK/2\0" if payload.startswith(b"PGN/SCIENCE-BLOCK/2\0")
                  else b"PGN/SCIENCE-BLOCK/1\0")
    return reader.take(32)[::-1].hex(), reader.take(32).hex()


def _read_awards(rpc, genesis, tip, height, entries, previous):
    rules = rules_for(genesis)
    by_request, anchors = defaultdict(list), {}
    dated_events = defaultdict(list)
    prior_height = 0
    prior_rows = {}
    if previous is not None and previous.is_current(rpc):
        prior_height = min(height, previous.height)
        prior_rows = {(identity, event["audit_request"], event["block"]): event
                      for identity, event in previous.events}
    first = prior_height + 1
    for report, event, scientific in entries:
        by_request[report.identity.physical_request].append((report, event, scientific))
        for at, block in ((event["height"], event["block"]), (report.inclusion_height, report.inclusion_block)):
            if block is not None:
                _require(anchors.setdefault(at, block) == block, "Contradictory block location")
        old = prior_rows.get((report.identity, event["audit_request"], event["block"]))
        if old is not None:
            for kind in ("golds", "rosettes"):
                event[kind].extend(old[kind])
        else:
            first = min(first, scientific["earliest"])
        if old is not None and "audit_date" in old:
            event["audit_date"] = old["audit_date"]
        else:
            # Backfill inventories created before audit dates were stored. The
            # award scan already visits the relevant blocks for new events.
            first = min(first, event["height"])
            dated_events[event["height"]].append(event)
    block_hash = tip
    if not entries:
        return
    for at in range(height, first - 1, -1):
        _require(anchors.get(at, block_hash) == block_hash, "A ticket event is on another branch")
        block = rpc.call("getblock", [block_hash, 1])
        _require(block["hash"] == block_hash and block["height"] == at, "A block of the inventory is unavailable")
        _number(block["confirmations"], 1)
        if at in dated_events:
            timestamp = block.get("time")
            date = (datetime.fromtimestamp(timestamp, timezone.utc).date().isoformat()
                    if type(timestamp) is int and 0 <= timestamp < 1 << 32 else None)
            for event in dated_events[at]:
                event["audit_date"] = date
        parent = _hash(block["previousblockhash"])
        outputs = coinbase_outputs(bytes.fromhex(rpc.call("getrawtransaction", [block["tx"][0], False, block_hash])))
        proof = tagged(outputs, b"PGNPROOF-UNAPPROVED-1")
        deferred = rpc.call("getpgnduepayments", [block_hash]) if rules.payable_gaps_from else ()
        _require(isinstance(deferred, (list, tuple)), "Deferred award view is unavailable")
        for due in deferred:
            colour, request = due["award"], _hash(due["request_id"])
            owner, lower, gap = _script(due["owner"]), _decimal(due["lower_prime"]), _decimal(due["gap"])
            _require(colour == "gold" or colour in AWARD_COLOURS, "Unknown deferred award")
            target = _one(row for row in by_request[request] if row[0].identity.owner == owner
                          and row[1]["height"] < at and row[0].start <= lower < row[0].end)
            _require(target is not None, "Deferred award has no audited report")
            _append_award(target[1], colour, lower, gap, at, block_hash, "deferred")
        if proof is not None and not proof.startswith(DUE_GOLD):
            request, root = _winning(proof)
            winner = next((script.hex() for _, script in outputs if not script.startswith(b"\x6a")), None)
            target = _one(row for row in by_request[request] if row[2]["details_root"] == root
                          and row[0].identity.owner == winner and row[1]["gold"] and row[2]["earliest"] <= at)
            if target is not None:
                _append_award(target[1], "gold", *gold_gap(proof), at, block_hash, "proof")
        elif proof is not None:
            gold = [due for due in deferred if due["award"] == "gold"]
            _require(len(gold) == 1 and gold_gap(proof) ==
                     (_decimal(gold[0]["lower_prime"]), _decimal(gold[0]["gap"])), "Deferred Gold differs from block")
        data = tagged(outputs, b"PGN-GOLD-ROSETTE-CLAIMS-1")
        for request, lower, gap, proof in rosette_proofs(data) if data is not None else ():
            eligible = [row for row in by_request[request]
                        if row[1]["gold"] or rules.ticket_rosettes_active(at)]
            # NativeAuditLedger orders uint256 by its serialized bytes.
            eligible.sort(key=lambda row: bytes.fromhex(row[1]["audit_request"])[::-1])
            target = next((row for row in eligible if row[1]["height"] < at and
                           (len(eligible) == 1 or in_report(proof, row[2]))), None)
            _require(target is not None, "Rosette claim has no audited report")
            numerator, denominator = target[2]["target"]
            _number(numerator, 1, (1 << 32) - 1)
            _number(denominator, 1, (1 << 32) - 1)
            with localcontext() as context:
                context.prec = 60
                scaled_target = Decimal(numerator * 65536) / denominator
            _append_award(target[1], _COLOUR[rosette(lower, gap, scaled_target)], lower, gap, at, block_hash, "claim")
        block_hash = parent
    if first == 1:
        _require(block_hash == genesis, "Inventory did not reach its genesis")
    for at, expected in anchors.items():
        if at < first:
            _require(rpc.call("getblockhash", [at]) == expected, "An older ticket is on another branch")


def _append_award(event, colour, lower, gap, height, block, format):
    rows = event["golds" if colour == "gold" else "rosettes"]
    value = dict(award=colour, lower=str(lower), gap=gap, height=height, block=block, format=format)
    if value not in rows:
        rows.append(value)


def read_inventory(rpc, genesis, *, page_size=100, previous=None):
    """Return one all-or-nothing snapshot, safe to publish only while its anchor is active."""
    _number(page_size, 1, 100)
    _hash(genesis)
    try:
        reports, entries, keys = {}, [], set()
        last_order = None
        for tip, height, page in _page(rpc, genesis, page_size):
            for report, event, scientific in page:
                key = event["audit_request"]
                order = -event["height"], report.start
                _require(key not in keys and (last_order is None or order >= last_order),
                         "Duplicate or reordered ticket event")
                keys.add(key)
                last_order = order
                existing = reports.setdefault(report.identity, report)
                _require((existing.start, existing.end, existing.ticket_number, existing.inclusion_block,
                          existing.inclusion_height) == (report.start, report.end, report.ticket_number,
                          report.inclusion_block, report.inclusion_height), "Conflicting report location or range")
                entries.append((report, event, scientific))
        _require(height != 0 or tip == genesis, "Empty chain has a foreign anchor")
        _read_awards(rpc, genesis, tip, height, entries, previous)
        for report, event, _ in entries:
            # Events are newest first. A re-audit does not duplicate the report.
            reports[report.identity].metadata.setdefault("audit_date", event["audit_date"])
        result = Inventory(tip, height, reports, tuple((report.identity, event) for report, event, _ in entries))
        _require(result.is_current(rpc), "The inventory branch changed before publication")
        return result
    except ScanIncomplete:
        raise
    except (HTTPException, OSError, RuntimeError, KeyError, TypeError, ValueError, IndexError, OverflowError) as error:
        raise ScanIncomplete("The audited chain projection is unavailable or malformed") from error
