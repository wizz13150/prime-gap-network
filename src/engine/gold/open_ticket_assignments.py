"""Allocate the issuer's exclusive native ranges to authenticated wallet requests."""

from base64 import b64decode
from contextlib import closing
from functools import lru_cache
from hashlib import sha256
from pathlib import Path
import json
from secrets import token_hex
import sqlite3
from struct import pack
from time import time

from active_frontier import WIDTH as ACTIVE_FRONTIER_WIDTH
from compact_audit_relay import AUDIT_LEASE_SECONDS
from early_gold_challenges import add_audit_relaunch
from epoch_issuance import EpochIssuance
from genesis_audit_queue import exact_audit_states, settled_audit_requests
from gold_audit_proof import GoldReport
from horizon_gold_proof import canonical_hex, compact
from lease_epoch import (FINAL_RECEIPT_GRACE_SECONDS, TICKET_HOUR_SECONDS, audit_reissue_challenge,
                         epoch_lease_reference)
from light_gateway import (ActorOrRoundNotAssigned, CoreObservationError, HeadChanged, InvalidScope,
                           RoundAlreadyAudited, TicketAssignmentRejected,
                           TicketPlanInactive, _hash, _uint, _validate_signature, _wire)
from native_active_work import NativeActiveWork
from gold_chain_rules import rules_for
from self_reservations import SelfReservations
from ticket_intent import _script, assigned_ticket_challenge, early_ticket_challenge, scoped_audit_challenge


TICKET_REGISTRIES = ("open_gold_tickets", "work_epoch_leases", "replica_gold_tickets")
LOCAL_TICKET_REGISTRIES = TICKET_REGISTRIES[:-1]


def audits_continue_in_block():
    """A ticket already in a block when its hour ends keeps auditing its other Golds (Alex, 7 December 2026).

    Its hour never moves: only its auditors are relaunched, on their own clock, and the screen says
    "In a block". Return False to archive such a ticket at its hour like any other.
    """
    return True


