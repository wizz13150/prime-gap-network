"""Prepare and admit scoped Gold blocks through the native Core RPC."""

from collections import OrderedDict
from contextlib import closing
from compact_audit_relay import AUDIT_LEASE_SECONDS
from hashlib import sha256
import json
from pathlib import Path
import sqlite3
import struct
import threading
from time import time

from compact_gold_batches import CompactGoldBatches, audited_reports
from compact_receipt_queue import CompactReceiptQueue
from compact_gold_rosettes import CompactGoldRosettes
from genesis_audit_queue import exact_audit_states
from gold_chain_rules import rules_for
from gold_audit_dialogue import serialize
from self_reservations import SelfReservation, lane_request
from gold_audit_proof import (ASSIGNED_CLAIM_TAG, CLAIM_TAG, GOLD_MAX_BASE_BYTES, GoldReport, MAX_GOLD_CLAIM_HEX,
                              MAX_GOLD_SCRIPT_BYTES, MAX_REPORT_BATCH, RECEIPT_TAG, publication_receipt_budget)
from gold_publication import (AUDITED_GOLD_BLOCK, MAX_PROOF_HEX, SCIENCE_BLOCK, GoldJournal, pushed_payload,
                              validate_gold_candidate)
from horizon_gold_proof import canonical_hex, push
from light_gateway import BlockUnknown, CoreObservationError, HeadChanged, InvalidScope, _hash, _validate_signature, _wire
from ticket_intent import _id, _script, _tagged_hash


def with_autonomous_deposits(parameters, rules, claim_height, scripts: tuple[bytes, ...]) -> list:
    """Attach the verified batch in its original order, after all other template fields.

    Only a new claim (argument 4) needs deposits. A further Gold on an existing
    ticket uses its original inclusion. The batch provider verifies the reports.
    """
    result = list(parameters)
    if len(result) > 14 and result[14] is not None:
        raise ValueError("Template already contains deposits")
    if type(scripts) is not tuple or len(scripts) > MAX_REPORT_BATCH:
        raise ValueError("Expected a bounded tuple of deposit scripts")
    needs_deposits = len(result) > 4 and result[4] is not None and rules.autonomous_audits_active(claim_height)
    if needs_deposits != bool(scripts):
        raise ValueError("Deposits do not match the claim and inclusion height")
    if not scripts:
        return result

    from autonomous_deposit import DEPOSIT_TAG

    remaining = GOLD_MAX_BASE_BYTES
    for script in scripts:
        if (type(script) is not bytes or len(script) > min(remaining, MAX_GOLD_SCRIPT_BYTES)
                or not pushed_payload(script, DEPOSIT_TAG)):
            raise ValueError("Expected a bounded A2 deposit script")
        remaining -= len(script)
    result.extend([None] * (15 - len(result)))
    result[14] = [script.hex() for script in scripts]
    return result


def report_template(parameters, rules, height, chain, parent, submissions, curve, verify, admits):
    """Build the normal template arguments from the delivered reports, entirely offline.

    Historical callers pass their existing claim and root. After activation
    these fields are computed together with the deposits, never independently.
    A follow-up Gold uses with_autonomous_deposits directly without a new claim.
    """
    if not rules.autonomous_audits_active(height):
        if submissions:
            raise ValueError("Unexpected autonomous reports before activation")
        return list(parameters)
    from autonomous_audits import template_reports

    claim, root, scripts = template_reports(curve, rules, height, chain, parent, submissions, verify, admits)
    result = list(parameters)
    result.extend([None] * (6 - len(result)))
    if result[4] not in (None, claim) or result[5] not in (None, root):
        raise ValueError("Different report batch in template")
    result[4:6] = [claim, root]
    return with_autonomous_deposits(result, rules, height, scripts)


def gold_template_attempts(parameters):
    """The getpgnscientifictemplate parameter lists tried for one Gold, in order: as built, then without the
    open audit witness (index 10), then without the rosette claims (index 9) too. Each is (what was left out,
    parameters). The Gold, its claim, batch, deposits and own receipts are in every attempt."""
    attempts, current = [(None, list(parameters))], list(parameters)
    for index, label in ((10, "the open audit witness"), (9, "the rosette claims")):
        if len(current) > index and current[index] is not None:
            current = [*current[:index], None, *current[index + 1:]]
            attempts.append((label, current))
    return attempts


def witness_candidate(genesis, parent, timestamp, witness):
    commitment = sha256(serialize(b"PGN_DETACHED_AUDIT_BLOCK_V1") +
                        _id(genesis) + _id(parent) + witness).digest()
    output = b"\x6a" + push(b"PGN-AUDIT-SETTLEMENT-1") + push(commitment)
    coinbase = (struct.pack("<I", 2) + b"\x01" + bytes(32) + bytes([255]) * 4
                + serialize(b"\x51\x51") + bytes([255]) * 4 + b"\x01"
                + bytes(8) + serialize(output) + bytes(4))
    root = sha256(sha256(coinbase).digest()).digest()
    header = struct.pack("<i", 4) + _id(parent) + root + struct.pack("<q", timestamp) + bytes(36)
    return (header + b"\x01" + coinbase).hex(), commitment.hex()


def _compact_envelope(script, tag, maximum):
    if type(script) is not str or not 0 < len(script) <= maximum:
        raise InvalidScope("Expected a bounded compact Gold proof")
    try:
        raw = canonical_hex(script)
        return pushed_payload(raw, tag)
    except ValueError:
        raise InvalidScope("Expected a canonical compact Gold proof") from None


def _compact_claim(payload, request):
    claim = payload["claim"]
    wire = _claim_payload(claim)
    if len(wire) < 32 or wire[:32] != _id(request):
        raise InvalidScope("Compact Gold claim differs from the requested report")
    return claim


def _claim_payload(claim):
    prefix = (bytes((106, len(ASSIGNED_CLAIM_TAG))) + ASSIGNED_CLAIM_TAG).hex()
    tag = ASSIGNED_CLAIM_TAG if isinstance(claim, str) and claim.startswith(prefix) else CLAIM_TAG
    return _compact_envelope(claim, tag, MAX_GOLD_CLAIM_HEX)


DEPOSITS_READ = 512  # deposits whose reading is kept (a few kB each)

class RecentGoldReports:
    window_seconds = 600

    def __init__(self, database, genesis, *, clock=time):
        self.database = database
        self.genesis = genesis
        self.clock = clock
        with closing(sqlite3.connect(database)) as db, db:
            db.execute("""CREATE TABLE IF NOT EXISTS compact_gold_observation_start (
                          genesis TEXT PRIMARY KEY, started INTEGER NOT NULL)""")
            db.execute("""CREATE TABLE IF NOT EXISTS compact_gold_recent_reports (
                          genesis TEXT NOT NULL, request_id TEXT NOT NULL, actor TEXT NOT NULL,
                          received INTEGER NOT NULL, positions TEXT NOT NULL,
                          PRIMARY KEY(genesis,request_id))""")
            db.execute("""CREATE INDEX IF NOT EXISTS compact_gold_recent_window
                          ON compact_gold_recent_reports(genesis,received)""")
            db.execute("INSERT OR IGNORE INTO compact_gold_observation_start VALUES (?,?)",
                       (genesis, int(clock())))
            db.execute("""CREATE TABLE IF NOT EXISTS compact_gold_report_display_times (
                genesis TEXT NOT NULL, request_id TEXT NOT NULL, actor TEXT NOT NULL, report_root TEXT NOT NULL,
                received INTEGER NOT NULL, audit_deadline INTEGER,
                PRIMARY KEY(genesis,request_id,actor,report_root)) WITHOUT ROWID""")
            db.execute("""CREATE INDEX IF NOT EXISTS compact_gold_report_received
                          ON compact_gold_report_display_times(genesis,received)""")
            self._prune(db, int(clock()))

    def _prune(self, db, now):
        db.execute("DELETE FROM compact_gold_recent_reports WHERE genesis=? AND received<=?",
                   (self.genesis, now - self.window_seconds))

    def record(self, db, request, positions, actor, *, report_root=None, early=False):
        # Commit the observed work together with the signed report. Two
        # gateways on the same Core can neither lose it at restart nor count it twice.
        now = int(self.clock())
        self._prune(db, now)
        db.execute("INSERT INTO compact_gold_recent_reports VALUES (?,?,?,?,?)",
                   (self.genesis, request, actor, now, str(positions)))
        if report_root is not None:
            key = self.genesis, request, actor, report_root
            row = (db.execute("""SELECT audit_deadline FROM challenges
                    WHERE chain=? AND request=? AND owner=? AND report=?""", key).fetchone() if early else None)
            # The deadline is the ticket's hour E, fixed at its issue: it says nothing about the report's arrival.
            deadline = row[0] if row and type(row[0]) is int and row[0] > AUDIT_LEASE_SECONDS else None
            received = now
            db.execute("""INSERT OR IGNORE INTO compact_gold_report_display_times
                        (genesis,request_id,actor,report_root,received,audit_deadline) VALUES (?,?,?,?,?,?)""",
                       (*key, received, deadline))

    def snapshot(self):
        now = int(self.clock())
        try:
            with closing(sqlite3.connect(self.database, timeout=.2)) as db:
                db.execute("BEGIN")
                started, = db.execute("SELECT started FROM compact_gold_observation_start WHERE genesis=?",
                                      (self.genesis,)).fetchone()
                rows = db.execute("""SELECT actor,positions FROM compact_gold_recent_reports
                                     WHERE genesis=? AND received>? AND received<=?""",
                                  (self.genesis, now - self.window_seconds, now)).fetchall()
        except sqlite3.Error as error:
            raise CoreObservationError("Recent signed Gold reports unavailable") from error
        return {"scope": "gateway_signed_search_reports", "window_seconds": self.window_seconds,
                "coverage_seconds": min(self.window_seconds, max(0, now - started)),
                "reported_positions": str(sum(int(positions) for _, positions in rows)),
                "reports": len(rows), "reporting_miners": len({actor for actor, _ in rows})}


