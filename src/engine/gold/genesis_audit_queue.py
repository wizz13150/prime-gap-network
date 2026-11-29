"""Queue signed off-chain audit nonces for committed Gold Testnet reports."""

from base64 import b64decode, b64encode
from contextlib import closing
from functools import lru_cache
from hashlib import sha256
import json
from secrets import token_hex
import sqlite3
import struct

from gold_audit_dialogue import ASSIGNMENT, commitment_prefix, native_event, release_identity, serialize
from horizon_gold_proof import canonical_hex, compact
from light_gateway import CoreObservationError, InvalidScope, SCRIPT, _hash, _uint, _wire
from report_commitment import canonical_bytes
from ticket_intent import (_id, _script, audit_challenge, genesis_audit_nonce_challenge, scoped_audit_challenge)


REPORT_LIMIT = 131072
PHASES = {"commit", "release", "reveal"}


def exact_audit_states(rpc, requests, head_hash):
    rows = rpc("getpgnauditstate", [0, len(requests), None, requests, head_hash])
    _wire(type(rows) is list and all(type(row) is dict and row.get("request_id") in requests
                                    and type(row.get("audited")) is bool for row in rows),
          "native Gold audit inclusion")
    return rows


def settled_audit_requests(rpc, requests, head_hash):
    return {row["request_id"] for row in exact_audit_states(rpc, requests, head_hash) if row["audited"]}


@lru_cache(maxsize=4)
def lane_actors(plan):
    raw = bytes.fromhex(plan)
    if len(raw) < 17 or raw[16] < 3 or len(raw) != 17 + raw[16] * 23:
        raise ValueError("Expected the canonical Gold Testnet audit roster")
    actors = tuple(raw[i + 1:i + 23].hex() for i in range(17, len(raw), 23))
    if list(actors) != sorted(set(actors)) or any(not actor.startswith("0014") or not SCRIPT.fullmatch(actor)
                                                for actor in actors):
        raise ValueError("Expected distinct native work scripts in the audit roster")
    if any(raw[i] != 22 for i in range(17, len(raw), 23)):
        raise ValueError("Unexpected script length in the audit roster")
    return actors