class OpenTicketAssignments:
    def __init__(self, database, issuer, *, clock=time, epoch_issuer=None, epoch_fallback_issuer=None,
                 branch_availability=False,
                 signed_active_frontier=False):
        self.database, self.issuer, self.clock = database, issuer, clock
        self.epoch_issuer = epoch_issuer
        self.epoch_fallback_issuer = epoch_fallback_issuer
        self.branch_availability = branch_availability
        self.signed_active_frontier = signed_active_frontier
        self.accepted_work_time = None
        self.unreported_hour_error = None
        self.unaudited_hour_error = None
        with closing(sqlite3.connect(database)) as db, db:
            EpochIssuance.initialize(db)
            if db.execute("SELECT 1 FROM sqlite_master WHERE type='table' AND name='challenges'").fetchone():
                add_audit_relaunch(db)
            db.execute("""CREATE TABLE IF NOT EXISTS open_gold_tickets (
                genesis TEXT NOT NULL, anchor TEXT NOT NULL, issuer TEXT NOT NULL,
                owner TEXT NOT NULL, client_round INTEGER NOT NULL, issuer_round INTEGER NOT NULL,
                request_id TEXT NOT NULL, expires INTEGER NOT NULL, proof TEXT NOT NULL,
                PRIMARY KEY(genesis,anchor,owner,client_round), UNIQUE(genesis,anchor,issuer,issuer_round))""")
            db.execute("""CREATE INDEX IF NOT EXISTS open_gold_tickets_by_request
                       ON open_gold_tickets(genesis,request_id)""")
            db.execute("""CREATE TABLE IF NOT EXISTS replica_gold_tickets (
                genesis TEXT NOT NULL,request_id TEXT NOT NULL,owner TEXT NOT NULL,
                issuer TEXT NOT NULL,expires INTEGER NOT NULL,proof TEXT NOT NULL,
                PRIMARY KEY(genesis,request_id))""")
            for table in ("open_gold_tickets", "replica_gold_tickets"):
                if not any(column[1] == "submitted" for column in db.execute(f"PRAGMA table_info({table})")):
                    db.execute(f"ALTER TABLE {table} ADD COLUMN submitted INTEGER NOT NULL DEFAULT 0")
            db.execute("""CREATE INDEX IF NOT EXISTS open_gold_tickets_by_expiry
                       ON open_gold_tickets(genesis,anchor,issuer,submitted,expires,issuer_round)""")
            db.execute("""CREATE TABLE IF NOT EXISTS expired_gold_reports (
                genesis TEXT NOT NULL,request_id TEXT NOT NULL,lease_proof TEXT NOT NULL,
                expired_at INTEGER NOT NULL,evidence TEXT NOT NULL,replacement_proof TEXT,
                PRIMARY KEY(genesis,request_id,lease_proof))""")
            db.execute("""CREATE INDEX IF NOT EXISTS expired_gold_reports_by_replacement
                ON expired_gold_reports(genesis,request_id,replacement_proof) WHERE replacement_proof IS NOT NULL""")

    def expire_audits(self, gateway, head, anchor):
        chain, tip, now = gateway.genesis, head["head_hash"], int(self.clock())
        scope = chain, anchor, self.issuer.script, chain, anchor
        due_sql = """WITH owned AS (
            SELECT genesis,request_id,owner,issuer,proof,expires FROM open_gold_tickets
            WHERE genesis=? AND anchor=? AND issuer=?
            UNION ALL
            SELECT genesis,request_id,owner,issuer,proof,expires FROM work_epoch_leases
            WHERE genesis=? AND anchor=?
        )
        SELECT c.request,c.owner,t.proof,c.report,c.head,c.audit_deadline,t.expires FROM challenges c JOIN owned t
                ON t.genesis=c.chain AND t.request_id=c.request AND t.owner=c.owner AND t.issuer=c.challenger
            WHERE c.audit_deadline<=? AND c.report IS NOT NULL AND c.receipt IS NULL"""
        verified_sql = due_sql.replace("c.receipt IS NULL", "c.receipt IS NOT NULL")
        # A ticket already in a block keeps its hour; only its auditors are relaunched, once per audit lease.
        due_sql += f" AND (c.audit_relaunch IS NULL OR c.audit_relaunch<={now - AUDIT_LEASE_SECONDS})"
        # A day after E without its miner's final receipt, relaunching its auditors serves nothing: it is closed.
        due_sql += f" AND NOT (c.audit_relaunch IS NOT NULL AND c.audit_deadline<={now - FINAL_RECEIPT_GRACE_SECONDS})"
        unfinished_legacy = """chain=? AND audit_deadline IS NULL AND report IS NOT NULL AND receipt IS NULL"""
        expired = []
        reoffered = False

        def left_the_chain(block):
            try:
                return gateway._call("getblockheader", [block])["confirmations"] < 1
            except CoreObservationError as error:
                return getattr(error.__context__, "code", None) == -5  # Core does not know this block.

        try:
            with closing(sqlite3.connect(self.database)) as db, db:
                self.hold_ticket_hours(db, chain)
                self.close_unreported_hours(db, chain, anchor, now)
                if getattr(gateway, "early_audit_challenges", None) is not None:
                    self.close_unaudited_hours(db, gateway, head, anchor, now)
                # A verified report only waits for the next Gold block. Once the chain has dropped the block
                # that drew its audits, no block can take it any more and its hour applies like any other.
                verified = db.execute(verified_sql, (*scope, now)).fetchall()
                dropped = {block for block in {row[4] for row in verified} if left_the_chain(block)}
                for request, block in {(row[0], row[4]) for row in verified if row[4] in dropped}:
                    db.execute("""UPDATE challenges SET receipt=NULL,verified_auditors=NULL
                        WHERE chain=? AND request=? AND head=? AND audit_deadline<=?""", (chain, request, block, now))
                db.commit()
                legacy = db.execute(f"SELECT 1 FROM challenges WHERE {unfinished_legacy} LIMIT 1", (chain,)).fetchone()
                if legacy is None and db.execute(due_sql + " LIMIT 1", (*scope, now)).fetchone() is None:
                    return []
                db.execute("BEGIN IMMEDIATE")
                if legacy is not None:
                    db.execute(f"""UPDATE challenges AS c SET audit_deadline=coalesce(
                        (SELECT min(l.expires_at) FROM compact_gold_audit_slots s
                         JOIN compact_gold_audit_leases l USING (genesis,id)
                         WHERE s.genesis=c.chain AND s.request_id=c.request
                           AND json_extract(CAST(s.job AS TEXT),'$.report_block')=c.report
                           AND json_extract(CAST(s.job AS TEXT),'$.seed_block')=c.head), ?)
                        WHERE {unfinished_legacy}""", (now + AUDIT_LEASE_SECONDS, chain))
                due = db.execute(due_sql + " ORDER BY c.audit_deadline,c.request", (*scope, now)).fetchall()
                for start in range(0, len(due), 100):
                    group = due[start:start + 100]
                    settled = settled_audit_requests(gateway._call, [row[0] for row in group], tip)
                    for request, owner, lease, report, seed, deadline, compute_deadline in group:
                        if request in settled:
                            continue
                        if self._reoffer_expired_audits(db, gateway, head, anchor, request, report, seed, now, compute_deadline):
                            reoffered = True
                            continue
                        self._archive_expired(db, chain, request, owner, lease, report, seed, deadline, now)
                        for registry in LOCAL_TICKET_REGISTRIES:
                            db.execute(f"""UPDATE {registry} SET submitted=0,expires=?
                                WHERE genesis=? AND request_id=? AND proof=?""", (now, chain, request, lease))
                        expired.append(request)
                if expired or reoffered:
                    gateway._ready_head(tip, "expired Gold audit requeue")
        except sqlite3.Error as error:
            raise CoreObservationError("Expired Gold audit requeue unavailable") from error
        if expired or reoffered:
            gateway.gold_settlement.batches.early_reports_changed()
        return expired

    # Rows whose deadline is not yet the ticket's single hour E: older tickets, whose report or audit restart
    # had moved it. Only ever lowered to E, never raised: E = issue + 1 h on this issuer's clock.
    LATE_HOURS = """FROM challenges c JOIN work_epoch_leases t
        ON t.genesis=c.chain AND t.request_id=c.request AND t.owner=c.owner
        WHERE c.chain=? AND t.issued_time>0 AND (c.audit_deadline IS NULL OR c.audit_deadline>t.issued_time+?)"""

    def hold_ticket_hours(self, db, chain):
        """Bring every local ticket back to its single hour E = issue + 1 h. Never stops the expiry pass."""
        try:
            if db.execute("SELECT 1 " + self.LATE_HOURS + " LIMIT 1", (chain, TICKET_HOUR_SECONDS)).fetchone() is None:
                return 0
            db.execute("BEGIN IMMEDIATE")
            changed = db.execute("""UPDATE challenges AS c SET audit_deadline=(
                    SELECT min(t.issued_time)+? FROM work_epoch_leases t
                    WHERE t.genesis=c.chain AND t.request_id=c.request AND t.owner=c.owner AND t.issued_time>0)
                WHERE rowid IN (SELECT c.rowid """ + self.LATE_HOURS + ")",
                                 (TICKET_HOUR_SECONDS, chain, TICKET_HOUR_SECONDS)).rowcount
            db.commit()
            return changed
        except sqlite3.Error as error:
            db.rollback()
            self.unreported_hour_error = str(error)
            return 0

    UNREPORTED_DUE = """SELECT t.ordinal,t.request_id,t.owner,t.proof,t.issued_time FROM work_epoch_leases t
        WHERE t.genesis=? AND t.anchor=? AND t.submitted=0 AND t.issued_time<=?
          AND NOT EXISTS (SELECT 1 FROM expired_gold_reports e
                          WHERE e.genesis=t.genesis AND e.request_id=t.request_id AND e.lease_proof=t.proof)
          AND NOT EXISTS (SELECT 1 FROM work_epoch_verified_ranges v WHERE v.epoch=t.epoch AND v.ordinal=t.ordinal)
          AND NOT EXISTS (SELECT 1 FROM compact_gold_reports r
                          WHERE r.genesis=t.genesis AND r.request_id=t.request_id AND r.actor_script=t.owner)
          AND NOT EXISTS (SELECT 1 FROM challenges c WHERE c.chain=t.genesis AND c.request=t.request_id
                          AND c.owner=t.owner AND c.report IS NOT NULL)"""

    def close_unreported_hours(self, db, chain, anchor, now):
        """Give back every ticket that reached its hour without a report, exactly like an expired report.

        The ticket keeps its signed 24-hour lease: it is archived (expired_gold_reports), so the issuer's
        window releases its range and the next draw may give it to anyone, with a reissue link for the
        other nodes. Its round moves aside, so that the same request from the same miner draws again
        instead of getting the same range back for one more hour. A failure here never stops ticket
        issuance: the ticket then simply stays reserved, and its late report is still refused.
        """
        self.unreported_hour_error = None
        try:
            tables = {row[0] for row in db.execute("SELECT name FROM sqlite_master WHERE type='table'")}
            if not {"challenges", "compact_gold_reports", "work_epoch_leases"} <= tables:
                return []
            limit = now - TICKET_HOUR_SECONDS
            if db.execute(self.UNREPORTED_DUE + " LIMIT 1", (chain, anchor, limit)).fetchone() is None:
                return []
            db.execute("BEGIN IMMEDIATE")
            closed = []
            for ordinal, request, owner, proof, issued in db.execute(self.UNREPORTED_DUE, (chain, anchor, limit)).fetchall():
                self._archive_expired(db, chain, request, owner, proof, None, None, issued + TICKET_HOUR_SECONDS, now)
                db.execute("""UPDATE work_epoch_leases SET expires=min(expires,?),client_round=?
                    WHERE genesis=? AND request_id=? AND proof=? AND submitted=0""",
                           (now, -1 - int.from_bytes(ordinal, "little"), chain, request, proof))
                closed.append(request)
            db.commit()
            return closed
        except sqlite3.Error as error:
            db.rollback()
            self.unreported_hour_error = str(error)
            return []

    # A report received in time (submitted=1) whose audit dialogue is gone: the issuer retires it once Core
    # reports its audits settled at the tip. If that settlement leaves the chain, nothing reopens it.
    UNAUDITED_DUE = """SELECT t.ordinal,t.request_id,t.owner,t.proof,t.issued_time,t.issuer FROM work_epoch_leases t
        WHERE t.genesis=? AND t.anchor=? AND t.submitted=1 AND t.issued_time>0 AND t.issued_time<=?
          AND NOT EXISTS (SELECT 1 FROM expired_gold_reports e
                          WHERE e.genesis=t.genesis AND e.request_id=t.request_id AND e.lease_proof=t.proof)
          AND NOT EXISTS (SELECT 1 FROM work_epoch_verified_ranges v WHERE v.epoch=t.epoch AND v.ordinal=t.ordinal)
          AND NOT EXISTS (SELECT 1 FROM challenges c WHERE c.chain=t.genesis AND c.request=t.request_id
                          AND c.owner=t.owner AND c.report IS NOT NULL)"""
    UNAUDITED_REASON = "report_without_audit"

    def close_unaudited_hours(self, db, gateway, head, anchor, now):
        """At E, give back a ticket whose report came in time but has no audit on the best chain.

        Seen on WIZZ on 7 December 2026: the audits of 22 reports were settled in blocks of a branch that
        was later abandoned. The issuer had already retired their audit dialogue (retire_early_audit), so
        no expiry path saw them any more and their ranges stayed held for good. Such a ticket is closed at
        E like any other unaudited report: archived with its report as evidence (expired_gold_reports,
        reason report_without_audit), and its range goes back to the pool. E itself never moves.

        Kept as they are: tickets whose audits Core reports settled at this tip, and tickets whose Gold is
        in a block of the best chain (their audits continue, Alex, 7 December 2026). A Gold published only
        on an abandoned branch has no block: its ticket is closed like the others, its report kept as
        evidence. Any failure, Core's included, closes nothing and never stops ticket issuance.
        """
        self.unaudited_hour_error = None
        chain, tip, height = gateway.genesis, head["head_hash"], head["head_height"]
        try:
            tables = {row[0] for row in db.execute("SELECT name FROM sqlite_master WHERE type='table'")}
            if not {"challenges", "compact_gold_reports", "work_epoch_leases", "expired_gold_reports"} <= tables:
                return []
            limit = now - TICKET_HOUR_SECONDS
            due = db.execute(self.UNAUDITED_DUE, (chain, anchor, limit)).fetchall()
            if not due:
                return []
            kept = self._kept_on_branch(gateway, tip, height)
            unknown = [row[1] for row in due if row[1] not in kept]
            for start in range(0, len(unknown), 100):
                kept.update(settled_audit_requests(gateway._call, unknown[start:start + 100], tip))
            close = {}
            for row in due:
                if row[1] in kept:
                    continue
                try:
                    in_block = self._gold_in_best_chain(db, gateway, head, anchor, row[1], row[5], row[3])
                except CoreObservationError as error:
                    # Undecided: this ticket waits for the next pass, the others are not held up by it.
                    self.unaudited_hour_error = f"{row[1]}: {error or type(error).__name__}"
                    continue
                if in_block:
                    kept.add(row[1])
                else:
                    close[row[1]] = row
            # Settled on this chain, or in one of its blocks: still true on every later block of the same chain.
            self._kept_branch = tip, height, frozenset(kept & {row[1] for row in due})
            if not close:
                return []
            db.execute("BEGIN IMMEDIATE")
            closed = []
            for row in db.execute(self.UNAUDITED_DUE, (chain, anchor, limit)).fetchall():
                ordinal, request, owner, proof, issued, _ = row
                if close.get(request) != row:
                    continue
                self._archive_expired(db, chain, request, owner, proof, None, None, issued + TICKET_HOUR_SECONDS, now)
                db.execute("""UPDATE expired_gold_reports SET evidence=json_set(evidence,'$.reason',?)
                    WHERE genesis=? AND request_id=? AND lease_proof=?""",
                           (self.UNAUDITED_REASON, chain, request, proof))
                db.execute("""UPDATE work_epoch_leases SET submitted=0,expires=min(expires,?),client_round=?
                    WHERE genesis=? AND request_id=? AND proof=? AND submitted=1""",
                           (now, -1 - int.from_bytes(ordinal, "little"), chain, request, proof))
                closed.append(request)
            db.commit()
            return closed
        except (sqlite3.Error, CoreObservationError, KeyError, TypeError, ValueError) as error:
            if db.in_transaction:
                db.rollback()
            self.unaudited_hour_error = str(error) or type(error).__name__
            return []

    def _kept_on_branch(self, gateway, tip, height):
        cached = getattr(self, "_kept_branch", None)
        if cached is None:
            return set()
        old_tip, old_height, kept = cached
        if old_tip == tip or (old_height <= height and gateway._call("getblockhash", [old_height]) == old_tip):
            return set(kept)
        return set()  # The chain was reorganized: ask Core again.

    @staticmethod
    def _gold_in_best_chain(db, gateway, head, anchor, request, issuer, proof):
        """True when the ticket's Gold is in a block of the best chain (same test as _reoffer_expired_audits)."""
        batches = db.execute("""SELECT b.height,b.block FROM compact_gold_batch_members m
            JOIN compact_gold_batches b USING(genesis,parent,winner)
            WHERE m.genesis=? AND m.request_id=? AND b.block IS NOT NULL AND b.height<=?""",
                             (gateway.genesis, request, head["head_height"])).fetchall()
        if any(gateway._call("getblockhash", [height]) == block for height, block in batches):
            return True
        # Another node may have published it without this node recording the block. The chain knows.
        try:
            ordinal = int.from_bytes(bytes.fromhex(proof)[-8:], "little")
            _, round_index = gateway.gold_lease_epoch_at(head).locator(issuer, ordinal)
        except (AttributeError, ValueError, TypeError):
            return False
        quoted = gateway._call("pgnpreviewticketlane", dict(
            anchor=anchor, plan_witness="", round=round_index, expected_head=head["head_hash"],
            actor=issuer, lease_ordinal=ordinal, branch_availability=True))
        return type(quoted) is dict and quoted.get("request_id") == request and "published_gold_block" in quoted

    def hour_closed(self, db, chain, request, proof, now):
        """True once a local ticket without a report has passed its hour."""
        row = db.execute("SELECT issued_time FROM work_epoch_leases WHERE genesis=? AND request_id=? AND proof=?",
                         (chain, request, proof)).fetchone()
        return row is not None and type(row[0]) is int and row[0] + TICKET_HOUR_SECONDS <= now

    def ticket_hour_left(self, chain, proof):
        """Seconds left before an issued ticket without a report goes back to the pool; None if unknown."""
        try:
            with closing(sqlite3.connect(self.database, timeout=0.5)) as db:
                row = db.execute("""SELECT t.issued_time FROM work_epoch_leases t WHERE t.genesis=? AND t.proof=?
                    AND t.submitted=0 AND NOT EXISTS (SELECT 1 FROM expired_gold_reports e
                        WHERE e.genesis=t.genesis AND e.request_id=t.request_id AND e.lease_proof=t.proof)""",
                                 (chain, proof)).fetchone()
        except sqlite3.Error:
            return None
        if row is None or type(row[0]) is not int:
            return None
        return max(0, row[0] + TICKET_HOUR_SECONDS - int(self.clock()))

    @staticmethod
    def _reoffer_expired_audits(db, gateway, head, anchor, request, report, seed, now, compute_deadline):
        # The hour is absolute: an unfinished report always returns its range to the pool.
        # Only a ticket that already gave a block may stay (audits_continue_in_block), because Core never
        # reissues it and dropping its report would lose its other Golds. Its hour still never moves.
        chain = gateway.genesis
        batches = db.execute("""SELECT b.height,b.block FROM compact_gold_batch_members m
            JOIN compact_gold_batches b USING(genesis,parent,winner)
            WHERE m.genesis=? AND m.request_id=? AND b.block IS NOT NULL AND b.height<=?""",
                             (chain, request, head["head_height"])).fetchall()
        published = any(gateway._call("getblockhash", [height]) == block for height, block in batches)
        lease = db.execute("SELECT issuer,proof FROM work_epoch_leases WHERE genesis=? AND request_id=?",
                           (chain, request)).fetchone()
        if not published and lease is not None:
            # This node may have stopped before recording the block it published. The chain knows.
            try:
                ordinal = int.from_bytes(bytes.fromhex(lease[1])[-8:], "little")
                _, round_index = gateway.gold_lease_epoch_at(head).locator(lease[0], ordinal)
                quoted = gateway._call("pgnpreviewticketlane", dict(
                    anchor=anchor, plan_witness="", round=round_index, expected_head=head["head_hash"],
                    actor=lease[0], lease_ordinal=ordinal, branch_availability=True))
                published = quoted.get("request_id") == request and "published_gold_block" in quoted
            except (AttributeError, ValueError, CoreObservationError):
                pass
        if not published or not audits_continue_in_block():
            # An owner may have reported again on an already archived lease: keep both records.
            db.execute("""UPDATE expired_gold_reports SET lease_proof=lease_proof||':'||expired_at
                WHERE genesis=? AND request_id=? AND lease_proof IN (
                    SELECT proof FROM work_epoch_leases WHERE genesis=? AND request_id=?)""",
                       (chain, request, chain, request))
            return False

        db.execute("""DELETE FROM compact_gold_audit_leases WHERE genesis=? AND id IN (
            SELECT id FROM compact_gold_audit_slots
            WHERE genesis=? AND request_id=? AND answer IS NULL
            AND json_extract(CAST(job AS TEXT),'$.report_block')=?
            AND json_extract(CAST(job AS TEXT),'$.seed_block')=?)""", (chain, chain, request, report, seed))
        db.execute("""DELETE FROM compact_gold_local_audit_leases
            WHERE genesis=? AND request_id=? AND report_block=? AND seed_block=?""",
            (chain, request, report, seed))
        # The auditors get a new hour of their own; the ticket's hour (audit_deadline) stays E.
        db.execute("""UPDATE challenges SET audit_relaunch=? WHERE chain=? AND request=?
            AND report=? AND head=? AND receipt IS NULL""", (now, chain, request, report, seed))
        return True

    @staticmethod
    def _archive_expired(db, chain, request, owner, lease, report, seed, deadline, now):
        key = chain, request
        slots = db.execute("""SELECT s.id,s.job,s.owner_signature,s.answer,l.actor,l.expires_at
            FROM compact_gold_audit_slots s LEFT JOIN compact_gold_audit_leases l USING(genesis,id)
            WHERE s.genesis=? AND s.request_id=?
                AND json_extract(CAST(s.job AS TEXT),'$.report_block')=?
                AND json_extract(CAST(s.job AS TEXT),'$.seed_block')=?""", (*key, report, seed)).fetchall()
        pledge = db.execute("SELECT nonce,pledge FROM challenges WHERE chain=? AND request=?", key).fetchone()
        submitted = db.execute("SELECT * FROM compact_gold_reports WHERE genesis=? AND request_id=?", key).fetchone()
        has_local_progress = db.execute("""SELECT 1 FROM sqlite_schema
            WHERE type='table' AND name='compact_gold_local_audit_progress'""").fetchone() is not None
        local_answers = []
        if has_local_progress:
            local_answers = db.execute("""SELECT actor,worker,slot,expires_at,answer_hash
                FROM compact_gold_local_audit_progress WHERE genesis=? AND request_id=?
                  AND report_block=? AND seed_block=?""", (*key, report, seed)).fetchall()
            db.execute("""DELETE FROM compact_gold_local_audit_progress WHERE genesis=? AND request_id=?
                AND report_block=? AND seed_block=?""", (*key, report, seed))
        evidence = json.dumps(dict(owner=owner, report=report, seed=seed, deadline=deadline,
                                   pledge=pledge, submitted=submitted, slots=slots, local_answers=local_answers),
                              default=lambda value: {"hex": bytes(value).hex()}, separators=(",", ":"))
        db.execute("""INSERT INTO expired_gold_reports
            (genesis,request_id,lease_proof,expired_at,evidence) VALUES (?,?,?,?,?)""", (*key, lease, now, evidence))
        for identity, *_ in slots:
            slot_key = chain, identity
            db.execute("DELETE FROM compact_gold_audit_leases WHERE genesis=? AND id=?", slot_key)
            db.execute("DELETE FROM compact_gold_audit_slots WHERE genesis=? AND id=?", slot_key)
        db.execute("""DELETE FROM compact_gold_local_audit_leases WHERE genesis=? AND request_id=?
            AND report_block=? AND seed_block=?""", (*key, report, seed))
        db.execute("DELETE FROM challenges WHERE chain=? AND request=? AND owner=? AND receipt IS NULL", (*key, owner))
        provisional = db.execute("""SELECT b.parent,b.winner FROM compact_gold_batches b
            JOIN compact_gold_batch_members m USING(genesis,parent,winner)
            WHERE m.genesis=? AND m.request_id=? AND b.block IS NULL""", key).fetchall()
        for parent, winner in provisional:
            batch = chain, parent, winner
            db.execute("DELETE FROM compact_gold_batch_members WHERE genesis=? AND parent=? AND winner=?", batch)
            db.execute("DELETE FROM compact_gold_batches WHERE genesis=? AND parent=? AND winner=?", batch)
        db.execute("DELETE FROM compact_gold_reports WHERE genesis=? AND request_id=? AND actor_script=?", (*key, owner))
        db.execute("DELETE FROM compact_gold_assignments WHERE genesis=? AND request_id=? AND proof=?", (*key, lease))

    @staticmethod
    def require_live_challenge(db, scope, nonce):
        if db.execute("""SELECT 1 FROM expired_gold_reports WHERE genesis=? AND request_id=?
            AND json_extract(evidence,'$.pledge[0]')=? LIMIT 1""", (scope.chain, scope.request, nonce)).fetchone():
            raise InvalidScope("The report belongs to an expired audit challenge")

    @staticmethod
    def _proof_hash(proof):
        return sha256(canonical_hex(proof)).hexdigest()

    @classmethod
    def _reissue_message(cls, chain, request, ticket, previous, *, scoped=False):
        return audit_reissue_challenge(chain, request, ticket["anchor"], ticket["round"], ticket["proof"],
                                       previous, scoped=scoped)

    def certify_reissue(self, chain, request, ticket, previous_lease=None):
        replacement = ticket["proof"]
        visited = set()
        try:
            with closing(sqlite3.connect(self.database)) as db:
                while replacement not in visited:
                    visited.add(replacement)
                    replaced = db.execute("""SELECT lease_proof FROM expired_gold_reports
                        WHERE genesis=? AND request_id=? AND replacement_proof=?""",
                        (chain, request, replacement)).fetchone()
                    if replaced is None:
                        return ticket
                    replacement = replaced[0]
                    previous = self._proof_hash(replacement)
                    if previous_lease is None or previous == previous_lease:
                        break
                else:
                    raise CoreObservationError("The expired ticket lease history contains a cycle")
        except sqlite3.Error as error:
            raise CoreObservationError("Audit reissue record unavailable") from error
        scope = epoch_lease_reference(ticket["proof"])
        # The persisted replacement links to the signing key of the exact lease,
        # even if a different local key now serves the current epoch.
        signer = self.issuer if scope is None else next(
            (key for key in (self.epoch_issuer, self.epoch_fallback_issuer)
             if key is not None and key.chain == chain and key.script == scope[0]), None)
        if signer is None:
            raise CoreObservationError("The audit reissue signing key is unavailable")
        proof = signer.sign(signer.script, self._reissue_message(
            chain, request, ticket, previous, scoped=previous_lease is not None))
        return {**ticket, "previous_audit_lease": previous, "audit_reissue": proof}

    @staticmethod
    def mark_submitted(db, genesis, request):
        for table in TICKET_REGISTRIES:
            db.execute(f"UPDATE {table} SET submitted=1 WHERE genesis=? AND request_id=? AND submitted=0",
                       (genesis, request))

    def close_submitted(self, genesis, request):
        with closing(sqlite3.connect(self.database)) as db, db:
            self.mark_submitted(db, genesis, request)

    def public_deadlines(self, genesis, requests, *, display=False):
        if not requests:
            return {}
        register = {}
        try:
            with closing(sqlite3.connect(self.database)) as db, db:
                for start in range(0, len(requests), 100):
                    group = requests[start:start + 100]
                    placeholders = ",".join("?" for _ in group)
                    accepted = self._accepted_report_roots(db, genesis, group) if display else {}
                    for table in TICKET_REGISTRIES:
                        fields = "t.request_id,t.owner,t.expires"
                        if display:
                            fields += ",t.proof," + ("issued_time" if table == "work_epoch_leases" else "NULL")
                            fields += ",r.range_hex,r.round,r.count_root,r.scientific_root"
                            joins = """LEFT JOIN compact_gold_assignments a
                                ON a.genesis=t.genesis AND a.request_id=t.request_id AND a.proof=t.proof
                                LEFT JOIN compact_gold_reports r
                                ON r.genesis=a.genesis AND r.request_id=a.request_id AND r.actor_script=t.owner"""
                            committed = """AND NOT EXISTS (SELECT 1 FROM compact_gold_assignments r
                                WHERE r.genesis=t.genesis AND r.request_id=t.request_id AND r.proof<>t.proof)"""
                        else:
                            joins = ""
                            committed = ""
                        rows = db.execute(f"""SELECT {fields} FROM {table} t {joins}
                            WHERE t.genesis=? AND t.request_id IN ({placeholders}) {committed}""", (genesis, *group))
                        for request, owner, expires, *details in rows:
                            value = expires
                            if display:
                                proof, issued, number, round_index, count_root, scientific_root = details
                                try:
                                    chain_clock = epoch_lease_reference(proof) is not None
                                    report_root = (GoldReport(genesis, request, int(number, 16), round_index, owner,
                                                              count_root, scientific_root).identity[::-1].hex()
                                                   if number is not None else None)
                                except (TypeError, ValueError, IndexError):
                                    continue
                                deadline = int.from_bytes(bytes.fromhex(proof)[:8], "little") if chain_clock else expires
                                # Every report root known to come from this very lease.
                                roots = frozenset({report_root} - {None}) | accepted.get((request, owner, proof),
                                                                                       frozenset())
                                value = deadline, issued, chain_clock, proof, roots
                            register.setdefault((request, owner), value)
        except sqlite3.Error as error:
            raise CoreObservationError("Ticket deadlines are temporarily unavailable") from error
        return register

    def live_unreported(self, genesis, now, request=None):
        """The tickets this issuer gave that are still held without a report, newest issue first.

        Each row is (request, owner, physical range, issue time). A ticket given back at its hour, or past
        that hour, is no longer held. The range comes from the issuer's own signed grant of that lease.
        """
        try:
            with closing(sqlite3.connect(self.database, timeout=.2)) as db:
                tables = {row[0] for row in db.execute("SELECT name FROM sqlite_master WHERE type='table'")}
                if not {"work_epoch_leases", "active_work_grants"} <= tables:
                    return []
                given_back = ("""AND NOT EXISTS (SELECT 1 FROM expired_gold_reports e WHERE e.genesis=t.genesis
                                 AND e.request_id=t.request_id AND e.lease_proof=t.proof)"""
                              if "expired_gold_reports" in tables else "")
                exact = "AND t.request_id=?" if request is not None else ""
                rows = db.execute(f"""SELECT t.request_id,t.owner,(SELECT json_extract(g.data,'$.physical')
                        FROM active_work_grants g WHERE g.genesis=t.genesis AND g.proof=t.proof LIMIT 1),t.issued_time
                    FROM work_epoch_leases t
                    WHERE t.genesis=? AND t.submitted=0 AND t.issued_time>0 AND t.issued_time+?>? AND t.expires>?
                    {given_back} {exact} ORDER BY t.issued_time DESC,t.request_id""",
                                  (genesis, TICKET_HOUR_SECONDS, now, now,
                                   *(() if request is None else (request,)))).fetchall()
        except sqlite3.Error as error:
            raise CoreObservationError("Issued tickets are temporarily unavailable") from error
        return [row for row in rows if type(row[2]) is int and row[2] >= 0]

    @staticmethod
    def _accepted_report_roots(db, genesis, requests):
        """The report roots this issuer accepted under each of its submitted leases.

        A settled ticket loses its report metadata (retire_early_metadata), but the issuer keeps the root
        and arrival of every report it accepted (compact_gold_report_display_times). A report that arrived
        after the lease was issued, from the lease's owner, belongs to that lease: its issue time stays known.
        A report kept from an earlier lease of the same request arrived before this issue and is left out.
        """
        if not db.execute("""SELECT 1 FROM sqlite_master WHERE type='table'
                             AND name='compact_gold_report_display_times'""").fetchone():
            return {}
        placeholders = ",".join("?" for _ in requests)
        rows = db.execute(f"""SELECT t.request_id,t.owner,t.proof,d.report_root FROM work_epoch_leases t
            JOIN compact_gold_report_display_times d
            ON d.genesis=t.genesis AND d.request_id=t.request_id AND d.actor=t.owner
            WHERE t.genesis=? AND t.request_id IN ({placeholders}) AND t.submitted=1
            AND t.issued_time>0 AND d.received>=t.issued_time""", (genesis, *requests))
        accepted = {}
        for request, owner, proof, root in rows:
            accepted[request, owner, proof] = accepted.get((request, owner, proof), frozenset()) | {root}
        return accepted

    @staticmethod
    def ticket_duration(gateway, head, owner):
        address = gateway._call("decodescript", [owner]).get("address")
        _wire(isinstance(address, str) and bool(address), "assigned wallet address")
        policy = gateway._call("getpgnticketrequest", [address, address, None, head["head_hash"]])
        duration = policy.get("lease_seconds")
        _wire(type(duration) is int and duration > 0, "native ticket lease duration")
        return duration

    def stamped_work_time(self, db, chain, proof, expected_head=None):
        if self.accepted_work_time is None or proof is None:
            return None
        reference = epoch_lease_reference(proof)
        if reference is None or not db.execute(
                "SELECT 1 FROM sqlite_master WHERE type='table' AND name='active_work_grants'").fetchone():
            return None
        if db.execute("SELECT 1 FROM active_work_grants WHERE genesis=? AND epoch=? AND proof=? LIMIT 1",
                      (chain, reference[1], proof)).fetchone():
            return self.accepted_work_time(expected_head)
        return None

    def lease_time_for_quote(self, chain, proof, expected_head):
        with closing(sqlite3.connect(self.database)) as db:
            return self.stamped_work_time(db, chain, proof, expected_head)

    def assigned_owner(self, scope, *, for_attestation=False):
        with closing(sqlite3.connect(self.database)) as db:
            lease = self._read(db, scope.chain, scope.request)
            if lease is None or lease[0] != scope.owner:
                return False
            if for_attestation:
                return True
            timestamp = self.stamped_work_time(db, scope.chain, lease[1])
            if (lease[2] > (int(self.clock()) if timestamp is None else timestamp)
                    and not self.hour_closed(db, scope.chain, scope.request, lease[1], int(self.clock()))):
                return True
            return db.execute("""SELECT 1 FROM challenges c WHERE c.chain=? AND c.request=?
               AND c.owner=? AND c.report IS NOT NULL UNION ALL
               SELECT 1 FROM compact_gold_reports r WHERE r.genesis=? AND r.request_id=? AND r.actor_script=?
               LIMIT 1""", (scope.chain, scope.request, scope.owner)*2).fetchone() is not None

    def active_owner(self, genesis, anchor, owner):
        """Check a signed issuance on the live plan using the existing owner index."""
        try:
            with closing(sqlite3.connect(self.database)) as db:
                return db.execute("""SELECT 1 FROM open_gold_tickets
                    WHERE genesis=? AND anchor=? AND owner=? AND expires>?
                    UNION ALL SELECT 1 FROM work_epoch_leases
                    WHERE genesis=? AND anchor=? AND owner=? AND expires>? LIMIT 1""",
                    (genesis, anchor, owner, int(self.clock()))*2).fetchone() is not None
        except sqlite3.Error as error:
            raise CoreObservationError("Current issued ticket owners unavailable") from error

    @staticmethod
    def _read_local(db, genesis, request):
        return db.execute("""SELECT owner,proof,expires FROM open_gold_tickets
                             WHERE genesis=? AND request_id=? UNION ALL
                             SELECT owner,proof,expires FROM work_epoch_leases
                             WHERE genesis=? AND request_id=? LIMIT 1""", (genesis, request)*2).fetchone()

    @classmethod
    def _read(cls, db, genesis, request):
        return cls._read_local(db, genesis, request) or db.execute("""
                             SELECT owner,proof,expires FROM replica_gold_tickets
                             WHERE genesis=? AND request_id=?""", (genesis, request)).fetchone()

    def verify_replica(self, gateway, head, scope, ticket):
        required = {"anchor", "round", "proof"}
        reissue = {"previous_audit_lease", "audit_reissue"}
        if (type(ticket) is not dict or ticket.keys() not in (required, required | reissue)
                or not _hash(ticket["anchor"]) or not _uint(ticket["round"], 1 << 32)
                or type(ticket["proof"]) is not str or not 0 < len(ticket["proof"]) <= 16384):
            raise InvalidScope("Expected the exact issuer-signed ticket for the audit replica")
        try:
            encoded = canonical_hex(ticket["proof"])
        except ValueError as error:
            raise InvalidScope("Replica ticket assignment is malformed") from error
        if not encoded[8:].startswith(_script(scope.challenger)):
            raise InvalidScope("The challenge key differs from the ticket issuer")
        args = [ticket["anchor"], "", scope.owner, ticket["round"]] + [None]*6
        args += [head["head_hash"], None, None, ticket["proof"]]
        quote = gateway._call("pgnpreviewticketlane", args)
        if (type(quote) is not dict or quote.get("verified_head") != head["head_hash"]
                or quote.get("request_id") != scope.request
                or not self.issuer.authorize(scope, head, assigned=True)):
            raise InvalidScope("The ticket replica differs from its native assignment")
        if "audit_reissue" in ticket:
            previous = ticket["previous_audit_lease"]
            signature = ticket["audit_reissue"]
            _validate_signature(signature)
            if not _hash(previous) or not self.issuer.verify(scope.challenger, signature,
                    self._reissue_message(scope.chain, scope.request, ticket, previous)):
                raise InvalidScope("Invalid issuer authorization for an expired audit reissue")
        deadline = int.from_bytes(encoded[:8], "little")
        return deadline

    def retain_replica(self, db, scope, ticket, deadline, gateway, head):
        key = scope.chain, scope.request
        local = self._read_local(db, *key)
        if local is not None and local[:2] != (scope.owner, ticket["proof"]):
            raise InvalidScope("The ticket differs from the issuer's current assignment")
        current = db.execute("""SELECT owner,issuer,expires,proof,submitted FROM replica_gold_tickets
                               WHERE genesis=? AND request_id=?""", key).fetchone()
        replacement = scope.owner, scope.challenger, deadline, ticket["proof"]
        now = int(self.clock())
        if deadline <= now or db.execute("""SELECT 1 FROM expired_gold_reports
            WHERE genesis=? AND request_id=? AND lease_proof=?""", (*key, ticket["proof"])).fetchone():
            raise InvalidScope("Replica ticket lease already expired")
        if current is not None and current[:4] == replacement:
            return False
        requeued = False
        if current is not None:
            if current[1] != scope.challenger or deadline <= current[2]:
                raise InvalidScope("Replica ticket conflicts with an active lease")
            report = db.execute("""SELECT report,head,receipt,audit_deadline FROM challenges
                WHERE chain=? AND request=? AND owner=? AND challenger=?""",
                                (*key, current[0], current[1])).fetchone()
            identity, seed, receipt, audit_deadline = report or (None, None, None, None)
            certified = ticket.get("previous_audit_lease") == self._proof_hash(current[3])
            if identity is not None or certified:
                tip = head["head_hash"]
                if (receipt is not None or (not certified and (audit_deadline is None or now < audit_deadline))
                        or scope.request in settled_audit_requests(gateway._call, [scope.request], tip)):
                    raise InvalidScope("Replica report is still active or has been audited")
                self._archive_expired(db, *key, current[0], current[3], identity, seed, audit_deadline or now, now)
                gateway._ready_head(tip, "expired Gold audit replica")
                requeued = True
            elif current[2] > now or current[4] or db.execute("""SELECT 1 FROM compact_gold_reports
                   WHERE genesis=? AND request_id=?""", key).fetchone():
                raise InvalidScope("Replica cannot replace an active or submitted lease")
            db.execute("DELETE FROM challenges WHERE chain=? AND request=? AND owner=? AND challenger=? AND report IS NULL",
                       (*key, current[0], current[1]))
        db.execute("""INSERT INTO replica_gold_tickets (genesis,request_id,owner,issuer,expires,proof)
                   VALUES (?,?,?,?,?,?)
                   ON CONFLICT(genesis,request_id) DO UPDATE SET owner=excluded.owner,issuer=excluded.issuer,
                       expires=excluded.expires,proof=excluded.proof,submitted=0""", (*key, *replacement))
        return requeued

    def require_current(self, db, claim, *, early):
        local = self._read(db, claim.chain, claim.request)
        if local is None:
            return
        if local[:2] != (claim.owner, claim.assigned_ticket):
            raise InvalidScope("The ticket was reissued to a different lease")
        timestamp = self.stamped_work_time(db, claim.chain, local[1])
        if (local[2] <= (int(self.clock()) if timestamp is None else timestamp)
                or self.hour_closed(db, claim.chain, claim.request, local[1], int(self.clock()))):
            report = db.execute("""SELECT 1 FROM compact_gold_reports
                                 WHERE genesis=? AND request_id=? AND actor_script=?""",
                                (claim.chain, claim.request, claim.owner)).fetchone()
            acknowledged = early and db.execute("""SELECT 1 FROM challenges
                WHERE chain=? AND request=? AND owner=? AND report=?""",
                (claim.chain, claim.request, claim.owner, claim.identity[::-1].hex())).fetchone()
            if not (report or acknowledged):
                raise InvalidScope("The ticket lease expired before the report was submitted")

    def epoch_signer(self, epoch):
        if epoch is None:
            return None
        return next((key for key in (self.epoch_issuer, self.epoch_fallback_issuer)
                     if key is not None and key.chain == epoch.genesis
                     and key.script in epoch.issuers and epoch.share(key.script)), None)

    def self_signer(self, genesis):
        """On an issuer-free chain, the node's own Work identity signs for itself, and only for itself.

        No issuer list is read: every full node of such a chain is equal. On every other
        genesis this returns None and the issuer rules below apply unchanged.
        """
        if not rules_for(genesis).self_reservation:
            return None
        return next((key for key in (self.epoch_issuer, self.epoch_fallback_issuer)
                     if key is not None and key.chain == genesis), None)

    @lru_cache(maxsize=3)
    def self_store(self, genesis):
        signer = self.self_signer(genesis)
        if signer is None:
            return None
        return SelfReservations(self.database, genesis, signer.verify, clock=self.clock)

    def accept_self(self, genesis, window, request_for, now=None, *, open_ranges=None, observed_places=None,
                    before_write=None, minimum=0):
        """The node's own reservation on an issuer-free chain (same piece and hour until E)."""
        store = self.self_store(genesis)
        if store is None:
            raise CoreObservationError("This chain keeps its issuer rules or has no local Work identity")
        piece = store.reserve(self.self_signer(genesis), window, request_for, now, open_ranges=open_ranges,
                              observed_places=observed_places, before_write=before_write, minimum=minimum)
        if piece is None:
            raise CoreObservationError("issuer_work_window_unavailable")
        return piece

    @lru_cache(maxsize=3)
    def epoch_store(self, epoch):
        authority = self.epoch_signer(epoch)
        if authority is None:
            return None
        return EpochIssuance(self.database, epoch, authority.script, authority.verify,
                             branch_availability=self.branch_availability)

    @lru_cache(maxsize=3)
    def active_epoch(self, gateway, head, epoch):
        if (not self.signed_active_frontier or epoch is None or epoch.end_range_68 is None
                or epoch.width != ACTIVE_FRONTIER_WIDTH):
            return None
        if self.epoch_store(epoch) is None or not self.branch_availability:
            raise CoreObservationError("The exact signed Work frontier is unavailable")
        return NativeActiveWork(self.database, gateway._call, head, epoch, self.epoch_signer(epoch))

    def accept_epoch(self, gateway, head, epoch, owner, client_round, authorization, *, owned=False):
        store = self.epoch_store(epoch)
        if store is None:
            raise CoreObservationError("This full node has no authorized signing key for the Work epoch")
        _validate_signature(authorization)
        signer = self.epoch_signer(epoch)
        if owned:
            if owner != signer.script:
                raise InvalidScope("The ticket owner is not this Full Node's Work identity")
            challenge = early_ticket_challenge(epoch.genesis, epoch.identity, client_round,
                                               head["head_hash"], owner, signer.script)
            if not signer.verify(owner, authorization, challenge):
                raise InvalidScope("The local Work ticket requires its owner's signature")
        self.expire_audits(gateway, head, epoch.anchor)
        active = self.active_epoch(gateway, head["head_hash"], epoch)
        now = active.scope.mtp if active is not None else int(self.clock())
        deadline = now + self.ticket_duration(gateway, head, owner)
        scope = {"active": active} if active is not None else {}
        try:
            if owned:
                return store.issue_owned_native(signer, head["head_hash"], client_round, deadline, reuse_at=now, **scope)
            return store.issue_native(gateway._call, head["head_hash"], owner, client_round, authorization,
                                      deadline, signer.sign, reuse_at=now, **scope)
        except ValueError as error:
            from epoch_issuance import _NoEpochRanges
            if isinstance(error, _NoEpochRanges):
                if error.args == ("work_route_retired",):
                    outcome = CoreObservationError("work_route_retired")
                    outcome.retired_work_route = dict(head_hash=head["head_hash"], work_epoch=epoch.identity,
                                                      actor_script=owner, round=client_round, issuer=signer.script)
                    raise outcome from error
                raise CoreObservationError("issuer_work_window_unavailable") from error
            raise InvalidScope("The ticket does not belong to this issuer or Work epoch") from error
        except sqlite3.Error as error:
            raise CoreObservationError("Work epoch ticket assignments are unavailable") from error

    def _archived_round_is_audited(self, gateway, head, anchor, owner, client_round):
        database = Path(self.database).resolve().as_uri() + "?mode=ro"
        try:
            with closing(sqlite3.connect(database, uri=True)) as db:
                archived = db.execute("""SELECT t.request_id FROM open_gold_tickets t
                    WHERE t.genesis=? AND t.anchor=? AND t.issuer=? AND t.owner=? AND t.client_round=?
                      AND t.submitted=1 AND t.expires<=?
                      AND NOT EXISTS (SELECT 1 FROM challenges c WHERE c.chain=t.genesis AND c.request=t.request_id)
                      AND NOT EXISTS (SELECT 1 FROM compact_gold_reports r
                                      WHERE r.genesis=t.genesis AND r.request_id=t.request_id)""",
                                      (gateway.genesis, anchor, self.issuer.script, owner, client_round,
                                       int(self.clock()))).fetchone()
        except sqlite3.Error as error:
            raise CoreObservationError("Archived Gold ticket lookup is unavailable") from error
        if archived is None:
            return False
        rows = exact_audit_states(gateway._call, [archived[0]], head["head_hash"])
        if len(rows) != 1 or not rows[0]["audited"] or rows[0].get("certified_owner") != owner:
            return False
        if gateway._head() != head:
            raise HeadChanged("Core moved while confirming an audited round")
        return True

    @staticmethod
    def _published_on_branch(db, gateway, head, request):
        rows = db.execute("""SELECT b.height,b.block FROM compact_gold_batch_members m
            JOIN compact_gold_batches b USING(genesis,parent,winner)
            WHERE m.genesis=? AND m.request_id=? AND b.block IS NOT NULL AND b.height<=?""",
                          (gateway.genesis, request, head["head_height"])).fetchall()
        if not rows:
            return False
        published = any(gateway._call("getblockhash", [height]) == block for height, block in rows)
        if gateway._head() != head:
            raise HeadChanged("Core moved while checking whether the ticket was already published")
        return published

    def accept(self, gateway, head, anchor, owner, client_round, authorization, *, detect_audited=False):
        signer = self.issuer
        _validate_signature(authorization)
        tip = head["head_hash"]
        challenge = early_ticket_challenge(gateway.genesis, anchor, client_round, tip, owner)
        if not signer.verify(owner, authorization, challenge):
            raise InvalidScope("The wallet did not authorize a new ticket")
        plan, _ = gateway.gold_plan_at(head)
        if plan["anchor"] != anchor:
            raise InvalidScope("The requested ticket plan is no longer active")
        if detect_audited and self._archived_round_is_audited(gateway, head, anchor, owner, client_round):
            raise RoundAlreadyAudited()
        if getattr(gateway, "early_audit_challenges", None) is not None:
            self.expire_audits(gateway, head, anchor)
        duration = self.ticket_duration(gateway, head, owner)
        now = int(self.clock())
        key = gateway.genesis, anchor, owner, client_round
        issuer_scope = gateway.genesis, anchor, signer.script
        try:
            with closing(sqlite3.connect(self.database)) as db, db:
                db.execute("BEGIN IMMEDIATE")
                existing = db.execute("""SELECT issuer_round,proof,expires,request_id FROM open_gold_tickets
                    WHERE genesis=? AND anchor=? AND owner=? AND client_round=?""", key).fetchone()
                challenges = getattr(gateway, "early_audit_challenges", None)
                reported = """t.submitted=1 OR EXISTS (SELECT 1 FROM compact_gold_reports r
                    WHERE r.genesis=t.genesis AND r.request_id=t.request_id AND r.actor_script=t.owner)"""
                if challenges is not None:
                    reported += """ OR EXISTS (SELECT 1 FROM challenges c
                        WHERE c.chain=t.genesis AND c.request=t.request_id AND c.owner=t.owner AND c.report IS NOT NULL)"""
                if existing is not None:
                    if self._published_on_branch(db, gateway, head, existing[3]):
                        if detect_audited:
                            raise RoundAlreadyAudited()
                        return existing[0], existing[1]
                    started = db.execute(f"""SELECT 1 FROM open_gold_tickets t
                        WHERE t.genesis=? AND t.anchor=? AND t.owner=? AND t.client_round=? AND ({reported})""",
                                         key).fetchone()
                    if existing[2] > now or started:
                        return existing[0], existing[1]
                if existing is None:
                    available = db.execute(f"""SELECT issuer_round,request_id,owner,proof FROM open_gold_tickets t
                        WHERE t.genesis=? AND t.anchor=? AND t.issuer=? AND t.submitted=0
                        AND t.expires<=? AND NOT ({reported}) ORDER BY issuer_round""", (*issuer_scope, now))
                    expired = next((row for row in available
                                    if not self._published_on_branch(db, gateway, head, row[1])), None)
                else:
                    expired = existing[0], existing[3], owner, existing[1]
                next_unused, = db.execute("""SELECT coalesce(max(issuer_round)+1,0) FROM open_gold_tickets
                    WHERE genesis=? AND anchor=? AND issuer=?""", issuer_scope).fetchone()
                if expired:
                    round_index, previous_request, previous_owner, previous_proof = expired
                else:
                    round_index = next_unused
                round_limit = gateway.gold_ticket_round_limit_at(head)
                while round_index < round_limit:
                    args = [anchor,"",signer.script,round_index] + [None]*6 + [tip]
                    work = gateway._call("pgnpreviewticketlane", args)
                    _wire(type(work) is dict and work.get("verified_head") == tip, "exclusive native issuer ticket")
                    request_id = work["request_id"]
                    if not self._published_on_branch(db, gateway, head, request_id):
                        break
                    round_index = max(next_unused, round_index + 1)
                else:
                    raise ActorOrRoundNotAssigned("The active issuer plan has no unpublished ticket left")
                if expired:
                    if challenges is not None:
                        db.execute("""DELETE FROM challenges WHERE chain=? AND request=? AND owner=?
                                      AND challenger=? AND report IS NULL""",
                                   (gateway.genesis, previous_request, previous_owner, signer.script))
                    db.execute("DELETE FROM open_gold_tickets WHERE genesis=? AND anchor=? AND issuer=? AND issuer_round=?",
                               (*issuer_scope,expired[0]))
                generation, deadline = token_hex(16), now + duration
                message = assigned_ticket_challenge(gateway.genesis,anchor,request_id,int(work["range"]),
                                                    owner,signer.script,generation,deadline)
                signature = b64decode(signer.sign(signer.script,message),validate=True)
                wire = pack("<Q", deadline) + _script(signer.script) + bytes.fromhex(generation)
                proof = (wire + compact(len(signature)) + signature).hex()
                db.execute("""INSERT INTO open_gold_tickets (genesis,anchor,issuer,owner,client_round,issuer_round,
                           request_id,expires,proof) VALUES (?,?,?,?,?,?,?,?,?)""",
                           (gateway.genesis,anchor,signer.script,owner,client_round,round_index,request_id,deadline,proof))
                if expired and previous_request == request_id:
                    db.execute("""UPDATE expired_gold_reports SET replacement_proof=?
                        WHERE genesis=? AND request_id=? AND lease_proof=?""",
                        (proof, gateway.genesis, request_id, previous_proof))
        except sqlite3.Error as error:
            raise CoreObservationError("Ticket assignments are temporarily unavailable") from error
        return round_index, proof