class PlannedGoldSettlement:
    def __init__(self, gateway, database, approved_report_batch=None, *, plan_approvals=None, rosettes=False,
                 autonomous_curve=None, autonomous_verify=None, autonomous_admits=None):
        if approved_report_batch is not None and (
                type(approved_report_batch) is not tuple or len(approved_report_batch) != 2
                or not all(_hash(value) for value in approved_report_batch)):
            raise ValueError("Expected an approved report plan and exact Gold parent")
        self.gateway = gateway
        self.autonomous_admits = autonomous_admits  # None: the local Core judges each deposit
        self._deposits_read, self._deposits_lock = OrderedDict(), threading.Lock()
        if rules_for(gateway.genesis).autonomous_audits_from:
            if autonomous_curve is None:
                import witness_curve as autonomous_curve
            if autonomous_verify is None:
                autonomous_verify = self._verify_owner
        self.autonomous_curve = autonomous_curve
        self.autonomous_verify = autonomous_verify
        self.database = database
        self.approved_report_batch = approved_report_batch
        self.plan_approvals = plan_approvals
        self.recent_reports = RecentGoldReports(database, gateway.genesis) if gateway.archive_free_gold else None
        with closing(sqlite3.connect(database)) as db, db:
            db.execute("BEGIN IMMEDIATE")
            db.execute("""CREATE TABLE IF NOT EXISTS genesis_gold_publications (
                genesis TEXT NOT NULL, request_id TEXT NOT NULL, parent TEXT NOT NULL, root TEXT NOT NULL,
                proof_hash TEXT, candidate_hash TEXT, candidate_block TEXT, candidate_height INTEGER, report_batch TEXT,
                PRIMARY KEY(genesis, request_id, parent, root))""")
            if not any(row[1] == "report_batch" for row in db.execute("PRAGMA table_info(genesis_gold_publications)")):
                db.execute("ALTER TABLE genesis_gold_publications ADD COLUMN report_batch TEXT")
            db.execute("""CREATE TABLE IF NOT EXISTS genesis_gold_batch_reports (
                genesis TEXT NOT NULL, request_id TEXT NOT NULL, block_hash TEXT NOT NULL,
                height INTEGER NOT NULL, PRIMARY KEY(genesis,request_id,block_hash))""")
            if gateway.archive_free_gold:
                db.execute("""CREATE TABLE IF NOT EXISTS compact_gold_reports (
                    genesis TEXT NOT NULL, request_id TEXT NOT NULL, plan_anchor TEXT NOT NULL,
                    range_hex TEXT NOT NULL, round INTEGER NOT NULL, actor_script TEXT NOT NULL,
                    count_root TEXT NOT NULL, scientific_root TEXT NOT NULL,
                    parent TEXT NOT NULL, signature TEXT NOT NULL,
                    PRIMARY KEY(genesis,request_id))""")
                db.execute("""CREATE TABLE IF NOT EXISTS compact_gold_assignments (
                    genesis TEXT NOT NULL, request_id TEXT NOT NULL, proof TEXT NOT NULL,
                    PRIMARY KEY(genesis,request_id))""")
                if rules_for(gateway.genesis).report_audits_from:
                    db.execute("""CREATE TABLE IF NOT EXISTS expired_self_reports (
                        genesis TEXT NOT NULL, request_id TEXT NOT NULL, proof TEXT NOT NULL,
                        deadline INTEGER NOT NULL, archived_at INTEGER NOT NULL, head TEXT NOT NULL,
                        range_hex TEXT NOT NULL, evidence TEXT NOT NULL, included_in TEXT,
                        PRIMARY KEY(genesis,request_id,proof)) WITHOUT ROWID""")
                    db.execute("""CREATE INDEX IF NOT EXISTS expired_self_report_range
                        ON expired_self_reports(genesis,range_hex)""")
                    db.execute("""CREATE INDEX IF NOT EXISTS compact_gold_report_range
                        ON compact_gold_reports(genesis,range_hex)""")
                    db.execute("""CREATE INDEX IF NOT EXISTS compact_gold_report_parent
                        ON compact_gold_reports(genesis,parent)""")
                    db.execute("""CREATE INDEX IF NOT EXISTS expired_self_report_parent
                        ON expired_self_reports(genesis,json_extract(evidence,'$.compact_gold_reports[0][8]'))
                        WHERE json_valid(evidence)""")
                # The owner's early audit acknowledgement of a staged report, as stage_report verified it,
                # so the neighbour relay can announce the exact report again after a restart. A table of
                # its own: compact_gold_reports keeps its columns (positional readers, archived evidence).
                db.execute("""CREATE TABLE IF NOT EXISTS compact_gold_report_acks (
                    genesis TEXT NOT NULL, request_id TEXT NOT NULL, early_ack TEXT NOT NULL,
                    PRIMARY KEY(genesis,request_id)) WITHOUT ROWID""")
                db.execute("""CREATE TRIGGER IF NOT EXISTS compact_gold_report_ack_retired
                    AFTER DELETE ON compact_gold_reports BEGIN
                        DELETE FROM compact_gold_report_acks WHERE genesis=OLD.genesis AND request_id=OLD.request_id;
                    END""")
                if plan_approvals is not None:
                    db.execute("""CREATE INDEX IF NOT EXISTS compact_gold_plan_round
                        ON compact_gold_reports(genesis,plan_anchor,round)""")
        self.batches = CompactGoldBatches(gateway,database) if gateway.archive_free_gold else None
        if self.batches is not None and rules_for(gateway.genesis).report_audits_from:
            # The relay cache is bounded. Eviction must not erase the only path for a
            # locally retained report, even when it happens before the next draw.
            with closing(sqlite3.connect(database)) as db, db:
                db.execute("""CREATE TABLE IF NOT EXISTS evicted_self_places (
                    genesis TEXT NOT NULL, request_id TEXT NOT NULL, parent TEXT NOT NULL, root TEXT NOT NULL,
                    owner TEXT NOT NULL, position INTEGER NOT NULL, path TEXT NOT NULL,
                    PRIMARY KEY(genesis,request_id,parent,root)) WITHOUT ROWID""")
                db.execute("""CREATE TRIGGER IF NOT EXISTS keep_self_place BEFORE DELETE ON compact_gold_report_places
                    WHEN EXISTS (SELECT 1 FROM compact_gold_reports WHERE genesis=OLD.genesis AND request_id=OLD.request_id)
                      OR EXISTS (SELECT 1 FROM expired_self_reports WHERE genesis=OLD.genesis AND request_id=OLD.request_id)
                    BEGIN
                        INSERT OR IGNORE INTO evicted_self_places VALUES
                            (OLD.genesis,OLD.request_id,OLD.parent,OLD.root,OLD.owner,OLD.position,OLD.path);
                    END""")
        self.receipts = CompactReceiptQueue(gateway,database) if gateway.archive_free_gold else None
        self.rosettes = CompactGoldRosettes(gateway,database) if rosettes else None

    def plan_nears_exhaustion(self, anchor, first_late_round, rounds):
        try:
            with closing(sqlite3.connect(self.database, timeout=0.05)) as db:
                return db.execute("""SELECT 1 FROM compact_gold_reports
                    WHERE genesis=? AND plan_anchor=? AND round>=? AND round<? LIMIT 1""",
                                  (self.gateway.genesis, anchor, first_late_round, rounds)).fetchone() is not None
        except sqlite3.Error:
            return False

    @staticmethod
    def _self_links(db, key):
        """Inputs that can establish inclusion, including batches learned from another node."""
        batches = db.execute("""SELECT b.parent,b.winner,b.root,b.block,b.height
            FROM compact_gold_batch_members m JOIN compact_gold_batches b USING(genesis,parent,winner)
            WHERE m.genesis=? AND m.request_id=? ORDER BY b.parent,b.winner""", key).fetchall()
        places = db.execute("""SELECT parent,root,owner,position,path FROM compact_gold_report_places
            WHERE genesis=? AND request_id=? ORDER BY parent,root""", key).fetchall()
        evicted = db.execute("""SELECT parent,root,owner,position,path FROM evicted_self_places
            WHERE genesis=? AND request_id=? ORDER BY parent,root""", key).fetchall()
        relayed = db.execute("""SELECT parent,root,winner,members FROM compact_gold_relayed_batches
            WHERE genesis=? AND EXISTS (SELECT 1 FROM json_each(members) WHERE json_extract(value,'$[0]')=?)
            ORDER BY parent,root""", key).fetchall()
        accepted = db.execute("""SELECT block_hash,height FROM genesis_gold_batch_reports
            WHERE genesis=? AND request_id=? ORDER BY block_hash""", key).fetchall()
        # Core can accept a Gold before the local batch index catches up.
        accepted.extend(db.execute("""SELECT candidate_hash,candidate_height FROM genesis_gold_publications
            WHERE genesis=? AND request_id=? AND candidate_hash IS NOT NULL ORDER BY parent,root""", key))
        return dict(batches=batches, places=places, evicted=evicted, relayed=relayed, accepted=accepted)

    def _self_included(self, db, key, links, head):
        """Also check the committed root when the block index is late or the batch came by relay."""
        call = self.gateway._call
        height = head["head_height"]
        for parent, root, owner, position, path in links["evicted"]:
            if self._committed_root(parent, height) == root:
                with db:
                    db.execute("""INSERT OR IGNORE INTO compact_gold_report_places VALUES (?,?,?,?,?,?,?)""",
                               (key[0], parent, root, key[1], owner, position, path))
                    db.execute("""DELETE FROM evicted_self_places
                        WHERE genesis=? AND request_id=? AND parent=? AND root=?""", (*key, parent, root))
                return True
        blocks = links["accepted"] + [(block, h) for _, _, _, block, h in links["batches"] if block]
        for block, h in blocks:
            if h <= height:
                canonical = call("getblockhash", [h])
                _wire(_hash(canonical), "Gold inclusion block")
                if canonical == block:
                    return True
        roots = {}
        for parent, _, root, *_ in links["batches"]:
            roots.setdefault(parent, set()).add(root)
        for parent, root, *_ in links["places"] + links["relayed"]:
            roots.setdefault(parent, set()).add(root)
        return any(self._committed_root(parent, height) in candidates for parent, candidates in roots.items())

    def _committed_root(self, parent, height):
        call = self.gateway._call
        header = call("getblockheader", [parent])
        child = header["height"] + 1
        if header["confirmations"] > 0 and child <= height:
            block = call("getblockhash", [child])
            _wire(_hash(block), "Gold batch child")
            return self.batches.block_report_root(block)
        return None

    def _cohort_child(self, parent, head_height):
        """The canonical child of this parent on a chain with owner-bound report batches."""
        g = self.gateway
        try:
            header = g._call("getblockheader", [parent])
        except BlockUnknown:
            # The parent itself was absent after a rebuild. A missing child
            # of a known canonical parent is a different observation.
            return None
        if (type(header) is not dict or header.get("hash", parent) != parent
                or type(header["height"]) is not int or header["height"] < 0
                or type(header["confirmations"]) is not int):
            raise CoreObservationError("Incomplete report parent")
        height = header["height"] + 1
        rules = rules_for(g.genesis)
        if (header["confirmations"] <= 0 or height > head_height or not rules.reports_audited(height)
                or rules.autonomous_audits_active(height)):
            return None
        block = g._call("getblockhash", [height])
        if not _hash(block):
            raise CoreObservationError("Incomplete report child")
        root = self.batches.block_report_root(block)
        if not root:
            return None
        return block, height, root

    def _matching_cohort(self, db, parent, anchor, root):
        """Rebuild only a complete exact match. An unplaced candidate alone proves nothing."""
        g = self.gateway
        try:
            # public fields of the stored report only, excluding signature and assignment
            fields = ",".join(f"json_extract(evidence,'$.compact_gold_reports[0][{i}]')" for i in range(3,8))
            rows = db.execute(f"""SELECT request_id,range_hex,round,actor_script,count_root,scientific_root,NULL
                  FROM compact_gold_reports WHERE genesis=? AND parent=? AND plan_anchor=?
                UNION ALL SELECT request_id,{fields},NULL FROM expired_self_reports
                  WHERE genesis=? AND json_valid(evidence) AND json_extract(evidence,'$.compact_gold_reports[0][8]')=?
                    AND json_extract(evidence,'$.compact_gold_reports[0][3]')=range_hex
                    AND json_extract(evidence,'$.compact_gold_reports[0][2]')=?
                    AND json_extract(evidence,'$.compact_gold_reports[0][1]')=request_id
                    AND json_extract(evidence,'$.compact_gold_reports[0][0]')=genesis
                LIMIT ?""", (g.genesis,parent,anchor,g.genesis,parent,anchor,MAX_REPORT_BATCH+1)).fetchall()
            if not 0 < len(rows) <= MAX_REPORT_BATCH or any(
                    r[0] != lane_request(g.genesis, anchor, int(r[1], 16)) for r in rows):
                return None
            batch = self.batches.report_batch(g.genesis, rows, owned=True)
            if batch.root != root:
                return None
        except (TypeError, ValueError, IndexError):
            return None
        return batch, rows

    def retained_place(self, report, head_height, page):
        """Read-only fallback for an owner checking in before any new ticket draw.
        The report itself cannot supply the sibling hashes or choose the child.
        """
        g = self.gateway
        if not g.archive_free_gold or report.chain != g.genesis or not rules_for(g.genesis).report_audits_from:
            return None
        try:
            with closing(sqlite3.connect(self.database, timeout=.2)) as db:
                keys = (g.genesis, report.request, f"{report.range_number:016x}", report.owner,
                        report.count_root, report.scientific_root)
                parents = db.execute("""SELECT parent,plan_anchor FROM compact_gold_reports
                    WHERE genesis=? AND request_id=? AND range_hex=? AND actor_script=?
                    AND count_root=? AND scientific_root=?
                    UNION SELECT json_extract(evidence,'$.compact_gold_reports[0][8]'),
                                 json_extract(evidence,'$.compact_gold_reports[0][2]')
                    FROM expired_self_reports WHERE genesis=? AND request_id=? AND range_hex=?
                    AND json_valid(evidence) AND json_extract(evidence,'$.compact_gold_reports[0][5]')=?
                    AND json_extract(evidence,'$.compact_gold_reports[0][6]')=?
                    AND json_extract(evidence,'$.compact_gold_reports[0][7]')=?""", keys + keys).fetchall()
                for parent, anchor in parents:
                    if not _hash(parent) or not _hash(anchor):
                        continue
                    if (parent, anchor) not in page:
                        page.clear()  # at most one Merkle tree, only for this work request
                        child = self._cohort_child(parent, head_height)
                        cohort = child and self._matching_cohort(db, parent, anchor, child[2])
                        page[parent, anchor] = (child, cohort[0] if cohort else None)
                    child, batch = page[parent, anchor]
                    if batch is None or report.request not in batch.positions:
                        continue
                    block, height, root = child
                    position, path = batch.path_for(report.request)
                    if (report.batch_root(position, path, owned=True) == root
                            and g._call("getblockhash", [height]) == block):
                        return dict(block=block, height=height, position=position, path=path)
        except (sqlite3.Error, KeyError, TypeError, IndexError, ValueError, AttributeError) as error:
            raise CoreObservationError("Retained report placement unavailable") from error
        return None

    def _recover_missing_places(self, db, head, anchor, window, due):
        """Old peers can have every public leaf and no batch journal. Parent is only
        a grouping hint. Never infer membership from a matching parent or a partial set."""
        g, tip = self.gateway, head["head_hash"]
        parents, deferred = {}, set()
        for request, parent in db.execute("""SELECT request_id,parent FROM compact_gold_reports
                WHERE genesis=? AND request_id IN (SELECT value FROM json_each(?))
            UNION ALL SELECT request_id,json_extract(evidence,'$.compact_gold_reports[0][8]')
                FROM expired_self_reports WHERE genesis=? AND range_hex IN (SELECT value FROM json_each(?))
                AND included_in IS NOT ? AND json_valid(evidence)""",
                (g.genesis, json.dumps(list(due)), g.genesis, window, tip)):
            if _hash(parent) and parent != tip:
                parents.setdefault(parent, set()).add(request)
        for parent, needed in parents.items():
            try:
                child = self._cohort_child(parent, head["head_height"])
                if child is None:
                    continue
                root = child[2]
            except HeadChanged:
                raise
            except (CoreObservationError, KeyError, TypeError, ValueError, IndexError, AttributeError):
                deferred.update(needed)
                continue
            # A position for the losing candidate at the very same height is
            # not evidence for the batch that the winning child committed.
            needed.difference_update(row[0] for row in db.execute("""
                SELECT request_id FROM compact_gold_report_places
                WHERE genesis=? AND parent=? AND root=? AND request_id IN (SELECT value FROM json_each(?))""",
                (g.genesis, parent, root, json.dumps(list(needed)))))
            if not needed:
                continue
            cohort = self._matching_cohort(db, parent, anchor, root)
            if cohort is None:
                continue
            batch, rows = cohort
            current = g._head()
            if not current["ready"] or current["head_hash"] != tip:
                raise HeadChanged("The report batch moved during place recovery")
            with db:
                self.batches._keep_places(db, g.genesis, parent, batch, [r for r in rows if r[0] in needed])
        return deferred

    def _late_places(self, db, head, window, deferred):
        """A child or a neighbour's place can arrive after E. Recover only the proven place,
        never a lease. A new tip can also orphan that place again."""
        genesis, tip = self.gateway.genesis, head["head_hash"]
        # Under the one-report rule a place never pins an archived ticket: its hour is over.
        unique = rules_for(genesis).unique_tickets_active(head["head_height"] + 1)
        rows = db.execute("""SELECT request_id,proof,included_in,
                              json_extract(evidence,'$.compact_gold_reports[0]'),json_extract(evidence,'$.places')
            FROM expired_self_reports e WHERE genesis=? AND range_hex IN (SELECT value FROM json_each(?))
            AND (included_in IS NOT NULL OR json_array_length(evidence,'$.places')>0 OR EXISTS (
              SELECT 1 FROM compact_gold_report_places p WHERE p.genesis=e.genesis AND p.request_id=e.request_id)
              OR EXISTS (SELECT 1 FROM evicted_self_places p WHERE p.genesis=e.genesis AND p.request_id=e.request_id))""",
                          (genesis, window)).fetchall()
        for request, proof, pinned, raw, places in rows:
            key = genesis, request
            _, _, _, number, rnd, actor, count, science, *_ = json.loads(raw)
            report = GoldReport(genesis, request, int(number, 16), rnd, actor, count, science)
            known = db.execute("""SELECT parent,root,owner,position,path FROM compact_gold_report_places
                                  WHERE genesis=? AND request_id=? AND owner=?""", (*key, actor)).fetchall()
            evicted = db.execute("""SELECT parent,root,owner,position,path FROM evicted_self_places
                                    WHERE genesis=? AND request_id=? AND owner=?""", (*key, actor)).fetchall()
            saved = json.loads(places)
            found = None
            try:
                for parent, root, owner, pos, path in known + evicted + saved:
                    if (actor == owner and report.batch_root(pos, json.loads(path), owned=True) == root
                            and self._committed_root(parent, head["head_height"]) == root):
                        found = (genesis, parent, root, request, actor, pos, path)
                        break
            except HeadChanged:
                raise
            except (CoreObservationError, KeyError, TypeError, ValueError, IndexError):
                deferred.add(request)
                continue  # never clear a known inclusion on an unavailable observation
            pin = tip if found and not unique else None
            if pinned == pin and (found is None or (not evicted and (parent, root, owner, pos, path) in known)):
                continue
            with db:
                db.execute("BEGIN IMMEDIATE")
                current = self.gateway._head()
                if not current["ready"] or current["head_hash"] != tip:
                    raise HeadChanged("The self-reservation window moved during inclusion recovery")
                if found:
                    db.execute("INSERT OR IGNORE INTO compact_gold_report_places VALUES (?,?,?,?,?,?,?)", found)
                    db.execute("""DELETE FROM evicted_self_places
                        WHERE genesis=? AND request_id=? AND parent=? AND root=?""", (*key, parent, root))
                    place = [parent, root, owner, pos, path]
                    if place not in saved:
                        db.execute("""UPDATE expired_self_reports SET evidence=json_insert(evidence,'$.places[#]',json(?))
                                      WHERE genesis=? AND request_id=? AND proof=?""",
                                   (json.dumps(place), *key, proof))
                db.execute("""UPDATE expired_self_reports SET included_in=?
                              WHERE genesis=? AND request_id=? AND proof=?""",
                           (pin, *key, proof))

    @staticmethod
    def _retire_self_report(db, key, proof, deadline, now, tip, links, *, included=False):
        # A batch cannot be edited in place: its paths commit the entire member list.
        # Save its membership, not just this report's path. Other reports stay active.
        # included: a block carries the report. Its batch and its place stay for the neighbours and for a late
        # audit of this very report; only the ticket is free again.
        evidence = dict(links, members=[], places=links["places"] + links["evicted"])
        for parent, winner, *_ in () if included else links["batches"]:
            batch = key[0], parent, winner
            evidence["members"].extend(db.execute("""DELETE FROM compact_gold_batch_members
                WHERE genesis=? AND parent=? AND winner=? RETURNING *""", batch))
            db.execute("DELETE FROM compact_gold_batches WHERE genesis=? AND parent=? AND winner=?", batch)
        if included or any(block for _, _, _, block, _ in links["batches"]):
            # Invalidate the pending-work projection, including in another gateway on this DB.
            db.execute("""INSERT INTO compact_gold_batch_revision VALUES (?,1)
                ON CONFLICT(genesis) DO UPDATE SET revision=revision+1""", (key[0],))
        for parent, root, *_ in () if included else links["relayed"]:
            db.execute("DELETE FROM compact_gold_relayed_batches WHERE genesis=? AND parent=? AND root=?",
                       (key[0], parent, root))
        # Capture the acknowledgement before the report deletion trigger runs.
        for table in ("compact_gold_report_acks", "compact_gold_report_places", "compact_gold_recent_reports",
                      "compact_gold_report_display_times", "genesis_gold_batch_reports", "genesis_gold_publications",
                      "compact_gold_assignments", "compact_gold_reports"):
            if included and table == "compact_gold_report_places":
                continue
            evidence[table] = db.execute(f"DELETE FROM {table} WHERE genesis=? AND request_id=? RETURNING *",
                                         key).fetchall()
        if not included:
            db.execute("DELETE FROM evicted_self_places WHERE genesis=? AND request_id=?", key)
        for table in ("self_reservations", "own_reservation_hours", "retired_reservation_hours"):
            evidence[table] = db.execute(f"""DELETE FROM {table}
                WHERE genesis=? AND request=? AND deadline<=? RETURNING *""", (*key, now)).fetchall()
        db.execute("""INSERT INTO expired_self_reports
            (genesis,request_id,proof,deadline,archived_at,head,range_hex,evidence) VALUES (?,?,?,?,?,?,?,?)""",
                   (*key, proof, deadline, now, tip, evidence["compact_gold_reports"][0][3],
                    json.dumps(evidence, separators=(",", ":"))))

    def release_expired_self_reports(self, store, head, anchor, ranges):
        """Only for ranges with neither Gold nor qualified report at this exact Core head.
        Resolve the branch evidence before locking, then recheck tip and local evidence under lock."""
        g, tip, now = self.gateway, head["head_hash"], int(store.clock())
        # One hour, also for a report a block carries, once the chain settles one report per range; not for a report
        # whose two audits are done (below).
        unique = rules_for(g.genesis).unique_tickets_active(head["head_height"] + 1)
        with closing(sqlite3.connect(self.database)) as db:
            window = json.dumps([f"{n:016x}" for n in ranges])
            rows = db.execute("""SELECT r.request_id,r.range_hex,r.actor_script,a.proof
                FROM compact_gold_reports r JOIN compact_gold_assignments a USING(genesis,request_id)
                WHERE r.genesis=? AND r.plan_anchor=? AND r.range_hex IN (SELECT value FROM json_each(?))""",
                              (g.genesis, anchor, window)).fetchall()
            due = {}
            for request, number, owner, proof in rows:
                try:
                    piece = SelfReservation.from_lease(g.genesis, request, int(number, 16), owner, proof)
                    if piece.deadline <= now and request == lane_request(g.genesis, anchor, piece.range):
                        due[request] = piece
                except (TypeError, ValueError):
                    continue  # No trustworthy hour: keep all evidence.
            audited = audited_reports(g)
            if audited is None and rules_for(g.genesis).autonomous_audits_active(head["head_height"]):
                return set(due)  # audits not read back yet after a start: nothing is given back on a guess
            # Both audits done: the report waits for its block. Given back at its hour, its ticket was computed again
            # (tickets 201, 412 and 472 of bench zero-doublon76: no block for 27 minutes).
            due = {request: piece for request, piece in due.items() if request not in (audited or ())}
            deferred = self._recover_missing_places(db, head, anchor, window, due)
            self._late_places(db, head, window, deferred)
            # Gold uses the lane id. An ordinary batch report uses the owner-specific
            # EarlyReportAuditKey (also used by PlannedWorkGateway._own_placed_rows).
            ids = [request for request in due if request not in deferred]
            for offset in range(0, len(ids), 50):  # two keys each, getpgnauditstate maximum 100
                group = ids[offset:offset + 50]
                owners = {request: request for request in group}
                for request in group:
                    subject = _tagged_hash("PGN/GOLD/TICKET-AUDIT/1", _id(request) + _script(due[request].owner))
                    owners[_tagged_hash("PGN/GOLD/CERTIFIED-BATCH-REPORT/1", _id(g.genesis) + _id(subject))] = request
                try:
                    # Even a pending opening on the accepted branch proves inclusion.
                    known = {owners[row["request_id"]] for row in exact_audit_states(g._call, list(owners), tip)
                             if row["audited"] or not unique}
                except HeadChanged:
                    raise
                except CoreObservationError:
                    continue
                for request in group:
                    if request in known:
                        continue
                    piece, key = due[request], (g.genesis, request)
                    links = self._self_links(db, key)
                    try:
                        included = self._self_included(db, key, links, head)
                        if included and not unique:
                            continue
                        if included:
                            links = self._self_links(db, key)  # the check itself may have restored an evicted place
                        if not store.verify(piece.owner, piece.signature, piece.challenge()):
                            continue
                    except HeadChanged:
                        raise
                    except (CoreObservationError, KeyError, TypeError, ValueError, IndexError):
                        continue
                    with db:
                        db.execute("BEGIN IMMEDIATE")
                        current = db.execute("""SELECT a.proof FROM compact_gold_assignments a
                            JOIN compact_gold_reports r USING(genesis,request_id)
                            WHERE r.genesis=? AND r.request_id=? AND r.actor_script=? AND r.plan_anchor=?
                            AND r.range_hex=?""", (*key, piece.owner, anchor, f"{piece.range:016x}")).fetchone()
                        if current == (piece.lease_wire(),) and links == self._self_links(db, key):
                            current_head = g._head()
                            if not current_head["ready"] or current_head["head_hash"] != tip:
                                raise HeadChanged("The self-reservation window moved during expiry")
                            self._retire_self_report(db, key, current[0], piece.deadline, now, tip, links,
                                                     included=included)
            return deferred

    def _verify_owner(self, owner, signature, message):
        return self.gateway.work_signer.verify(owner, signature, message) is True

    def admitted_deposits(self, parent, height, scripts, *, winner=None):
        """One verdict per deposit script, from the code of the local Core that validates the next block: the
        ticket is still open to its owner on this branch and, unless it is the winner's, not yet in a block.
        A single refused ticket would otherwise cost the whole block, and with it a Gold."""
        if not scripts:
            return []
        result = self.gateway._call("checkpgnreportdeposits", [parent, [script.hex() for script in scripts]])
        verdicts = result.get("deposits") if type(result) is dict else None
        if (type(verdicts) is not list or len(verdicts) != len(scripts) or result.get("head_hash") != parent
                or result.get("height") != height or any(type(v) is not dict or type(v.get("assigned")) is not bool
                                                         or type(v.get("included")) is not bool for v in verdicts)):
            raise CoreObservationError("Unexpected Core verdict on the report deposits")
        return [v["assigned"] and (not v["included"] or index == winner) for index, v in enumerate(verdicts)]

    def _deposit_admission(self, parent, height):
        if self.autonomous_curve is None or self.autonomous_verify is None:
            raise CoreObservationError("Native autonomous report validation unavailable")
        clock = getattr(self.gateway.ticket_assignments, "clock", time)

        def admits(report, lease):
            return ((lease.deadline > int(clock()) or report.request in (audited_reports(self.gateway) or ()))
                    and (self.autonomous_admits is None or
                    self.autonomous_admits(parent, height, report, lease) is True))
        return admits

    def check_report_deposit(self, raw, claim, parent, height):
        """One read-only check for the relay verdict and the gateway's final admission."""
        from autonomous_audits import reservation
        from autonomous_deposit import Deposit, _MAX_SCRIPT
        if type(raw) is not str or not 0 < len(raw) <= 2 * _MAX_SCRIPT:
            raise InvalidScope("Expected a bounded autonomous deposit")
        admits = self._deposit_admission(parent, height)
        try:
            script = canonical_hex(raw)
            key = self.gateway.genesis, script
            with self._deposits_lock:
                known = self._deposits_read.get(key)
            if known is None:
                # The costly part of a check is the reading of the deposit's bytes (curve and signatures), the same
                # for the relay's verdict and the gateway's admission (Astra, 20 Dec 2026, bench zero-doublon33:
                # 0.15 s, twice per report, on the relay's one thread). A reading that succeeded is kept; what can
                # change (its deadline, the branch, its admission) is judged each time, below.
                item = Deposit.read(self.gateway.genesis, script, self.autonomous_curve, self.autonomous_verify)
                known = item.report, reservation(item.report, self.autonomous_verify)
                with self._deposits_lock:
                    self._deposits_read[key] = known
                    while len(self._deposits_read) > DEPOSITS_READ:
                        self._deposits_read.popitem(last=False)
            report, lease = known
            if report != claim or not admits(claim, lease):
                raise InvalidScope("Different report or assignment")
            # A report already in a block may still bring its owner a Gold: only its assignment counts here.
            if self.autonomous_admits is None and self.admitted_deposits(parent, height, [script], winner=0) != [True]:
                raise InvalidScope("This ticket is no longer open to its owner on this branch")
        except ValueError as error:
            raise InvalidScope("Invalid autonomous report deposit") from error
        return script, lease

    def _deposit_template(self, parent, height, request, claim, root):
        from autonomous_audits import SubmittedReport
        from autonomous_deposit import read_claim
        chain = self.gateway.genesis
        admits = self._deposit_admission(parent, height)
        try:
            winner, signature, _, _ = read_claim(chain, bytes.fromhex(claim))
            if winner.request != request:
                raise InvalidScope("Different winning request")
            rows = list(self.batches.deposit_rows((chain, parent, request), root))
            expected = {key: (identity, proof) for key, identity, _, proof in rows}

            def bound(report, lease):
                return (expected.get(report.request) == (report.identity[::-1].hex(), report.assigned_ticket)
                        and admits(report, lease))

            submissions = [SubmittedReport(script, signature if key == request else None)
                           for key, _, script, _ in rows]
            verified = report_template([None] * 4 + [claim, root], rules_for(chain), height, chain, parent,
                                       submissions, self.autonomous_curve, self.autonomous_verify, bound)
            if verified[14] != [script.hex() for _, _, script, _ in rows]:
                raise InvalidScope("Deposit order differs from frozen membership")
            return verified[14]
        except ValueError as error:
            raise InvalidScope("Invalid autonomous report batch") from error

    def stage_report(self, payload):
        scope = {"anchor", "actor_script", "round", "head_hash"}
        g = self.gateway
        fields = scope | {"count_root", "scientific_root", "signature"}
        early = getattr(g, "early_pledges", g.early_audit_challenges is not None)
        if early:
            fields.add("early_ack")
        if (type(payload) is not dict or not fields.issubset(payload) or set(payload) - fields - {"assigned_ticket", "deposit", "rosettes"}
                or type(payload.get("rosettes", "")) is not str
                or any(not _hash(payload[key]) for key in ("count_root", "scientific_root"))):
            raise InvalidScope("Expected signed compact report roots")
        _validate_signature(payload["signature"])
        if early:
            _validate_signature(payload["early_ack"])
        observation = g.planned_work({key: payload[key] for key in scope | {"assigned_ticket"} if key in payload})
        work = observation["work"]
        parent, signature = observation["head_hash"], payload["signature"]
        actor = payload["actor_script"]
        claim = GoldReport(g.genesis, work["request_id"], int(work["range"]), payload["round"], actor,
                           payload["count_root"], payload["scientific_root"], payload.get("assigned_ticket"))
        height = observation["head_height"] + 1
        autonomous = rules_for(g.genesis).autonomous_audits_active(height)
        if autonomous != ("deposit" in payload) or (autonomous and early):
            raise InvalidScope("Wrong deposit format for this placement height")
        if autonomous:
            script, lease = self.check_report_deposit(payload["deposit"], claim, parent, height)
        address = g._call("decodescript", [actor]).get("address")
        _wire(isinstance(address, str) and bool(address), "compact Gold signer address")
        if g._call("verifymessage", [address, signature, claim.challenge(parent)]) is not True:
            raise InvalidScope("Compact report signature differs from its assigned owner and parent")
        # A report can arrive before this node's next draw or reservation announcement.
        service = getattr(g, "self_reservations", None)
        prior = None
        self_report = service is not None and rules_for(g.genesis).report_audits_from
        if self_report:
            with closing(sqlite3.connect(self.database)) as db:
                prior = db.execute("""SELECT proof FROM compact_gold_assignments
                    WHERE genesis=? AND request_id=?""", (g.genesis, claim.request)).fetchone()
                archived = db.execute("""SELECT 1 FROM expired_self_reports
                    WHERE genesis=? AND request_id=?""", (g.genesis, claim.request)).fetchone()
                before_place = self.batches.placement_version(db, g.genesis, claim.request, actor)
            if (prior or archived) and prior != (claim.assigned_ticket,):
                window = service.window()
                if window is None or window[0] != parent or window[1] != payload["anchor"]:
                    raise HeadChanged("The self-reservation plan moved before staging")
                if (claim.range_number not in window[2] and
                        claim.range_number not in service.admission_ranges(window, claim.range_number)):
                    raise InvalidScope("This reservation expired or its range was included")
        # A request names the range, whoever reports on it. Once an included report can be reissued, only the
        # exact report's own place (below) confirms it, never the place of an earlier one.
        confirmed = (not rules_for(g.genesis).unique_tickets_active(height)
                     and self.batches.has_canonical(claim.request, observation))
        reservation = retry = None
        if self_report and not autonomous:
            # A peer's placement proves this exact report, not a Gold for its
            # owner. On a new node its proof can arrive before the first local
            # assignment. Only a verified placement on this branch counts.
            placed = (self.batches.report_place(claim.request, actor, height - 1, claim, strict=True)
                      if before_place is not None else None)
            try:
                reservation = SelfReservation.from_lease(g.genesis, claim.request, claim.range_number,
                                                         actor, claim.assigned_ticket)
            except (TypeError, ValueError) as error:
                raise InvalidScope("Expected the signed self reservation") from error
            if placed is not None:
                confirmed = True
                if reservation.deadline > int(getattr(g.ticket_assignments, "clock", time)()):
                    window = service.window(display_only=True)
                    if window is None or window[0] != parent:
                        raise HeadChanged("The Gold claim window moved after report inclusion")
                    if (window[1] == payload["anchor"] and
                            claim.range_number in service.open_ranges(window, claim.range_number)):
                        retry = reservation
        g._ready_head(parent, "compact report staging")
        if g.ticket_assignments is not None:
            with closing(sqlite3.connect(self.database)) as db:
                g.ticket_assignments.require_current(db, claim, early=early)
        opening = g.early_audit_challenges.acknowledge(observation, claim, payload["early_ack"]) if early else None
        key = g.genesis, claim.request
        immutable = (payload["anchor"], f"{claim.range_number:016x}", claim.round_index, actor,
                     claim.count_root, claim.scientific_root)
        try:
            with closing(sqlite3.connect(self.database)) as db, db:
                db.execute("BEGIN IMMEDIATE")
                if g.ticket_assignments is not None:
                    g.ticket_assignments.require_current(db, claim, early=early)
                stored = db.execute("""SELECT plan_anchor,range_hex,round,actor_script,count_root,scientific_root
                                       FROM compact_gold_reports WHERE genesis=? AND request_id=?""", key).fetchone()
                if stored is not None and stored != immutable:
                    raise InvalidScope("This ticket already has a different committed report")
                prior_assignment = db.execute("SELECT proof FROM compact_gold_assignments WHERE genesis=? AND request_id=?",
                                              key).fetchone()
                if stored is not None and (prior_assignment[0] if prior_assignment else None) != claim.assigned_ticket:
                    raise InvalidScope("This report belongs to an earlier ticket assignment")
                if (reservation is not None and not confirmed and
                        before_place != self.batches.placement_version(db, *key, actor)):
                    raise CoreObservationError("Report placement changed during staging")
                if retry is not None and prior == (claim.assigned_ticket,) and stored is None:
                    raise InvalidScope("The placed report changed before its Gold retry")
                if reservation is not None and reservation.deadline <= int(getattr(g.ticket_assignments, "clock", time)()):
                    if not confirmed:
                        raise InvalidScope("This reservation expired or its range was included")
                    retry = None
                # With no local assignment and no eligible first claim, the
                # authenticated placement alone already answers the caller.
                if stored is None and (reservation is None or not confirmed or retry is not None):
                    if rules_for(g.genesis).report_audits_from:
                        try:
                            piece = reservation or SelfReservation.from_lease(*key, claim.range_number, actor, claim.assigned_ticket)
                        except (TypeError, ValueError) as error:
                            raise InvalidScope("Expected the signed self reservation") from error
                        if (piece.deadline <= int(getattr(g.ticket_assignments, "clock", time)())
                                or db.execute("""SELECT 1 FROM expired_self_reports
                                    WHERE genesis=? AND request_id=? AND (proof=? OR included_in IS NOT NULL)""",
                                              (*key, claim.assigned_ticket)).fetchone()):
                            raise InvalidScope("This reservation expired or its range was included")
                    db.execute("INSERT INTO compact_gold_reports VALUES (?,?,?,?,?,?,?,?,?,?)",
                               (*key,*immutable,parent,signature))
                    if claim.assigned_ticket is not None:
                        db.execute("INSERT INTO compact_gold_assignments VALUES (?,?,?)", (*key,claim.assigned_ticket))
                    self.recent_reports.record(db, claim.request, int(work["end"]) - int(work["start"]), actor,
                                               report_root=claim.identity[::-1].hex(), early=early)
                elif not confirmed:
                    # The placing block left the branch. A still-live report
                    # can again join an ordinary batch signed on this parent.
                    db.execute("DELETE FROM compact_gold_member_retries WHERE genesis=? AND request_id=?", key)
                    db.execute("""UPDATE compact_gold_reports SET parent=?,signature=?
                                  WHERE genesis=? AND request_id=? AND parent<>?""",
                               (parent,signature,*key,parent))
                if retry is not None:
                    # Do not place an ordinary member in every later batch.
                    # Only an explicit winner preparation consumes this signature.
                    db.execute("""INSERT OR REPLACE INTO compact_gold_member_retries
                        VALUES (?,?,?,?,?,?)""", (*key, claim.assigned_ticket, parent, signature, retry.deadline))
                if autonomous:
                    identity = claim.identity[::-1].hex()
                    db.execute("INSERT OR IGNORE INTO compact_gold_deposits VALUES (?,?,?,?,?,?)",
                               (*key, identity, claim.assigned_ticket, lease.deadline, script))
                    kept = db.execute("""SELECT report_id,proof,script FROM compact_gold_deposits
                                         WHERE genesis=? AND request_id=?""", key).fetchall()
                    if kept != [(identity, claim.assigned_ticket, script)]:
                        raise InvalidScope("Different autonomous deposit already staged")
                if early:
                    # Verified just above by acknowledge; it covers the report, not the parent.
                    db.execute("INSERT OR IGNORE INTO compact_gold_report_acks VALUES (?,?,?)",
                               (*key,payload["early_ack"]))
                if g.ticket_assignments is not None:
                    g.ticket_assignments.mark_submitted(db, *key)
                rosettes = (self.rosettes.keep_with_report(db, claim.request, payload["rosettes"])
                            if self.rosettes is not None and payload.get("rosettes") else 0)
        except sqlite3.Error as error:
            raise CoreObservationError("Compact report staging unavailable") from error
        result = {**observation, "report_staged": True, "count_root": claim.count_root,
                  "scientific_root": claim.scientific_root, "report_included": confirmed}
        if rosettes:
            self.rosettes.early_revision += 1  # after the commit: the relay reads them from the store
            result["rosettes_kept"] = rosettes
        if retry is not None:
            result["initial_gold_retry"] = True
        if autonomous:
            result["deposit_report"] = identity
        if opening is not None:
            result["early_audit"] = opening
            if stored is None:
                self.batches.early_reports_changed()
        return result

    def prepare(self, payload):
        if type(payload) is dict and ("claim" in payload or "gold_candidate" in payload):
            if not self.gateway.archive_free_gold:
                raise InvalidScope("This gateway does not accept compact Gold claims")
            return self.prepare_compact(payload)
        if self.gateway.archive_free_gold:
            raise InvalidScope("A signed compact Gold report is required")
        if (type(payload) is not dict or set(payload) != {"head_hash", "request_id"}
                or any(not _hash(value) for value in payload.values())):
            raise InvalidScope("Expected an exact Gold request and parent")
        g = self.gateway
        parent, request = payload["head_hash"], payload["request_id"]
        head = g._ready_head(parent, "Gold scientific work")
        header = g._call("getblockheader", [parent])
        signing = g.audit_queue.ready_batch(request, head)
        requests = list(signing)
        for group in (requests, [request]) if len(requests) > 1 else (requests,):
            witness = g.audit_queue.witness(group, parent, head["head_height"], g.initial_plan,
                                             signing_by_request=signing)
            candidate, root = witness_candidate(g.genesis, parent, header["time"] + 1, witness)
            retained = g._call("pgnpreviewauditcandidate", [candidate, witness.hex(), "retain"])
            if retained.get("status") == "retained" and retained.get("parent") == parent:
                break
        else:
            raise InvalidScope("No native verified Gold audit settlement is ready")
        work = g._call("getpgnscientificwork", [request, "0" * 64, root])
        _wire(type(work) is dict and work.get("schema") == "PGN_NATIVE_SCIENTIFIC_WORK1"
              and work.get("parent") == parent and work.get("request_id") == request
              and work.get("genesis") == g.genesis and work.get("accepted") is False, "native Gold scientific work")
        retained_batch = None
        if self.approved_report_batch is not None and self.approved_report_batch[1] == parent:
            batch = g.prepare_report_batch(self.approved_report_batch[0], parent, exclude_requests=group)
            if batch is not None:
                retained_batch = json.dumps({**batch, "witness": batch["witness"].hex()}, separators=(",", ":"))
        g._ready_head(parent, "Gold scientific work")
        try:
            with closing(sqlite3.connect(self.database)) as db, db:
                db.execute("""INSERT OR IGNORE INTO genesis_gold_publications (genesis,request_id,parent,root,report_batch)
                              VALUES (?,?,?,?,?)""", (g.genesis, request, parent, root, retained_batch))
        except sqlite3.Error as error:
            raise CoreObservationError("Gold publication storage unavailable") from error
        return {"schema": "PGN_LIGHT_GOLD_WORK_V1", **head, "commitment": root, "work": work,
                "settlement_count": len(group)}

    def prepare_compact(self, payload):
        identities = {"head_hash", "request_id", "commitment", "scientific_root"}
        candidate = payload.get("gold_candidate")
        fields = identities | (set(payload) & {"gold_candidate", "claim"})
        if set(payload) != fields or any(not _hash(payload[key]) for key in identities):
            raise InvalidScope("Expected a scoped and signed compact Gold report")
        if "gold_candidate" in payload:
            try:
                validate_gold_candidate(candidate)
            except ValueError as error:
                raise InvalidScope(str(error)) from None
        parent, request, root, scientific_root = (payload[key] for key in
                                                  ("head_hash", "request_id", "commitment", "scientific_root"))
        g = self.gateway
        head = g._ready_head(parent, "compact Gold work")
        if "claim" in payload:
            claim = _compact_claim(payload, request)
            # A batch received from a neighbour judges the claim too; submit still requires this node's own.
            self.batches.require((g.genesis,parent,request), root, relayed=True, claim=claim)
            parameters = [request, scientific_root, None, claim, root]
        else:
            if candidate is None or root != scientific_root:
                raise InvalidScope("A follow-up Gold requires the original audited commitment")
            parameters = [request, scientific_root, None, None, None]
        if candidate is not None:
            parameters.append(candidate)
        work = g._call("getpgnscientificwork", parameters)
        _wire(type(work) is dict and work.get("schema") == "PGN_NATIVE_SCIENTIFIC_WORK1"
              and work.get("parent") == parent and work.get("request_id") == request
              and work.get("genesis") == g.genesis and work.get("accepted") is False
              and work.get("report_root") == scientific_root
              and work.get("gold_candidate") == candidate
              and work.get("height") == head["head_height"] + 1, "native compact Gold work")
        g._ready_head(parent, "compact Gold work")
        if "claimed_gold_block" in work:
            _wire(candidate is not None and _hash(work["claimed_gold_block"]), "active-chain Gold claim")
            return {"schema": "PGN_LIGHT_GOLD_WORK_V1", **head, "commitment": root, "work": work,
                    "settlement_count": 0}
        try:
            with closing(sqlite3.connect(self.database)) as db, db:
                db.execute("""INSERT OR IGNORE INTO genesis_gold_publications (genesis,request_id,parent,root)
                              VALUES (?,?,?,?)""", (g.genesis, request, parent, root))
                if "claim" in payload and rules_for(g.genesis).report_audits_from:
                    self.batches.remember_quote(db, (g.genesis, parent, request), root, claim)
        except sqlite3.Error as error:
            raise CoreObservationError("Gold publication storage unavailable") from error
        return {"schema": "PGN_LIGHT_GOLD_WORK_V1", **head, "commitment": root, "work": work,
                "settlement_count": 0}

    def _note_gold(self, event, payload, **facts):
        """The miner only gets a code back: the reason of Core is written here, for a Gold this node prepared."""
        try:
            key = self.gateway.genesis, payload["request_id"], payload["head_hash"], payload["commitment"]
            with closing(sqlite3.connect(self.database)) as db:
                known = db.execute("""SELECT 1 FROM genesis_gold_publications
                                      WHERE genesis=? AND request_id=? AND parent=? AND root=?""", key).fetchone()
            if known is None or not Path(self.database).is_file():
                return  # anything may be sent to a node: only its own Golds are followed (and no file for a test in memory)
            journal = self.__dict__.get("_gold_journal")
            if journal is None:
                journal = self.__dict__["_gold_journal"] = GoldJournal(Path(self.database).parent, "node")
            journal.note(event, key[1], parent=key[2], **facts)
        except Exception:
            return  # the journal never decides anything

    def submit(self, payload):
        try:
            receipt = self._submit(payload)
        except Exception as error:
            # A head that moved and a Core that did not answer are not refusals: the same Gold is tried again.
            event = ("head_changed" if isinstance(error, HeadChanged)
                     else "not_confirmed" if isinstance(error, CoreObservationError) else "refused")
            self._note_gold(event, payload, reason=error)
            raise
        self._note_gold("accepted", payload, height=receipt["height"], block=receipt["block"])
        return receipt

    def _submit(self, payload):
        def _gold_template(parent, parameters):
            """Attach only the locally approved payment for this exact Gold parent."""
            import logging

            gateway = self.gateway
            payment_file = Path(self.database).with_name("certified-audit-payment.json")
            try:
                with payment_file.open("rb") as stream:
                    raw = stream.read(1024 * 1024 + 1)
                if len(raw) > 1024 * 1024:
                    raise ValueError("Audit payment exceeds the local input limit")
                record = json.loads(raw)
                if type(record) is not dict or set(record) != {"genesis", "parent", "payout"}:
                    raise ValueError("Invalid local audit payment envelope")
                if record["genesis"] == gateway.genesis and record["parent"] == parent:
                    payout = record["payout"]
                    if type(payout) is not dict or set(payout) != {"authorization", "payments"}:
                        raise ValueError("Invalid native audit payment")
                    # Core checks the native payment commitment, quorum, reserve and cursor.
                    with_payout = list(parameters)
                    with_payout.extend([None] * (12 - len(with_payout)))
                    with_payout[11] = payout
                    try:
                        return gateway._call("getpgnscientifictemplate", with_payout)
                    except CoreObservationError:
                        gateway._ready_head(parent, "Gold publication")
                        logging.warning("Core could not include the local audit payment at %s", parent)
            except FileNotFoundError:
                pass
            except (OSError, ValueError, RecursionError):
                logging.warning("Could not read the local audit payment at %s", parent)
            # Pillar (11 Dec 2026): one Gold, one block, one payment. The open audit witness (10) and the
            # rosette claims (9) only ride along. One receipt that Core refuses failed the whole template, and
            # the Gold was retried until its parent moved: every Gold of a node died on its machine (Robert,
            # 10 Dec from block 20). The Gold is kept: without the witness, then without the rosettes too;
            # another block carries what is left out.
            attempts = gold_template_attempts(parameters)
            for number, (_, attempt) in enumerate(attempts):
                try:
                    return gateway._call("getpgnscientifictemplate", attempt)
                except CoreObservationError as refused:
                    if number + 1 == len(attempts):
                        raise
                    gateway._ready_head(parent, "Gold publication")
                    logging.warning("Gold template refused at %s (%s): retried without %s", parent,
                                    str(refused)[:300], attempts[number + 1][0])

        names = {"head_hash", "request_id", "commitment", "proof"}
        compact = type(payload) is dict and "claim" in payload
        allowed = names | {"claim", "audit_receipts"} if compact else names
        legacy = type(payload) is dict and payload.get("legacy_followup") is True
        if legacy and not compact:
            allowed = allowed | {"legacy_followup"}
        header_time = payload.get("header_time") if type(payload) is dict else None
        if type(payload) is dict and "header_time" in payload and (
                type(header_time) is not int or not 0 < header_time < 1 << 63):
            raise InvalidScope("Expected the candidate time of a compact Gold claim")
        if (type(payload) is not dict or set(payload) - {"header_time"} != allowed
                or any(not _hash(payload[key]) for key in names - {"proof"})
                or type(payload["proof"]) is not str or not 0 < len(payload["proof"]) <= MAX_PROOF_HEX):
            raise InvalidScope("Expected a bounded scoped signed Gold proof")
        request, parent, root, proof = (payload[k] for k in ("request_id", "head_hash", "commitment", "proof"))
        try:
            raw = canonical_hex(proof)
            envelope = pushed_payload(raw, b"PGNPROOF-UNAPPROVED-1")
            individual = envelope.startswith(AUDITED_GOLD_BLOCK + _id(request))
            if not individual and not envelope.startswith(SCIENCE_BLOCK + _id(request)):
                raise ValueError("Gold proof covers a different report")
        except ValueError:
            raise InvalidScope("Expected a native proof for the reserved Gold report") from None
        g = self.gateway
        followup = (individual or legacy) and not compact and g.archive_free_gold
        domain = SCIENCE_BLOCK if legacy else AUDITED_GOLD_BLOCK
        if ((compact or followup) != g.archive_free_gold or (individual and not g.archive_free_gold)
                or (header_time is not None and not (compact or followup))
                or (followup and not envelope.startswith(domain + _id(request) + canonical_hex(root, 32)))):
            raise InvalidScope("Wrong Gold proof format for the selected network and report")
        claim = audits = None
        if compact:
            claim = _compact_claim(payload, request)
            self.batches.require((g.genesis,parent,request), root, claim=claim)
            audits = payload["audit_receipts"]
            if audits is not None:
                _compact_envelope(audits, RECEIPT_TAG, 2 * MAX_GOLD_SCRIPT_BYTES)
        time_field = struct.pack("<q", header_time) if header_time is not None else b""
        digest = (sha256(serialize(raw) + serialize(bytes.fromhex(claim)) +
                         serialize(bytes.fromhex(audits) if audits else b"") + time_field).hexdigest()
                  if compact else sha256(raw + time_field).hexdigest())
        key = g.genesis, request, parent, root
        read = """SELECT proof_hash,candidate_hash,candidate_block,candidate_height,report_batch FROM genesis_gold_publications
                  WHERE genesis=? AND request_id=? AND parent=? AND root=?"""
        try:
            with closing(sqlite3.connect(self.database)) as db:
                stored = db.execute(read, key).fetchone()
            if stored is None:
                raise InvalidScope("Unknown prepared Gold publication")
            if stored[0] is not None and stored[0] != digest:
                raise InvalidScope("Gold publication already holds a different proof")
            retry_after_reorg = ((compact or followup) and stored[0] is not None and stored[2] is None
                                 and g._head()["head_hash"] == parent)
            if stored[0] is None or retry_after_reorg:
                head = g._ready_head(parent, "Gold publication")
                deposits = None
                if compact:
                    budget = publication_receipt_budget(proof, claim)
                    height = head["head_height"] + 1
                    if rules_for(g.genesis).autonomous_audits_active(height):
                        deposits = self._deposit_template(parent, height, request, claim, root)
                        budget -= sum(11 + len(script) // 2 for script in deposits)
                        if budget < 0:
                            raise InvalidScope("Autonomous deposits exceed the Gold block budget")
                    successor = ()
                    if self.plan_approvals is not None:
                        claim_payload = _claim_payload(claim)
                        proposed = self.plan_approvals.scripts_for(head, claim_payload, self.plan_nears_exhaustion)
                        # Two extra outputs plus the native commitment output.
                        successor_bytes = sum(map(len, proposed)) + 128
                        if proposed and successor_bytes <= budget:
                            successor = tuple(script.hex() for script in proposed)
                            budget -= successor_bytes
                    if audits is not None and len(audits) // 2 > budget:
                        # Keep all valid receipts from a retained legacy intent.
                        # Its original digest still keys retries of this candidate.
                        self.receipts.stage({"head_hash": parent, "receipt": audits})
                        audits = self.receipts.collect({"head_hash": parent, "winner": request,
                                                        "max_bytes": budget})["receipt"] if budget else None
                    parameters = [proof, None, None, None, claim, root, audits, *successor]
                    remaining = budget - (len(audits) // 2 if audits else 0)
                    witness = None
                    open_audits = getattr(g, "open_audits", None)
                    if g.early_audit_challenges is not None or open_audits is not None:
                        witness_budget = remaining - 9
                        # Issuer-free chains (plan 81 step 3): the open audit receipts this node holds.
                        # The early broker stays on there for ticket authorizations: open audits come first.
                        if witness_budget > 0:
                            if open_audits is not None:
                                witness = open_audits.collect(request, witness_budget, expected_head=parent)
                            else:
                                witness = g.early_audit_challenges.collect(head, request, witness_budget)
                        if witness is not None:
                            # The witness counts in the 2 MB of the block like any other byte.
                            remaining -= len(witness) // 2 + 9
                    if self.rosettes is not None and remaining > 0:
                        try:
                            rosette_script = self.rosettes.for_block(parent, remaining, proof=proof)
                        except CoreObservationError:
                            # A relay fault leaves its claims queued for a later Gold.
                            rosette_script = None
                        if rosette_script is not None:
                            parameters.extend([None] * (9 - len(parameters)))
                            parameters.append(rosette_script)
                    if witness is not None:
                        parameters.extend([None] * (10 - len(parameters)))
                        parameters.append(witness)
                elif followup:
                    parameters = [proof]
                    # A further Gold of an audited range is a Gold like any other: it carries the waiting near
                    # misses too, and those of its own range only up to its place (Robert, 17 Dec 2026).
                    if self.rosettes is not None:
                        try:
                            rosette_script = self.rosettes.for_block(parent, publication_receipt_budget(proof, ""),
                                                                     gold=(request, proof))
                        except CoreObservationError:
                            rosette_script = None  # the Gold goes without them; the next one carries them
                        if rosette_script is not None:
                            parameters.extend([None] * (9 - len(parameters)))
                            parameters.append(rosette_script)
                elif stored[4] is not None:
                    parameters = [proof, root, None, json.loads(stored[4])["commitment"]]
                else:
                    parameters = [proof, root]
                if header_time is not None:
                    parameters.extend([None] * (12 - len(parameters)))
                    parameters.append(header_time)
                if deposits is not None:
                    parameters.extend([None] * (14 - len(parameters)))
                    parameters.append(deposits)
                    g._ready_head(parent, "Autonomous Gold publication")
                template = (_gold_template(parent, parameters) if (compact or followup) else
                            g._call("getpgnscientifictemplate", parameters))
                _wire(type(template) is dict and template.get("work_verified") is True
                      and template.get("accepted") is False and template.get("parent") == parent
                      and template.get("height") == head["head_height"] + 1 and _hash(template.get("hash"))
                      and type(template.get("block")) is str, "native signed Gold template")
                with closing(sqlite3.connect(self.database)) as db, db:
                    db.execute("""UPDATE genesis_gold_publications
                                  SET proof_hash=?,candidate_hash=?,candidate_block=?,candidate_height=?
                                  WHERE genesis=? AND request_id=? AND parent=? AND root=?
                                  AND (proof_hash IS NULL OR (proof_hash=? AND candidate_block IS NULL))""",
                               (digest, template["hash"], template["block"], template["height"], *key, digest))
                    stored = db.execute(read, key).fetchone()
                if stored[0] != digest:
                    raise InvalidScope("Gold publication already holds a different proof")
        except sqlite3.Error as error:
            raise CoreObservationError("Gold publication storage unavailable") from error
        _, block_hash, block, height, retained_batch = stored
        head = g._head()
        if not self.included(head, height, block_hash):
            if head["head_hash"] != parent or not head["ready"]:
                raise HeadChanged("The reserved Gold parent moved before admission")
            if block is None:
                raise HeadChanged("Gold was removed while confirming the submission")
            decision = g._call("submitblock", [block])
            head = g._head()
            if not self.included(head, height, block_hash):
                if decision is not None:
                    # Its word stays on this node (gateway log and Gold journal), as in _call.
                    raise InvalidScope("Core refused the signed Gold candidate") from RuntimeError(str(decision)[:200])
                raise CoreObservationError("Gold inclusion is still unconfirmed")
        if compact or followup:
            # Leave only the receipt identifiers for idempotent retries.
            try:
                with closing(sqlite3.connect(self.database)) as db, db:
                    if compact:
                        self.batches.accept(db,(g.genesis,parent,request),root,block_hash,height)
                    db.execute("""UPDATE genesis_gold_publications SET candidate_block=NULL
                                  WHERE genesis=? AND request_id=? AND parent=? AND root=?""", key)
            except sqlite3.Error as error:
                raise CoreObservationError("Could not clear accepted compact Gold bytes") from error
            if audits is not None:
                self.receipts.settled(head["head_hash"])
        elif retained_batch is not None:
            batch = json.loads(retained_batch)
            plan = g.initial_plan if batch["anchor"] == g.genesis else ""
            verified = g._call("pgnpreviewticketlane", [batch["anchor"], plan, batch["signer"], batch["round"],
                           None, None, batch["witness"], block_hash, None, True, head["head_hash"]])
            _wire(type(verified) is dict and verified.get("batch_anchor_verified") is True
                  and verified.get("batch_count") == batch["count"], "retained Gold report batch")
            requests = verified.get("batch_requests")
            if batch["anchor"] == g.genesis and requests is not None:
                _wire(type(requests) is list and len(requests) == batch["count"]
                      and all(_hash(request) for request in requests)
                      and len(set(requests)) == len(requests), "authenticated Gold batch requests")
                self.index_batch(block_hash, height, requests)
        return {"schema": "PGN_LIGHT_GOLD_SUBMIT_V1", **head, "request_id": request, "block": block_hash,
                "height": height, "parent": parent, "accepted": True}

    def index_batch(self, block_hash, height, requests):
        try:
            with closing(sqlite3.connect(self.database)) as db, db:
                db.executemany("""INSERT OR IGNORE INTO genesis_gold_batch_reports
                    (genesis,request_id,block_hash,height) VALUES (?,?,?,?)""",
                    ((self.gateway.genesis, request, block_hash, height) for request in requests))
        except sqlite3.Error as error:
            raise CoreObservationError("Gold report batch index unavailable") from error

    def recheck_quote(self, head, request, report, batch_anchor):
        g = self.gateway
        owner,root,ticket,_,round_index,_=report
        quote = g.planned_work(dict(anchor=g.genesis,actor_script=owner,round=round_index,
            head_hash=head["head_hash"],batch_anchor=batch_anchor,engine_contract=True))["work"]
        _wire(quote.get("request_id")==request and quote.get("ticket_id")==ticket
              and quote.get("committed_report_root")==root, "exact Gold recheck report")
        return quote.get("self_recheck_permitted") is True and _hash(quote.get("audit_seed"))

    def verify_recheck(self, head, request, batch_anchor):
        g = self.gateway
        try:
            with closing(sqlite3.connect(self.database)) as db:
                accepted = g.audit_queue.recheck_scope(db,request,head["head_hash"])
                if accepted is not None:
                    if accepted != batch_anchor:
                        raise InvalidScope("Gold audit cannot switch its signed batch")
                    # This scope was persisted only after Core verified the
                    # batch at this exact predecessor and the owner signed.
                    return
                report = g.audit_queue.report(db,request)
                row = db.execute("""SELECT height FROM genesis_gold_batch_reports
                      WHERE genesis=? AND request_id=? AND block_hash=?""",
                    (g.genesis,request,batch_anchor)).fetchone()
        except sqlite3.Error as error:
            raise CoreObservationError("Gold report batch index unavailable") from error
        if (row is None or not 0 < row[0] < head["head_height"]
                or g._call("getblockhash",[row[0]]) != batch_anchor
                or not self.recheck_quote(head,request,report,batch_anchor)):
            raise InvalidScope("The Gold recheck requires a verified batch and later seed")

    def recheck_work(self, actor, head, after):
        """Find an owner assignment backed by a confirmed report and a later seed."""
        g = self.gateway
        cursor = ("" if after is None else f"{after:016x}", 1 << 31, "")
        canonical = {}
        try:
            while True:
                with closing(sqlite3.connect(self.database)) as db:
                    page = db.execute("""SELECT r.request_id,r.ticket_id,r.range_hex,r.actor_script,r.round,
                                r.report_root,r.signature,b.block_hash,b.height,s.batch_anchor
                            FROM planned_reports r JOIN genesis_gold_batch_reports b USING(genesis,request_id)
                            LEFT JOIN genesis_audit_rechecks s ON s.genesis=r.genesis AND s.request_id=r.request_id
                                AND s.parent=?
                            WHERE r.genesis=? AND r.anchor=? AND r.actor_script=?
                                AND (r.range_hex,b.height,b.block_hash) > (?,?,?)
                                AND b.height<? AND (s.batch_anchor=b.block_hash OR (s.batch_anchor IS NULL
                                  AND NOT EXISTS (SELECT 1 FROM genesis_audit_nonces n
                                    WHERE n.genesis=r.genesis AND n.request_id=r.request_id)))
                            ORDER BY r.range_hex,b.height,b.block_hash LIMIT 32""",
                        (head["head_hash"],g.genesis,g.genesis,actor,*cursor,head["head_height"])).fetchall()
                if not page:
                    return None
                cursor = (page[-1][2],page[-1][8],page[-1][7])
                settled = g.audit_queue.settled_requests(list(dict.fromkeys(row[0] for row in page)),
                                                        head["head_hash"])
                for request,ticket,number,owner,round_index,root,signature,anchor,height,bound in page:
                    if request in settled:
                        continue
                    if height not in canonical:
                        canonical[height] = g._call("getblockhash",[height])
                    if canonical[height] != anchor:
                        continue
                    with closing(sqlite3.connect(self.database)) as db:
                        phases = set(db.execute("""SELECT phase,slot FROM genesis_audit_dialogue
                            WHERE genesis=? AND request_id=? AND parent=?""",
                            (g.genesis,request,head["head_hash"])))
                    phase = "reveal" if ("release",0) in phases else "commit"
                    slot = next((i for i in (0,1) if (phase,i) not in phases),None)
                    if slot is None:
                        continue
                    if bound!=anchor and not self.recheck_quote(
                            head,request,(owner,root,ticket,number,round_index,signature),anchor):
                        continue
                    return dict(request_id=request,ticket_id=ticket,range=str(int(number,16)),owner=owner,
                                round=round_index,report_root=root,report_signature=signature,slot=slot,
                                batch_anchor=anchor,nonce=None,quotes=None)
        except sqlite3.Error as error:
            raise CoreObservationError("Gold report batch index unavailable") from error

    def included(self, head, height, block_hash):
        return head["head_height"] >= height and self.gateway._call("getblockhash", [height]) == block_hash