class GenesisAuditQueue:
    def __init__(self, database, genesis, plan, rpc):
        self.database = database
        self.genesis = genesis
        self.actors = lane_actors(plan)
        self.rpc = rpc
        with closing(sqlite3.connect(database)) as db, db:
            db.execute("BEGIN IMMEDIATE")
            db.execute("""CREATE TABLE IF NOT EXISTS planned_reports (
                genesis TEXT NOT NULL, request_id TEXT NOT NULL, anchor TEXT NOT NULL,
                ticket_id TEXT NOT NULL, range_hex TEXT NOT NULL, actor_script TEXT NOT NULL,
                round INTEGER NOT NULL, report_root TEXT NOT NULL, report_id TEXT NOT NULL,
                signature TEXT NOT NULL, PRIMARY KEY (genesis, request_id))""")
            db.execute("""CREATE INDEX IF NOT EXISTS planned_reports_by_lane
                          ON planned_reports(genesis, anchor, actor_script, range_hex)""")
            db.execute("""CREATE INDEX IF NOT EXISTS planned_reports_by_range
                          ON planned_reports(genesis, anchor, range_hex)""")
            db.execute("""CREATE TABLE IF NOT EXISTS genesis_audit_nonces (
                genesis TEXT NOT NULL, request_id TEXT NOT NULL, slot INTEGER NOT NULL,
                nonce TEXT NOT NULL, signature TEXT NOT NULL,
                PRIMARY KEY(genesis, request_id, slot))""")
            db.execute("""CREATE UNIQUE INDEX IF NOT EXISTS genesis_audit_distinct_nonce
                          ON genesis_audit_nonces(genesis, request_id, nonce)""")
            db.execute("""CREATE TABLE IF NOT EXISTS genesis_audit_dialogue (
                genesis TEXT NOT NULL, request_id TEXT NOT NULL, parent TEXT NOT NULL,
                phase TEXT NOT NULL, slot INTEGER NOT NULL, message BLOB NOT NULL,
                PRIMARY KEY(genesis, request_id, parent, phase, slot))""")
            db.execute("""CREATE TABLE IF NOT EXISTS genesis_audit_rechecks (
                genesis TEXT NOT NULL, request_id TEXT NOT NULL, parent TEXT NOT NULL,
                batch_anchor TEXT NOT NULL, PRIMARY KEY(genesis,request_id,parent))""")
            new_ready = db.execute("SELECT 1 FROM sqlite_master WHERE name='genesis_audit_ready'").fetchone() is None
            db.execute("""CREATE TABLE IF NOT EXISTS genesis_audit_ready (
                sequence INTEGER PRIMARY KEY, genesis TEXT NOT NULL, request_id TEXT NOT NULL, parent TEXT NOT NULL,
                UNIQUE(genesis, request_id, parent))""")
            db.execute("""CREATE INDEX IF NOT EXISTS genesis_audit_ready_by_parent
                          ON genesis_audit_ready(genesis, parent, sequence)""")
            if new_ready:
                db.execute("""INSERT OR IGNORE INTO genesis_audit_ready
                    SELECT max(a0.rowid, a1.rowid), a0.genesis, a0.request_id, a0.parent
                    FROM genesis_audit_dialogue a0 JOIN genesis_audit_dialogue a1
                        ON a0.genesis=a1.genesis AND a0.request_id=a1.request_id AND a0.parent=a1.parent
                    WHERE a0.phase='reveal' AND a0.slot=0 AND a1.phase='reveal' AND a1.slot=1""")
            db.execute("""CREATE TRIGGER IF NOT EXISTS genesis_audit_ready_after_reveal
                AFTER INSERT ON genesis_audit_dialogue WHEN NEW.phase='reveal' BEGIN
                    INSERT OR IGNORE INTO genesis_audit_ready
                    SELECT max(NEW.rowid, other.rowid), NEW.genesis, NEW.request_id, NEW.parent
                    FROM genesis_audit_dialogue other WHERE other.genesis=NEW.genesis
                        AND other.request_id=NEW.request_id AND other.parent=NEW.parent
                        AND other.phase='reveal' AND other.slot=1-NEW.slot;
                END""")
            db.execute("""CREATE TABLE IF NOT EXISTS genesis_audit_anchors (
                genesis TEXT NOT NULL, parent TEXT NOT NULL, height INTEGER NOT NULL, median_time INTEGER NOT NULL,
                PRIMARY KEY(genesis, parent))""")
            db.execute("""CREATE INDEX IF NOT EXISTS genesis_audit_anchors_by_time
                          ON genesis_audit_anchors(genesis, median_time)""")
            new_unresolved = db.execute(
                "SELECT 1 FROM sqlite_master WHERE name='genesis_audit_unresolved_anchors'").fetchone() is None
            db.execute("""CREATE TABLE IF NOT EXISTS genesis_audit_unresolved_anchors (
                genesis TEXT NOT NULL, parent TEXT NOT NULL, PRIMARY KEY(genesis, parent))""")
            if new_ready or new_unresolved:
                db.execute("""INSERT OR IGNORE INTO genesis_audit_unresolved_anchors
                    SELECT DISTINCT r.genesis,r.parent FROM genesis_audit_ready r
                    WHERE NOT EXISTS (SELECT 1 FROM genesis_audit_anchors a
                                      WHERE a.genesis=r.genesis AND a.parent=r.parent)""")
            db.execute("""CREATE TRIGGER IF NOT EXISTS genesis_audit_record_unresolved_anchor
                AFTER INSERT ON genesis_audit_ready WHEN NOT EXISTS (
                    SELECT 1 FROM genesis_audit_anchors a WHERE a.genesis=NEW.genesis AND a.parent=NEW.parent)
                BEGIN
                    INSERT OR IGNORE INTO genesis_audit_unresolved_anchors VALUES (NEW.genesis, NEW.parent);
                END""")
            db.execute("""CREATE TABLE IF NOT EXISTS genesis_audit_queue_identity (
                genesis TEXT PRIMARY KEY, identity TEXT NOT NULL)""")
            db.execute("INSERT OR IGNORE INTO genesis_audit_queue_identity VALUES (?,?)", (genesis, token_hex(32)))
            self.identity, = db.execute("SELECT identity FROM genesis_audit_queue_identity WHERE genesis=?",
                                        (genesis,)).fetchone()

    def verify_actor(self, actor, signature, challenge):
        if type(signature) is not str or not 1 <= len(signature) <= 640:
            raise InvalidScope("Expected a bounded Gold signature")
        try:
            proof = b64decode(signature, validate=True)
            if not proof or b64encode(proof).decode("ascii") != signature:
                raise ValueError
        except ValueError:
            raise InvalidScope("Expected a canonical Gold signature") from None
        destination = self.rpc("decodescript", [actor]).get("address")
        _wire(isinstance(destination, str) and bool(destination), "audit signer destination")
        if self.rpc("verifymessage", [destination, signature, challenge]) is not True:
            raise InvalidScope("Invalid audit slot signature")

    def report(self, db, request):
        row = db.execute("""SELECT actor_script, report_root, ticket_id, range_hex, round, signature FROM planned_reports
                            WHERE genesis=? AND request_id=? AND anchor=?""",
                         (self.genesis, request, self.genesis)).fetchone()
        if not row or row[0] not in self.actors:
            raise InvalidScope("Unknown committed Gold report")
        return row

    def paired_nonces(self, db, request):
        return db.execute("""SELECT slot, nonce, signature FROM genesis_audit_nonces
                             WHERE genesis=? AND request_id=? ORDER BY slot""",
                          (self.genesis, request)).fetchall()

    def auditors(self, owner):
        i = self.actors.index(owner)
        return tuple(self.actors[(i + slot + 1) % len(self.actors)] for slot in (0, 1))

    def settled_requests(self, requests, head_hash):
        return settled_audit_requests(self.rpc,requests,head_hash)

    def backlog_snapshot(self, head_hash):
        """Count every pending audit slot in the signed Gold report queue."""
        try:
            with closing(sqlite3.connect(self.database, timeout=0.1)) as db:
                requests = [request for request, in db.execute("""SELECT request_id FROM planned_reports
                                          WHERE genesis=? AND anchor=? ORDER BY range_hex DESC""",
                                       (self.genesis, self.genesis))]
        except sqlite3.Error as error:
            raise CoreObservationError("Gold audit queue storage unavailable") from error
        # The first Gold-only roster has a finite number of signed reservations.
        # Core pins every lookup to the same branch and takes 100 IDs per call.
        unsettled = len(requests) - len(self.settled_snapshot(requests, head_hash))
        return {"scope": "gateway_signed_reports", "checked": len(requests), "unsettled": unsettled,
                "complete": True, "pending_audits": 2 * unsettled}

    def settled_snapshot(self, requests, head_hash):
        settled = set()
        for offset in range(0, len(requests), 100):
            settled.update(self.settled_requests(requests[offset:offset + 100], head_hash))
        return settled

    def pending_work(self, head_hash, request_id=None):
        try:
            with closing(sqlite3.connect(self.database, timeout=0.1)) as db:
                rows = db.execute("""SELECT request_id,ticket_id,range_hex,actor_script,report_root
                        FROM planned_reports WHERE genesis=? AND anchor=?
                        AND (? IS NULL OR request_id=?) ORDER BY range_hex,request_id""",
                                  (self.genesis, self.genesis, request_id, request_id)).fetchall()
        except sqlite3.Error as error:
            raise CoreObservationError("Signed report storage unavailable") from error
        settled = self.settled_snapshot([row[0] for row in rows], head_hash)
        return [row for row in rows if row[0] not in settled]

    def work(self, actor, after, *, pending_at=None, completed_at=()):
        if actor not in self.actors or (after is not None and not _uint(after, 1 << 64)):
            raise InvalidScope("Expected an active auditor and a valid range cursor")
        lane = self.actors.index(actor)
        owners = self.actors[lane - 1], self.actors[lane - 2]
        cursor = "" if after is None else f"{after:016x}"
        completed_parents = json.dumps(list(completed_at))
        page_size = 32 if pending_at is not None else 1
        try:
            with closing(sqlite3.connect(self.database)) as db:
                while True:
                    # Filter work that needs the peer's quote or the owner's
                    # release before using a Core lookup to check settlement.
                    rows = db.execute("""WITH lane AS (
                            SELECT *, CASE WHEN actor_script=:first_owner THEN 0 ELSE 1 END AS slot
                            FROM planned_reports
                            WHERE genesis=:genesis AND anchor=:genesis
                            AND actor_script IN (:first_owner,:second_owner) AND range_hex>:cursor
                        )
                        SELECT r.request_id,r.ticket_id,r.range_hex,r.actor_script,r.round,r.report_root,r.signature
                        FROM lane r WHERE (:parent IS NULL OR (
                            NOT EXISTS(SELECT 1 FROM genesis_audit_dialogue d WHERE d.genesis=r.genesis
                                AND d.request_id=r.request_id AND d.parent=:parent AND d.phase='reveal' AND d.slot=r.slot)
                            AND (
                                NOT EXISTS(SELECT 1 FROM genesis_audit_nonces n WHERE n.genesis=r.genesis
                                    AND n.request_id=r.request_id AND n.slot=r.slot)
                                OR (
                                    EXISTS(SELECT 1 FROM genesis_audit_nonces n WHERE n.genesis=r.genesis
                                        AND n.request_id=r.request_id AND n.slot=1-r.slot)
                                    AND (
                                        NOT EXISTS(SELECT 1 FROM genesis_audit_dialogue d WHERE d.genesis=r.genesis
                                            AND d.request_id=r.request_id AND d.parent=:parent AND d.phase='commit'
                                            AND d.slot=r.slot)
                                        OR EXISTS(SELECT 1 FROM genesis_audit_dialogue d WHERE d.genesis=r.genesis
                                            AND d.request_id=r.request_id AND d.parent=:parent AND d.phase='release'
                                            AND d.slot=0)
                                    )
                                )
                            )
                        ))
                        AND NOT EXISTS(SELECT 1 FROM genesis_audit_ready ready WHERE ready.genesis=r.genesis
                            AND ready.request_id=r.request_id AND ready.parent IN (SELECT value FROM json_each(:completed)))
                        AND NOT EXISTS(SELECT 1 FROM genesis_audit_rechecks s WHERE s.genesis=r.genesis
                            AND s.request_id=r.request_id AND s.parent=:parent)
                        ORDER BY r.range_hex LIMIT :page_size""",
                                      dict(genesis=self.genesis, first_owner=owners[0], second_owner=owners[1],
                                           cursor=cursor, parent=pending_at, completed=completed_parents,
                                           page_size=page_size)).fetchall()
                    if not rows:
                        return None
                    already_settled = self.settled_requests([row[0] for row in rows], pending_at) if pending_at is not None else ()
                    row = next((row for row in rows if row[0] not in already_settled), None)
                    if row is not None:
                        break
                    if len(rows) < page_size:
                        return None
                    cursor = rows[-1][2]
                request, ticket, range_hex, owner, round_index, root, signature = row
                slots = self.paired_nonces(db, request)
        except sqlite3.Error as error:
            raise CoreObservationError("Gold audit queue storage unavailable") from error
        slot = owners.index(owner)
        nonce = next((value for index, value, _ in slots if index == slot), None)
        quotes = None
        if [entry[0] for entry in slots] == [0, 1]:
            wire = bytearray()
            for _, value, proof in slots:
                raw = b64decode(proof, validate=True)
                wire.extend(_id(value) + compact(len(raw)) + raw)
            quotes = wire.hex()
        return dict(request_id=request, ticket_id=ticket, range=str(int(range_hex, 16)),
                    owner=owner, round=round_index, report_root=root, report_signature=signature,
                    slot=slot, nonce=nonce, quotes=quotes)

    def owner_opening(self, owner, parent):
        if owner not in self.actors:
            raise InvalidScope("Expected a Gold report owner")
        try:
            with closing(sqlite3.connect(self.database)) as db:
                row = db.execute("""SELECT r.request_id,r.ticket_id,r.report_root,r.round,scope.batch_anchor
                     FROM planned_reports r
                     JOIN genesis_audit_dialogue a0 ON a0.genesis=r.genesis AND a0.request_id=r.request_id
                          AND a0.parent=? AND a0.phase='commit' AND a0.slot=0
                     JOIN genesis_audit_dialogue a1 ON a1.genesis=r.genesis AND a1.request_id=r.request_id
                          AND a1.parent=? AND a1.phase='commit' AND a1.slot=1
                     LEFT JOIN genesis_audit_dialogue opening ON opening.genesis=r.genesis AND opening.request_id=r.request_id
                          AND opening.parent=? AND opening.phase='release' AND opening.slot=0
                     LEFT JOIN genesis_audit_rechecks scope ON scope.genesis=r.genesis AND scope.request_id=r.request_id
                          AND scope.parent=a0.parent
                     WHERE r.genesis=? AND r.anchor=? AND r.actor_script=? AND opening.slot IS NULL
                     ORDER BY r.range_hex LIMIT 1""", (parent, parent, parent, self.genesis, self.genesis, owner)).fetchone()
        except sqlite3.Error as error:
            raise CoreObservationError("Gold audit queue storage unavailable") from error
        if row:
            request, ticket, root, round_index, batch = row
            work = {"request_id": request, "ticket": _id(ticket).hex(), "report_root": root}
            if batch is not None:
                work["round"] = round_index
            return work
        return None

    def remember_anchor(self, parent):
        try:
            with closing(sqlite3.connect(self.database)) as db:
                existing = db.execute("""SELECT height,median_time FROM genesis_audit_anchors
                                         WHERE genesis=? AND parent=?""", (self.genesis, parent)).fetchone()
            if existing:
                return existing
            header = self.rpc("getblockheader", [parent])
            _wire(type(header) is dict and header.get("hash") == parent and _uint(header.get("height"), 1 << 31)
                  and _uint(header.get("mediantime"), 1 << 63), "Gold audit anchor header")
            anchor = header["height"], header["mediantime"]
            with closing(sqlite3.connect(self.database)) as db, db:
                db.execute("INSERT OR IGNORE INTO genesis_audit_anchors VALUES (?,?,?,?)", (self.genesis, parent, *anchor))
                db.execute("DELETE FROM genesis_audit_unresolved_anchors WHERE genesis=? AND parent=?",
                           (self.genesis, parent))
            return anchor
        except sqlite3.Error as error:
            raise CoreObservationError("Gold audit queue storage unavailable") from error

    def signing_anchors(self, head):
        tip = head["head_hash"]
        height, median_time = self.remember_anchor(tip)
        _wire(height == head["head_height"], "Gold settlement height")
        expires_before = median_time - 86400
        try:
            with closing(sqlite3.connect(self.database)) as db:
                rows = db.execute("""SELECT a.parent,a.height,a.median_time FROM genesis_audit_anchors a
                        WHERE a.genesis=? AND a.median_time>? AND EXISTS (
                            SELECT 1 FROM genesis_audit_ready r WHERE r.genesis=a.genesis AND r.parent=a.parent)
                        UNION ALL
                        SELECT parent,NULL,NULL FROM genesis_audit_unresolved_anchors WHERE genesis=?""",
                                  (self.genesis, expires_before, self.genesis)).fetchall()
        except sqlite3.Error as error:
            raise CoreObservationError("Gold audit queue storage unavailable") from error
        allowed = {tip: height}
        candidates = {}
        for anchor, signed_height, signed_time in rows:
            if anchor == tip:
                continue
            if signed_height is None:
                # Databases from before the anchor index may contain an old
                # branch that the paired Core never saw. Hold it until known.
                try:
                    signed_height, signed_time = self.remember_anchor(anchor)
                except CoreObservationError:
                    continue
            if expires_before < signed_time and signed_height < height:
                candidates[anchor] = signed_height
        # Walk hash-linked predecessors from the quoted tip. A height lookup
        # could instead observe an intervening branch during a reorganization.
        parent = tip
        floor = min(candidates.values(), default=height)
        for signed_height in range(height - 1, floor - 1, -1):
            parent = self.predecessor(parent, signed_height + 1)
            if candidates.get(parent) == signed_height:
                allowed[parent] = signed_height
        return allowed

    @lru_cache(maxsize=1024)
    def predecessor(self, block, height):
        header = self.rpc("getblockheader", [block])
        _wire(type(header) is dict and header.get("hash") == block and header.get("height") == height
              and _hash(header.get("previousblockhash")), "Gold audit ancestor")
        return header["previousblockhash"]

    def ready_rows(self, anchors, head_hash, *, winner=None, owner=None, after=0, legacy_only=False):
        """Yield outstanding receipts in completion order, once per request."""
        # json_each keeps the active-ancestor set a single bounded SQL value.
        # The native Core remains the authority on already-settled reports.
        scope = json.dumps(list(anchors))
        seen = set()
        try:
            with closing(sqlite3.connect(self.database)) as db:
                while True:
                    rows = db.execute("""SELECT r.request_id,r.ticket_id,r.report_root,d.parent,d.sequence
                         FROM genesis_audit_ready d JOIN planned_reports r
                         ON r.genesis=d.genesis AND r.request_id=d.request_id
                         WHERE d.genesis=? AND r.anchor=? AND d.sequence>?
                           AND d.parent IN (SELECT value FROM json_each(?))
                           AND (? IS NULL OR r.request_id=?) AND (? IS NULL OR r.actor_script=?)
                           AND (NOT ? OR NOT EXISTS (SELECT 1 FROM genesis_audit_rechecks s
                              WHERE s.genesis=d.genesis AND s.request_id=d.request_id AND s.parent=d.parent))
                         ORDER BY d.sequence LIMIT 64""",
                                      (self.genesis, self.genesis, after, scope, winner, winner, owner, owner,
                                       legacy_only)).fetchall()
                    if not rows:
                        return
                    after = rows[-1][4]
                    candidates = []
                    for row in rows:
                        if row[0] not in seen:
                            seen.add(row[0])
                            candidates.append(row)
                    if candidates:
                        known = self.settled_requests([row[0] for row in candidates], head_hash)
                        yield from (row for row in candidates if row[0] not in known)
                    if len(rows) < 64:
                        return
        except sqlite3.Error as error:
            raise CoreObservationError("Gold audit queue storage unavailable") from error

    def ready_batch(self, winner, head):
        anchors = self.signing_anchors(head)
        with closing(self.ready_rows(anchors, head["head_hash"], winner=winner)) as matches:
            selected = next(matches, None)
        if selected is None:
            raise InvalidScope("The winning report has no outstanding audit on the active branch")
        batch = {winner: (selected[3], anchors[selected[3]])}
        try:
            with closing(sqlite3.connect(self.database)) as db:
                anchored = self.recheck_scope(db,winner,selected[3])
        except sqlite3.Error as error:
            raise CoreObservationError("Gold audit queue storage unavailable") from error
        if anchored is not None:
            return batch
        with closing(self.ready_rows(anchors, head["head_hash"],legacy_only=True)) as matches:
            for request, _, _, anchor, _ in matches:
                batch.setdefault(request, (anchor, anchors[anchor]))
                if len(batch) == 32:
                    break
        return batch

    def owner_gold(self, owner, head, after, queue):
        if owner not in self.actors or not _uint(after, 1 << 63) or (queue is not None and not _hash(queue)):
            raise InvalidScope("Expected a Gold report owner and valid publication cursor")
        cursor = after if queue == self.identity else 0
        with closing(self.ready_rows(self.signing_anchors(head), head["head_hash"], owner=owner, after=cursor)) as matches:
            row = next(matches, None)
        if not row:
            return None
        request, ticket, root, _, cursor = row
        return {"request_id": request, "ticket": _id(ticket).hex(), "report_root": root,
                "cursor": cursor}

    def retain(self, request, slot, nonce, signature, *, parent=None):
        if (not _hash(request) or not _uint(slot, 2) or not _hash(nonce) or nonce == "0" * 64
                or type(signature) is not str):
            raise InvalidScope("Expected a bounded signed audit nonce")
        try:
            with closing(sqlite3.connect(self.database)) as db:
                owner, root, *_ = self.report(db, request)
                previous = db.execute("""SELECT nonce FROM genesis_audit_nonces
                    WHERE genesis=? AND request_id=? AND slot=?""", (self.genesis, request, slot)).fetchone()
                if previous and previous[0] != nonce:
                    raise InvalidScope("Audit slot already owns a different nonce")
            auditor = self.auditors(owner)[slot]
            challenge = genesis_audit_nonce_challenge(self.genesis, request, root, slot, nonce, auditor)
            self.verify_actor(auditor, signature, challenge)
            with closing(sqlite3.connect(self.database)) as db, db:
                db.execute("BEGIN IMMEDIATE")
                if parent is not None and self.recheck_scope(db,request,parent) is not None:
                    raise InvalidScope("This Gold audit already uses its committed batch")
                db.execute("""INSERT INTO genesis_audit_nonces VALUES (?, ?, ?, ?, ?)
                              ON CONFLICT(genesis,request_id,slot) DO NOTHING""",
                           (self.genesis, request, slot, nonce, signature))
                stored, = db.execute("""SELECT nonce FROM genesis_audit_nonces
                    WHERE genesis=? AND request_id=? AND slot=?""", (self.genesis, request, slot)).fetchone()
                if stored != nonce:
                    raise InvalidScope("Audit slot already owns a different nonce")
        except sqlite3.IntegrityError:
            raise InvalidScope("Auditors for the same report need distinct nonces") from None
        except sqlite3.Error as error:
            raise CoreObservationError("Gold audit queue storage unavailable") from error

    def messages(self, db, request, parent):
        return {(phase, slot): json.loads(raw) for phase, slot, raw in db.execute(
            """SELECT phase, slot, message FROM genesis_audit_dialogue
               WHERE genesis=? AND request_id=? AND parent=?""", (self.genesis, request, parent))}

    def recheck_scope(self, db, request, parent):
        row = db.execute("""SELECT batch_anchor FROM genesis_audit_rechecks
              WHERE genesis=? AND request_id=? AND parent=?""",(self.genesis,request,parent)).fetchone()
        return row[0] if row else None

    def prefix(self, request, parent, auditors, messages):
        return commitment_prefix(request, parent, auditors,
                                 [messages["commit", slot] for slot in (0, 1)])

    def state(self, request, parent):
        if not _hash(request):
            raise InvalidScope("Expected a committed Gold report request")
        try:
            with closing(sqlite3.connect(self.database)) as db:
                owner, root, *_ = self.report(db, request)
                batch_anchor=self.recheck_scope(db,request,parent)
                rows = db.execute("""SELECT phase, slot, CASE WHEN phase='commit' THEN message END
                    FROM genesis_audit_dialogue WHERE genesis=? AND request_id=? AND parent=?""",
                                  (self.genesis, request, parent))
                messages = {(phase, slot): json.loads(raw) if raw is not None else None
                            for phase, slot, raw in rows}
        except sqlite3.Error as error:
            raise CoreObservationError("Gold audit queue storage unavailable") from error
        commits = [slot for slot in (0, 1) if ("commit", slot) in messages]
        ready = len(commits) == 2
        auditors = (owner,owner) if batch_anchor else self.auditors(owner)
        release_id = (release_identity(self.genesis, parent, root, self.prefix(request, parent, auditors, messages))
                      if ready else None)
        commitments = ([dict(messages["commit", slot], actor=actor)
                        for slot, actor in enumerate(auditors)] if ready else [])
        state={"committed": commits, "release_id": release_id, "released": ("release", 0) in messages,
               "revealed": [slot for slot in (0, 1) if ("reveal", slot) in messages], "commitments": commitments}
        if batch_anchor is not None:
            state["batch_anchor"]=batch_anchor
        return state

    def retain_message(self, request, parent, phase, slot, message, *, batch_anchor=None):
        if (not _hash(request) or type(phase) is not str or phase not in PHASES or not _uint(slot, 2)
                or (batch_anchor is not None and not _hash(batch_anchor))):
            raise InvalidScope("Invalid Gold audit dialogue identity")
        extra = {"commit": "assign_signature", "release": "release_signature", "reveal": None}[phase]
        fields = {"body", "signature"} | ({extra} if extra else set())
        if type(message) is not dict or message.keys() != fields or type(message["body"]) is not str:
            raise InvalidScope("Expected a canonical signed Gold audit message")
        size = len(message["body"])
        if (phase == "commit" and size != 64 or phase == "release" and not 0 < size <= REPORT_LIMIT
                or phase == "reveal" and not 0 < size <= 16384):
            raise InvalidScope("Gold audit body exceeds its phase bounds")
        try:
            body = canonical_hex(message["body"])
        except ValueError:
            raise InvalidScope("Invalid audit body encoding") from None
        dbkey = self.genesis, request, parent, phase, slot
        raw = canonical_bytes(message)

        def verify_scope(db, messages):
            accepted = self.recheck_scope(db,request,parent)
            if accepted != batch_anchor and (
                    accepted is not None or batch_anchor is None or messages or phase != "commit" or slot != 0):
                raise InvalidScope("Gold audit cannot switch its signed batch")
            if batch_anchor is None:
                if len(self.paired_nonces(db,request)) != 2:
                    raise InvalidScope("Both Gold audit quotes are required")
            elif accepted is None and self.paired_nonces(db,request):
                raise InvalidScope("The signed report already uses independent audit quotes")

        try:
            with closing(sqlite3.connect(self.database)) as db:
                owner, root, *_ = self.report(db, request)
                messages = self.messages(db, request, parent)
                verify_scope(db,messages)
                if phase == "release" and (slot != 0 or any(("commit", i) not in messages for i in (0, 1))):
                    raise InvalidScope("Both signed audit commitments must precede report disclosure")
                if phase == "reveal" and ("release", 0) not in messages:
                    raise InvalidScope("The signed report release has not arrived")
                if (phase, slot) in messages:
                    if messages[phase, slot] != message:
                        raise InvalidScope("An accepted audit phase cannot change")
                    return
            auditors = (owner,owner) if batch_anchor else self.auditors(owner)
            actor = owner if phase == "release" else auditors[slot]
            scope = dict(genesis=self.genesis, parent=parent, request_id=request, report_root=root,
                         actor_script=actor, slot=slot, attempt=0)
            if phase == "commit":
                self.verify_actor(actor, message["assign_signature"],
                                  audit_challenge(**scope, action="assign", body_hex=ASSIGNMENT))
            elif phase == "release":
                if sha256(body).hexdigest() != root:
                    raise InvalidScope("The disclosed report differs from its commitment")
                identity = release_identity(self.genesis, parent, root, self.prefix(request,parent,auditors,messages))
                self.verify_actor(actor, message["release_signature"],
                                  scoped_audit_challenge(self.genesis, identity, parent, actor))
            elif sha256(body).hexdigest() != messages["commit", slot]["body"]:
                raise InvalidScope("The disclosed answer differs from its audit commitment")
            action = "reveal_report" if phase == "release" else phase
            self.verify_actor(actor, message["signature"], audit_challenge(**scope, action=action, body_hex=body.hex()))
            with closing(sqlite3.connect(self.database)) as db, db:
                db.execute("BEGIN IMMEDIATE")
                verify_scope(db,self.messages(db,request,parent))
                if batch_anchor is not None:
                    db.execute("INSERT OR IGNORE INTO genesis_audit_rechecks VALUES (?,?,?,?)",
                               (self.genesis,request,parent,batch_anchor))
                db.execute("INSERT OR IGNORE INTO genesis_audit_dialogue VALUES (?, ?, ?, ?, ?, ?)", (*dbkey, raw))
                accepted, = db.execute("""SELECT message FROM genesis_audit_dialogue
                    WHERE genesis=? AND request_id=? AND parent=? AND phase=? AND slot=?""", dbkey).fetchone()
                if accepted != raw:
                    raise InvalidScope("An accepted audit phase cannot change")
        except sqlite3.Error as error:
            raise CoreObservationError("Gold audit queue storage unavailable") from error

    def receipt(self, request, parent, height, owner, auditors, messages):
        release = messages["release",0]
        transcript = self.prefix(request,parent,auditors,messages)
        transcript += native_event(request,parent,owner,"release",0,release["body"],release["signature"])
        for slot,actor in enumerate(auditors):
            answer = messages["reveal",slot]
            transcript += native_event(request,parent,actor,"reveal",slot,answer["body"],answer["signature"])
        return struct.pack("<i",height) + transcript + serialize(b64decode(release["release_signature"],validate=True))

    def witness(self, requests, parent, height, plan, *, signed_at=None, signing_by_request=None):
        if not 1 <= len(requests) <= 32 or len(set(requests)) != len(requests):
            raise InvalidScope("Expected a distinct bounded Gold settlement batch")
        records = []
        if not _hash(parent) or not _uint(height, 1 << 31):
            raise InvalidScope("Expected the original signing anchor and the current Gold parent")
        try:
            with closing(sqlite3.connect(self.database)) as db:
                for request in requests:
                    signing_parent, signing_height = (signing_by_request[request] if signing_by_request is not None
                                                      else signed_at or (parent, height))
                    if not _hash(signing_parent) or not _uint(signing_height, height + 1):
                        raise InvalidScope("Expected an authenticated Gold signing predecessor")
                    owner, root, _, range_hex, round_index, proof = self.report(db, request)
                    messages = self.messages(db, request, signing_parent)
                    batch_anchor = self.recheck_scope(db,request,signing_parent)
                    nonces = self.paired_nonces(db, request)
                    if len(messages) != 5 or (batch_anchor is None and len(nonces) != 2):
                        raise InvalidScope("The Gold audit dialogue is incomplete")
                    if batch_anchor is not None:
                        if len(requests) != 1:
                            raise InvalidScope("A Gold recheck needs its own retained batch")
                        row = db.execute("""SELECT b.height,p.report_batch FROM genesis_gold_batch_reports b
                            JOIN genesis_gold_publications p ON p.genesis=b.genesis AND p.candidate_hash=b.block_hash
                            WHERE b.genesis=? AND b.request_id=? AND b.block_hash=? AND p.report_batch IS NOT NULL
                            LIMIT 1""",(self.genesis,request,batch_anchor)).fetchone()
                        if row is None or not 0 < row[0] < signing_height:
                            raise InvalidScope("The original Gold report batch is unavailable")
                        reports = canonical_hex(json.loads(row[1])["witness"])
                        receipt = self.receipt(request,signing_parent,signing_height,owner,(owner,owner),messages)
                        return (b"\x00" + struct.pack("<ii",0,row[0]) + _id(batch_anchor)
                                + serialize(bytes.fromhex(plan)) + serialize(reports) + serialize(b"\x01" + receipt))
                    number = int(range_hex, 16)
                    report = (struct.pack("<QI", number, round_index) + _script(owner) + _id(root)
                              + serialize(b64decode(proof, validate=True)))
                    report += b"".join(_id(value) + serialize(b64decode(signature, validate=True))
                                       for _, value, signature in nonces)
                    receipt=self.receipt(request,signing_parent,signing_height,owner,self.auditors(owner),messages)
                    records.append((number, report, receipt))
        except sqlite3.Error as error:
            raise CoreObservationError("Gold audit queue storage unavailable") from error
        records.sort()
        count = compact(len(records))
        signed = b"".join(record[1] for record in records)
        opens = count + b"".join(record[2] for record in records)
        version = -2 if len(records) > 1 else (0 if height == 0 else -1)
        return (b"\x00" + struct.pack("<ii", 0, version) + _id(parent) + serialize(bytes.fromhex(plan))
                + serialize((count if len(records) > 1 else b"") + signed) + serialize(opens))
