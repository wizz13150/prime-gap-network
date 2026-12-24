"""Keep searchable report proofs only while Gold coordination is active."""

from contextlib import closing
from functools import lru_cache
from itertools import islice
import json
import sqlite3
from threading import Lock
from time import monotonic, time

from genesis_audit_queue import exact_audit_states, settled_audit_requests
from gold_audit_proof import GoldReport, MAX_GOLD_CLAIM_HEX, MAX_REPORT_BATCH, ReportBatch
from gold_chain_rules import reserved_seconds, rules_for
from horizon_gold_proof import canonical_hex
from light_gateway import CoreObservationError, InvalidScope, _hash, _uint, _wire


MAX_CACHED_SETTLED = 65_536


def audited_reports(gateway):
    """The requests whose two audits are done on this node: AutonomousRounds.audited_reports."""
    rounds = getattr(getattr(gateway, "open_audits", None), "autonomous", None)
    return frozenset() if rounds is None else rounds.audited_reports()


class _TicketWithoutBatch(CoreObservationError):
    """Core has an ordinary ticket. An unbound lookup cannot confirm its owner."""

    def __init__(self, audit):
        super().__init__("Ordinary ticket without a local owner binding")
        self.hint = dict(owner=audit["certified_owner"], report_root=audit["certified_report"],
                         details_root=audit["details_root"])


def _ordinary_ticket(view, genesis, request, audit, report):
    from ticket_intent import _id, _script, _tagged_hash
    owner = audit.get("certified_owner")
    try:
        subject = _tagged_hash("PGN/GOLD/TICKET-AUDIT/1", _id(request) + _script(owner))
        key = _tagged_hash("PGN/GOLD/CERTIFIED-BATCH-REPORT/1", _id(genesis) + _id(subject))
    except ValueError:
        return False
    return (view.get("request_id") == request and audit.get("audited") is True
            and audit.get("ticket_request") == report.get("ticket_request") == request
            and audit.get("request_id") == report.get("request_id") == key != request
            and report.get("gold") is False and report.get("miner_script") == owner
            and _hash(audit.get("details_root")) and _hash(audit.get("certified_report"))
            and audit["certified_report"] == report.get("report_root")
            and _hash(audit.get("settlement_block")) and audit["settlement_block"] == report.get("block")
            and _hash(audit.get("challenge_anchor")) and audit["challenge_anchor"] == report.get("challenge_anchor")
            and report.get("commitment_block") == report["block"]
            and _uint(report.get("height"), 1 << 31) and report["height"] > 0
            and type(report.get("commitment_height")) is int and report["commitment_height"] == report["height"])



def _early_pledges(gateway):
    """Reports with an early audit pledge from their ticket; never on an issuer-free chain (plan 81)."""
    return getattr(gateway, "early_pledges", getattr(gateway, "early_audit_challenges", None) is not None)

class CompactGoldBatches:
    REPORT_FIELDS = "request_id,range_hex,round,actor_script,count_root,scientific_root,signature"

    def __init__(self, gateway, database):
        self.gateway, self.database = gateway, database
        self._pending_lock = Lock()
        self._cover_lock = Lock()
        self._cover_ready = False
        self._pending_projection = None
        self._early_projection = None
        with closing(sqlite3.connect(database)) as db, db:
            db.execute("BEGIN IMMEDIATE")
            db.execute("""CREATE TABLE IF NOT EXISTS compact_gold_batches (
                genesis TEXT NOT NULL, parent TEXT NOT NULL, winner TEXT NOT NULL, root TEXT NOT NULL,
                block TEXT, height INTEGER, PRIMARY KEY(genesis,parent,winner))""")
            db.execute("""CREATE TABLE IF NOT EXISTS compact_gold_batch_members (
                genesis TEXT NOT NULL, parent TEXT NOT NULL, winner TEXT NOT NULL, request_id TEXT NOT NULL,
                position INTEGER NOT NULL, path TEXT NOT NULL, signature TEXT NOT NULL,
                PRIMARY KEY(genesis,parent,winner,request_id))""")
            db.execute("""CREATE INDEX IF NOT EXISTS compact_gold_report_inclusion
                ON compact_gold_batch_members(genesis,request_id)""")
            db.execute("""CREATE INDEX IF NOT EXISTS compact_gold_batch_position
                ON compact_gold_batch_members(genesis,parent,winner,position)""")
            db.execute("""CREATE INDEX IF NOT EXISTS compact_gold_batch_height
                ON compact_gold_batches(genesis,height) WHERE height IS NOT NULL""")
            db.execute("""CREATE INDEX IF NOT EXISTS compact_gold_ready_reports
                ON compact_gold_reports(genesis,parent,range_hex)""")
            # A placed report may compete for its own first Gold only. Keep the
            # marker until retirement or reorg, including after its signed hour:
            # a new node may only know a signature on the current parent.
            db.execute("""CREATE TABLE IF NOT EXISTS compact_gold_member_retries (
                genesis TEXT NOT NULL, request_id TEXT NOT NULL, proof TEXT NOT NULL,
                parent TEXT NOT NULL, signature TEXT NOT NULL, deadline INTEGER NOT NULL,
                PRIMARY KEY(genesis,request_id)) WITHOUT ROWID""")
            db.execute("""CREATE INDEX IF NOT EXISTS compact_gold_retry_hour
                ON compact_gold_member_retries(genesis,deadline)""")
            db.execute("""CREATE TRIGGER IF NOT EXISTS compact_gold_retry_retired
                AFTER DELETE ON compact_gold_assignments BEGIN
                    DELETE FROM compact_gold_member_retries WHERE genesis=OLD.genesis AND request_id=OLD.request_id;
                END""")
            # A quoted winner remains bound to its exact signed claim even
            # when expiry removes a *different* report from the active pool.
            # No entry here can put a report back into the draw or a new lot.
            db.execute("""CREATE TABLE IF NOT EXISTS compact_gold_quotes (
                genesis TEXT NOT NULL, parent TEXT NOT NULL, request_id TEXT NOT NULL, root TEXT NOT NULL,
                claim TEXT NOT NULL, proof TEXT NOT NULL, position INTEGER, path TEXT, signature TEXT,
                block TEXT, height INTEGER, PRIMARY KEY(genesis,parent,request_id,root)) WITHOUT ROWID""")
            db.execute("""CREATE INDEX IF NOT EXISTS compact_gold_quote_request
                ON compact_gold_quotes(genesis,request_id)""")
            db.execute("""CREATE TRIGGER IF NOT EXISTS compact_gold_quote_expired
                AFTER DELETE ON compact_gold_assignments BEGIN
                    DELETE FROM compact_gold_quotes WHERE genesis=OLD.genesis AND request_id=OLD.request_id
                        AND proof=OLD.proof AND block IS NULL;
                END""")
            # Keep the canonical deposit independent of the renewable parent signature.
            db.execute("""CREATE TABLE IF NOT EXISTS compact_gold_deposits (
                genesis TEXT NOT NULL, request_id TEXT NOT NULL, report_id TEXT NOT NULL,
                proof TEXT NOT NULL, deadline INTEGER NOT NULL, script BLOB NOT NULL,
                PRIMARY KEY(genesis,request_id,report_id)) WITHOUT ROWID""")
            # The live ones are read at every audit turn (autonomous_rounds._staged): without it, every script the
            # chain ever had was read each time (ALEX, 20 Dec 2026: 12 MB per call for 27 live rows of 1381).
            db.execute("""CREATE INDEX IF NOT EXISTS compact_gold_deposit_deadline
                ON compact_gold_deposits(genesis,deadline)""")
            db.execute("""CREATE TRIGGER IF NOT EXISTS compact_gold_deposit_retired
                AFTER DELETE ON compact_gold_reports BEGIN
                    DELETE FROM compact_gold_deposits WHERE genesis=OLD.genesis AND request_id=OLD.request_id;
                END""")
            # Batches other nodes prepared, received through the neighbour relay: kept apart, only to
            # judge a Gold claim whose commitment is one of these roots (require(..., relayed=True)).
            # They never become this node's own batch, and they expire with their parent.
            db.execute("""CREATE TABLE IF NOT EXISTS compact_gold_relayed_batches (
                genesis TEXT NOT NULL, parent TEXT NOT NULL, root TEXT NOT NULL, winner TEXT NOT NULL,
                members TEXT NOT NULL, PRIMARY KEY(genesis,parent,root)) WITHOUT ROWID""")
            # Chains that audit every report (gold_chain_rules.reports_audited): the place of each report in
            # every batch this node built or kept, so its miner can open its audit once a block carries that
            # batch. Kept after the relayed batch itself expires with its parent; the oldest rows are dropped.
            db.execute("""CREATE TABLE IF NOT EXISTS compact_gold_report_places (
                genesis TEXT NOT NULL, parent TEXT NOT NULL, root TEXT NOT NULL, request_id TEXT NOT NULL,
                owner TEXT NOT NULL, position INTEGER NOT NULL, path TEXT NOT NULL,
                PRIMARY KEY(genesis,parent,root,request_id))""")
            db.execute("""CREATE INDEX IF NOT EXISTS compact_gold_report_place_request
                ON compact_gold_report_places(genesis,request_id)""")
            db.execute("""CREATE INDEX IF NOT EXISTS compact_gold_place_age
                ON compact_gold_report_places(genesis)""")
            # The batches of accepted blocks other nodes built, received through the neighbour relay
            # (relay_gold.PlacedBatchKind): their report places are kept above, and the pieces themselves
            # are announced again for some blocks so the neighbours' neighbours learn them too.
            db.execute("""CREATE TABLE IF NOT EXISTS compact_gold_placed_batches (
                genesis TEXT NOT NULL, block TEXT NOT NULL, height INTEGER NOT NULL, piece BLOB NOT NULL,
                PRIMARY KEY(genesis,block))""")
            # The recent ones are listed every 2 s (placement_page): without it every piece ever kept was walked.
            db.execute("""CREATE INDEX IF NOT EXISTS compact_gold_placed_height
                ON compact_gold_placed_batches(genesis,height)""")
            # The same for a batch too large for one piece, received as slices (relay_gold.PlacedChunkKind),
            # one row per slice: first is the position of its first report in the batch.
            db.execute("""CREATE TABLE IF NOT EXISTS compact_gold_placed_chunks (
                genesis TEXT NOT NULL, block TEXT NOT NULL, first INTEGER NOT NULL, height INTEGER NOT NULL,
                piece BLOB NOT NULL, PRIMARY KEY(genesis,block,first))""")
            db.execute("""CREATE INDEX IF NOT EXISTS compact_gold_chunk_height
                ON compact_gold_placed_chunks(genesis,height DESC,block,first)""")
            # Inverted index of retained relay pieces, not a second archive of paths.
            # No candidate batch enters here. The detail index keeps its original bound.
            db.execute("""CREATE TABLE IF NOT EXISTS compact_gold_cover (
                id INTEGER PRIMARY KEY, genesis TEXT NOT NULL, block TEXT NOT NULL, first INTEGER NOT NULL,
                UNIQUE(genesis,block,first))""")
            db.execute("""CREATE TABLE IF NOT EXISTS compact_gold_cover_members (
                cover INTEGER NOT NULL, request_id TEXT NOT NULL, PRIMARY KEY(cover,request_id)) WITHOUT ROWID""")
            db.execute("""CREATE INDEX IF NOT EXISTS compact_gold_cover_request
                ON compact_gold_cover_members(request_id)""")
            for table, first in (("batches", "-1"), ("chunks", "OLD.first")):
                db.execute(f"""CREATE TRIGGER IF NOT EXISTS compact_gold_cover_drop_{table}
                    AFTER DELETE ON compact_gold_placed_{table} BEGIN
                    DELETE FROM compact_gold_cover_members WHERE cover=(SELECT id FROM compact_gold_cover
                        WHERE genesis=OLD.genesis AND block=OLD.block AND first={first});
                    DELETE FROM compact_gold_cover WHERE genesis=OLD.genesis AND block=OLD.block AND first={first};
                    END""")
            db.execute("""CREATE TABLE IF NOT EXISTS compact_gold_batch_revision (
                genesis TEXT PRIMARY KEY, revision INTEGER NOT NULL)""")
            db.execute("""CREATE TABLE IF NOT EXISTS compact_gold_batch_changes (
                genesis TEXT PRIMARY KEY, revision INTEGER NOT NULL, changed_height INTEGER)""")
            # A second gateway can index an accepted batch after Core reaches
            # the tip. Invalidate both readers, including during rolling upgrades.
            db.execute("""CREATE TRIGGER IF NOT EXISTS compact_gold_batch_index_changed
                AFTER UPDATE OF block,height ON compact_gold_batches
                WHEN OLD.block IS NOT NEW.block OR OLD.height IS NOT NEW.height
                BEGIN
                    INSERT INTO compact_gold_batch_revision VALUES (NEW.genesis,1)
                    ON CONFLICT(genesis) DO UPDATE SET revision=revision+1;
                END""")
            db.execute("""CREATE TRIGGER IF NOT EXISTS compact_gold_batch_change_height
                AFTER UPDATE OF block,height ON compact_gold_batches
                WHEN OLD.block IS NOT NEW.block OR OLD.height IS NOT NEW.height
                BEGIN
                    INSERT INTO compact_gold_batch_changes VALUES (NEW.genesis,1,
                        min(COALESCE(OLD.height,NEW.height),COALESCE(NEW.height,OLD.height)))
                    ON CONFLICT(genesis) DO UPDATE SET revision=revision+1,changed_height=excluded.changed_height;
                END""")

    @staticmethod
    def _member_retry(db, genesis, winner):
        return db.execute("""SELECT m.parent,m.signature,m.deadline,r.plan_anchor,r.range_hex
            FROM compact_gold_member_retries m JOIN compact_gold_assignments a USING(genesis,request_id,proof)
            JOIN compact_gold_reports r USING(genesis,request_id)
            WHERE m.genesis=? AND m.request_id=?""", (genesis, winner)).fetchone()

    def prepare(self, payload):
        if type(payload) is not dict or payload.keys() != {"head_hash", "request_id"} or not all(map(_hash, payload.values())):
            raise InvalidScope("Expected a Gold winner and exact parent")
        g = self.gateway
        parent, winner = payload["head_hash"], payload["request_id"]
        head = g._ready_head(parent, "Gold report batch")
        key = g.genesis,parent,winner
        audited = audited_reports(g) or ()  # read before the write lock: its own lock can wait for Core
        try:
            with closing(sqlite3.connect(self.database)) as db, db:
                # An accepted place may have arrived after the ordinary staging
                # check. Read this winner's admission before taking the write lock.
                retry = self._member_retry(db, g.genesis, winner)
                if retry:
                    service = getattr(g, "self_reservations", None)
                    if service is None:
                        raise CoreObservationError("The Gold claim window is unavailable")
                    window = service.window(display_only=True)
                    if window is None or window[0] != parent:
                        raise CoreObservationError("The Gold claim window moved before preparation")
                    number = int(retry[4], 16)
                    if (retry[0] != parent or window[1] != retry[3]
                            or number not in service.open_ranges(window, number)):
                        raise InvalidScope("The placed report cannot claim this Gold range")
                db.execute("BEGIN IMMEDIATE")
                if retry != self._member_retry(db, g.genesis, winner):
                    raise CoreObservationError("The winning report placement changed")
                if retry and retry[2] <= int(getattr(g.ticket_assignments, "clock", time)()):
                    raise InvalidScope("The winning report needs a live signature on this parent")
                batch = self._find(db, key)
                if batch is not None and rules_for(g.genesis).autonomous_audits_active(head["head_height"] + 1):
                    # An autonomous template must carry a live deposit for every member.
                    # Discard only the unplaced composition, never the reports, their
                    # placement evidence or a batch already accepted by Core.
                    scope = g.genesis, parent, batch[0]
                    now = int(getattr(g.ticket_assignments, "clock", time)())
                    expired = db.execute("""SELECT 1 FROM compact_gold_batch_members m
                        JOIN compact_gold_batches b USING(genesis,parent,winner)
                        JOIN compact_gold_assignments a USING(genesis,request_id)
                        JOIN compact_gold_deposits d USING(genesis,request_id,proof)
                        WHERE m.genesis=? AND m.parent=? AND m.winner=? AND b.block IS NULL
                        AND d.deadline<=? AND m.request_id NOT IN (SELECT value FROM json_each(?)) LIMIT 1""",
                        (*scope, now, json.dumps(list(audited)))).fetchone()
                    if expired:
                        db.execute("DELETE FROM compact_gold_batch_members WHERE genesis=? AND parent=? AND winner=?", scope)
                        db.execute("DELETE FROM compact_gold_batches WHERE genesis=? AND parent=? AND winner=?", scope)
                        batch = None
                if batch is None:
                    batch_owner = winner
                    root = self._create(db, key, head["head_height"] + 1, retry=retry, audited=audited)
                else:
                    batch_owner, root = batch
                position,path = db.execute("""SELECT position,path FROM compact_gold_batch_members
                                              WHERE genesis=? AND parent=? AND winner=? AND request_id=?""",
                                           (g.genesis,parent,batch_owner,winner)).fetchone()
        except sqlite3.Error as error:
            raise CoreObservationError("Gold report batch unavailable") from error
        g._ready_head(parent, "Gold report batch")
        return {"schema": "PGN_LIGHT_COMPACT_BATCH_V1", **head, "request_id": winner,
                "commitment": root, "position": position, "path": json.loads(path)}

    # In particular, never evict a maximal batch's first 15,536 reports as it is written.
    MAX_REPORT_PLACES = MAX_REPORT_BATCH

    @staticmethod
    def report_batch(genesis, rows, owned=False):
        """The ReportBatch of staged report rows (REPORT_FIELDS of compact_gold_reports).
        owned: the batch of a block whose chain audits every report (each leaf names its owner)."""
        return ReportBatch((GoldReport(genesis,request,int(number,16),round_index,actor,count,science)
                            for request,number,round_index,actor,count,science,_ in rows), owned)

    def owned(self, parent):
        """True when the block on parent audits every report (Core ReportAuditsActive at its height)."""
        rules = rules_for(self.gateway.genesis)
        if not rules.report_audits_from:
            return False
        header = self.gateway._call("getblockheader", [parent])
        return rules.reports_audited(header["height"] + 1)

    @staticmethod
    def _keep_places(db, genesis, parent, batch, rows):
        """The place of every report of an owned batch (see compact_gold_report_places)."""
        # Refresh a previously staged row too. Otherwise the oldest member of the new batch
        # can still be evicted if it was in the cache already.
        db.executemany("INSERT OR REPLACE INTO compact_gold_report_places VALUES (?,?,?,?,?,?,?)",
                       ((genesis,parent,batch.root,row[0],row[3],position,json.dumps(path,separators=(",", ":")))
                        for row in rows for position,path in (batch.path_for(row[0]),)))

        CompactGoldBatches._trim_places(db, genesis)

    @staticmethod
    def _trim_places(db, genesis):
        # A slice can be as small as one row. Do not materialise the entire history per slice.
        limit = CompactGoldBatches.MAX_REPORT_PLACES
        if (db.execute("""SELECT max(rowid) FROM compact_gold_report_places WHERE genesis=?""",
                      (genesis,)).fetchone()[0] or 0) > limit:
            db.execute("""DELETE FROM compact_gold_report_places WHERE genesis=? AND rowid<=(
                          SELECT rowid FROM compact_gold_report_places WHERE genesis=?
                          ORDER BY rowid DESC LIMIT 1 OFFSET ?)""", (genesis, genesis, limit))

    @staticmethod
    def _store(db, key, batch, rows, owned=False):
        db.execute("INSERT INTO compact_gold_batches(genesis,parent,winner,root) VALUES (?,?,?,?)", (*key,batch.root))
        paths = ((*key,row[0],position,json.dumps(path,separators=(",", ":")),row[-1])
                 for row in rows for position,path in (batch.path_for(row[0]),))
        db.executemany("INSERT INTO compact_gold_batch_members VALUES (?,?,?,?,?,?,?)", paths)
        if owned:
            CompactGoldBatches._keep_places(db, key[0], key[1], batch, rows)

    MAX_PLACED_BATCHES = 1024

    def candidate_parents(self, current, depth):
        """Cold start. Seek each distinct parent on the covering primary key.
        Stop as soon as walking the last depth blocks would cost less.
        """
        parents, after = [], ""
        with closing(sqlite3.connect(self.database, timeout=.2)) as db:
            while len(parents) <= depth:
                row = db.execute("""SELECT parent FROM compact_gold_report_places
                    WHERE genesis=? AND parent>? ORDER BY parent LIMIT 1""",
                    (self.gateway.genesis, after)).fetchone()
                if not row:
                    return parents
                after, = row
                if after != current:
                    parents.append(after)
        return None

    def public_candidates(self, block, parent, root=None, limit=1):
        """Probe retained paths by parent, then reconstruct only the committed root.
        A relayed candidate is bounded by the batch wire limit. Never read a
        lease, signature, historic path blob or unbounded set of reports.
        """
        genesis = self.gateway.genesis
        with closing(sqlite3.connect(self.database, timeout=.2)) as db:
            if root is None:
                # The producer and previously received pieces have their own publishers.
                return db.execute("""SELECT 1 FROM compact_gold_report_places p
                    WHERE p.genesis=? AND p.parent=?
                    AND NOT EXISTS (SELECT 1 FROM compact_gold_batches b
                        WHERE b.genesis=? AND b.parent=? AND b.block=?)
                    AND NOT EXISTS (SELECT 1 FROM compact_gold_placed_batches b
                        WHERE b.genesis=? AND b.block=?) LIMIT 1""",
                    (genesis,parent,genesis,parent,block,genesis,block)).fetchone()
            return db.execute("""SELECT p.request_id,p.owner,r.count_root,r.scientific_root
                FROM compact_gold_report_places p LEFT JOIN compact_gold_reports r
                ON r.genesis=p.genesis AND r.request_id=p.request_id AND r.actor_script=p.owner
                WHERE p.genesis=? AND p.parent=? AND p.root=? LIMIT ?""",
                (genesis,parent,root,limit)).fetchall()

    def own_placements(self, floor, after, scan):
        """One bounded page of accepted batch descriptors. The stored positions are dense from zero."""
        try:
            with closing(sqlite3.connect(self.database, timeout=.2)) as db:
                return db.execute("""SELECT b.rowid,b.block,b.parent,b.winner,b.root,
                                     (SELECT position+1 FROM compact_gold_batch_members m
                                      WHERE m.genesis=b.genesis AND m.parent=b.parent AND m.winner=b.winner
                                      ORDER BY position DESC LIMIT 1)
                                     FROM compact_gold_batches b WHERE b.genesis=?
                                     AND b.block IS NOT NULL AND b.height>=?
                                     ORDER BY b.rowid<=?, b.rowid LIMIT ?""",
                                  (self.gateway.genesis, floor, after, scan)).fetchall()
        except sqlite3.Error as error:
            raise CoreObservationError("Gold report batch unavailable") from error

    def placement_rows(self, parent, winner, first, end, root=None):
        """Only this interval, using its existing paths. A missing report invalidates that slice."""
        try:
            with closing(sqlite3.connect(self.database, timeout=.2)) as db:
                rows = db.execute("""SELECT m.position,r.request_id,r.actor_script,r.count_root,
                                            r.scientific_root,m.path,r.parent
                    FROM compact_gold_batch_members m JOIN compact_gold_reports r
                        ON r.genesis=m.genesis AND r.request_id=m.request_id
                    WHERE m.genesis=? AND m.parent=? AND m.winner=? AND m.position>=? AND m.position<?
                    ORDER BY m.position""", (self.gateway.genesis, parent, winner, first, end)).fetchall()
                if rules_for(self.gateway.genesis).ticket_unique_from:
                    rows = self._original_rows(db, parent, winner, first, end, root, rows)
        except sqlite3.Error as error:
            raise CoreObservationError("Gold report batch unavailable") from error
        if len(rows) == end - first and all(row[0] == i for i, row in enumerate(rows, first)):
            for pos, request, owner, count, science, path, active_parent in rows:
                # The report store is keyed by request. A later round may change its
                # parent. Never substitute changed content for the original leaf.
                if active_parent != parent:
                    try:
                        proof = GoldReport(self.gateway.genesis, request, 0, 0, owner, count, science)
                        if root is None or proof.batch_root(pos, json.loads(path), owned=True) != root:
                            return []
                    except (ValueError, KeyError, TypeError):
                        return []
            return [row[:6] for row in rows]
        return []

    def _original_rows(self, db, parent, winner, first, end, root, rows):
        """A ticket of an included report can be reported again after its hour (ticket_unique_from): read the
        original leaf in the archive, checked against the batch root, never the later report."""
        genesis = self.gateway.genesis
        kept = {row[0]: row for row in rows}
        archived = db.execute("""SELECT m.position,m.request_id,m.path,e.evidence
            FROM compact_gold_batch_members m JOIN expired_self_reports e USING(genesis,request_id)
            WHERE m.genesis=? AND m.parent=? AND m.winner=? AND m.position>=? AND m.position<?""",
                              (genesis, parent, winner, first, end)).fetchall() if root is not None else ()
        for position, request, path, evidence in archived:
            try:
                _, _, _, _, _, owner, count, science, *_ = json.loads(evidence)["compact_gold_reports"][0]
                if GoldReport(genesis, request, 0, 0, owner, count, science).batch_root(
                        position, json.loads(path), owned=True) == root:
                    kept[position] = (position, request, owner, count, science, path, parent)
            except (IndexError, KeyError, TypeError, ValueError):
                continue
        return [kept[position] for position in sorted(kept)]

    MAX_PLACED_CHUNKS = 8192

    @staticmethod
    def placement_version(db, genesis, request, owner):
        # _keep_places inserts or refreshes the exact owner's paths by rowid.
        return db.execute("""SELECT rowid,parent,root FROM compact_gold_report_places
            WHERE genesis=? AND request_id=? AND owner=? ORDER BY rowid DESC LIMIT 1""",
            (genesis, request, owner)).fetchone()

    @staticmethod
    def _exclude_placed_members(db, genesis, parent, rows):
        """The verified placement may arrive after the owner's next signature."""
        from self_reservations import SelfReservation
        leaves = {row[0]: tuple(row[3:6]) for row in rows}
        staged = db.execute("""SELECT r.request_id,r.actor_script,r.count_root,r.scientific_root,
                r.range_hex,a.proof,r.parent,r.signature
            FROM compact_gold_reports r JOIN compact_gold_assignments a USING(genesis,request_id)
            WHERE r.genesis=? AND r.parent<>? AND r.request_id IN (SELECT value FROM json_each(?))""",
            (genesis, parent, json.dumps(list(leaves))))
        for request, actor, count, science, number, proof, signed_on, signature in staged:
            if leaves[request] != (actor, count, science):
                continue
            lease = SelfReservation.from_lease(genesis, request, int(number, 16), actor, proof)
            db.execute("INSERT OR IGNORE INTO compact_gold_member_retries VALUES (?,?,?,?,?,?)",
                       (genesis, request, proof, signed_on, signature, lease.deadline))

    def keep_placed(self, block, parent, height, batch, rows, piece, first=None):
        """Keep the report places of an accepted block's batch another node built (its root checked against
        the block's coinbase by the caller), and the piece, to announce it on. first: the position of the piece's
        first report when the piece is one slice of a batch too large for one piece (batch is then a
        ReportSlice), None for a whole batch."""
        g = self.gateway
        try:
            with closing(sqlite3.connect(self.database)) as db, db:
                db.execute("BEGIN IMMEDIATE")
                self._keep_places(db, g.genesis, parent, batch, rows)
                rules = rules_for(g.genesis)
                if rules.report_audits_from and not rules.autonomous_audits_active(height):
                    self._exclude_placed_members(db, g.genesis, parent, rows)
                if first is None:
                    added = db.execute("INSERT OR IGNORE INTO compact_gold_placed_batches VALUES (?,?,?,?)",
                               (g.genesis, block, height, bytes(piece)))
                    if added.rowcount:
                        self._index_piece(db, g.genesis, block, -1, rows, piece)
                    db.execute("""DELETE FROM compact_gold_placed_batches WHERE genesis=? AND rowid NOT IN
                                  (SELECT rowid FROM compact_gold_placed_batches WHERE genesis=?
                                   ORDER BY height DESC LIMIT ?)""", (g.genesis, g.genesis, self.MAX_PLACED_BATCHES))
                else:
                    added = db.execute("INSERT OR IGNORE INTO compact_gold_placed_chunks VALUES (?,?,?,?,?)",
                               (g.genesis, block, first, height, bytes(piece)))
                    if added.rowcount:
                        self._index_piece(db, g.genesis, block, first, rows, piece)
                    db.execute("""DELETE FROM compact_gold_placed_chunks WHERE rowid IN
                                  (SELECT rowid FROM compact_gold_placed_chunks WHERE genesis=?
                                   ORDER BY height DESC,block,first LIMIT -1 OFFSET ?)""",
                               (g.genesis, self.MAX_PLACED_CHUNKS))
        except sqlite3.Error as error:
            raise CoreObservationError("Gold report batch unavailable") from error

    @staticmethod
    def _index_piece(db, genesis, block, first, rows, piece):
        from relay_gold import CHUNK_REPORTS, MAX_PAYLOAD
        # Each member necessarily includes three 64-character hashes.
        if len(rows) * 3 * 64 > len(piece) or len(piece) > MAX_PAYLOAD or (first != -1 and len(rows) > CHUNK_REPORTS):
            return
        slot = db.execute("INSERT INTO compact_gold_cover(genesis,block,first) VALUES (?,?,?)",
                          (genesis, block, first)).lastrowid
        db.executemany("INSERT INTO compact_gold_cover_members VALUES (?,?)", ((slot, r[0]) for r in rows))

    def placed_relayed(self, floor, limit):
        """The placed-batch pieces received from neighbours, from height floor on, newest first."""
        try:
            with closing(sqlite3.connect(self.database, timeout=.2)) as db:
                rows = db.execute("""SELECT piece FROM compact_gold_placed_batches WHERE genesis=? AND height>=?
                                     ORDER BY height DESC LIMIT ?""", (self.gateway.genesis, floor, limit)).fetchall()
        except sqlite3.Error as error:
            raise CoreObservationError("Gold report batch unavailable") from error
        return [bytes(piece) for (piece,) in rows]

    def placement_page(self, floor, after, limit, chunks):
        """Cyclic page of received pieces. Sort row ids only, without sorting the blobs."""
        table = "compact_gold_placed_chunks" if chunks else "compact_gold_placed_batches"
        try:
            with closing(sqlite3.connect(self.database, timeout=.2)) as db:
                return db.execute(f"""SELECT p.rowid,p.piece FROM {table} p JOIN
                    (SELECT rowid AS id FROM {table} WHERE genesis=? AND height>=?
                     ORDER BY rowid<=?,rowid LIMIT ?) page ON p.rowid=page.id
                     ORDER BY p.rowid<=?,p.rowid""",
                                  (self.gateway.genesis, floor, after, limit, after)).fetchall()
        except sqlite3.Error as error:
            raise CoreObservationError("Gold report batch unavailable") from error

    def opening_place(self, report, place, head_height):
        """Recover one inclusion path from an accepted opening. Never synthesize a batch or a receipt."""
        g = self.gateway
        if report.chain != g.genesis or place is None:
            return None
        try:
            block, position, path = place
            header = g._call("getblockheader", [block])
            height, parent = header["height"], header["previousblockhash"]
            if (header["hash"] != block or height > head_height or not header.get("confirmations", 0) > 0
                    or not rules_for(g.genesis).reports_audited(height)):
                return None
            root = report.batch_root(position, path, owned=True)
            if self.block_report_root(block) != root or g._call("getblockhash", [height]) != block:
                return None
            with closing(sqlite3.connect(self.database, timeout=.2)) as db, db:
                db.execute("INSERT OR REPLACE INTO compact_gold_report_places VALUES (?,?,?,?,?,?,?)",
                           (g.genesis, parent, root, report.request, report.owner, position,
                            json.dumps(path, separators=(",", ":"))))
                self._trim_places(db, g.genesis)
            return dict(block=block, height=height, position=position, path=list(path))
        except (KeyError, TypeError, ValueError):
            return None
        except sqlite3.Error as error:
            raise CoreObservationError("Gold report places unavailable") from error

    def _recover_cover(self):
        """Recover retained pieces from older versions once before selecting.

        Decode outside the write transaction. Missing index rows are the
        restart cursor, also after a rollback that inserted more pieces.
        """
        if self._cover_ready:
            return
        from relay_gold import CHUNK_REPORTS, MAX_PAYLOAD, PlacedBatchKind, PlacedChunkKind
        g = self.gateway
        with self._cover_lock:
            if self._cover_ready:
                return
            with closing(sqlite3.connect(self.database, timeout=.2)) as db:
                for table, first, kind in (('batches', '-1', PlacedBatchKind),
                                           ('chunks', 'p.first', PlacedChunkKind)):
                    parser = kind(g)
                    cursor = 0
                    while True:
                        rows = db.execute(f"""SELECT p.rowid,p.block,{first},p.piece
                            FROM compact_gold_placed_{table} p
                            WHERE p.rowid>? AND p.genesis=? AND length(p.piece) BETWEEN 1 AND ?
                            AND NOT EXISTS (SELECT 1 FROM compact_gold_cover c
                                WHERE c.genesis=p.genesis AND c.block=p.block AND c.first={first})
                            ORDER BY p.rowid LIMIT ?""",
                            (cursor, g.genesis, MAX_PAYLOAD, CHUNK_REPORTS)).fetchall()
                        if not rows:
                            break
                        cursor = rows[-1][0]
                        ready = []
                        for rowid, block, offset, piece in rows:
                            if type(piece) is not bytes:
                                continue
                            try:
                                item = parser._item(piece)
                            except (KeyError, TypeError, IndexError, ValueError):
                                continue
                            if item["block"] == block and item.get("first", -1) == offset:
                                ready.append((rowid,block,offset,piece,item["rows"]))
                        if not ready:
                            continue
                        with db:
                            db.execute("BEGIN IMMEDIATE")
                            for rowid, block, offset, piece, members in ready:
                                if db.execute(f"""SELECT 1 FROM compact_gold_placed_{table} p
                                        WHERE p.rowid=? AND p.genesis=? AND p.block=? AND {first}=? AND p.piece=?
                                        AND NOT EXISTS (SELECT 1 FROM compact_gold_cover c WHERE
                                          c.genesis=p.genesis AND c.block=p.block AND c.first={first})""",
                                        (rowid,g.genesis,block,offset,piece)).fetchone():
                                    self._index_piece(db,g.genesis,block,offset,members,piece)
            self._cover_ready = True

    def _covered_for_draw(self, references, excluded, head, *, over=(), unique=False):
        """A reference is never proof. Check the retained piece and this exact active child."""
        if not references:
            return
        from light_gateway import BlockUnknown
        from relay_gold import MAX_PAYLOAD, PlacedBatchKind, PlacedChunkKind
        g = self.gateway
        rules = rules_for(g.genesis)
        checked = {}
        for (block, first), requests in references.items():
            if requests <= excluded:
                continue
            try:
                with closing(sqlite3.connect(self.database, timeout=.2)) as db:
                    if first == -1:
                        kind = PlacedBatchKind
                        row = db.execute("""SELECT height,piece FROM compact_gold_placed_batches
                            WHERE genesis=? AND block=? AND length(piece) BETWEEN 1 AND ?""",
                                         (g.genesis, block, MAX_PAYLOAD)).fetchone()
                    else:
                        kind = PlacedChunkKind
                        row = db.execute("""SELECT height,piece FROM compact_gold_placed_chunks
                            WHERE genesis=? AND block=? AND first=? AND length(piece) BETWEEN 1 AND ?""",
                                         (g.genesis, block, first, MAX_PAYLOAD)).fetchone()
                if not row or type(row[1]) is not bytes:
                    continue
                height, piece = row
                item = kind(g)._item(piece)
                if (item["block"] != block or item.get("first", -1) != first
                        or not 0 < height <= head["head_height"] or not rules.reports_audited(height)):
                    continue
                members = requests.intersection(item["batch"].positions)
                if over:
                    members -= {row[0] for row in item["rows"] if (row[0], row[1]) in over}
                if not members:
                    continue
            except (KeyError, TypeError, IndexError, AttributeError, ValueError):
                continue  # Corrupt piece or invalid path cannot establish membership.
            except sqlite3.Error as error:
                raise CoreObservationError("Gold report places unavailable") from error
            if block not in checked:
                try:
                    try:
                        header = g._call("getblockheader", [block])
                    except BlockUnknown:
                        checked[block] = False
                        continue
                    if (header["hash"] != block or type(header["height"]) is not int
                            or type(header["confirmations"]) is not int or not _hash(header["previousblockhash"])):
                        raise CoreObservationError("Incomplete report coverage header")
                    at = header["height"]
                    if header["confirmations"] <= 0 or at > head["head_height"]:
                        checked[block] = False
                        continue
                    active = g._call("getblockhash", [at])
                    if not _hash(active):
                        raise CoreObservationError("Invalid report coverage block")
                    checked[block] = ((at, header["previousblockhash"], self.block_report_root(block))
                                      if active == block else False)
                except (CoreObservationError, KeyError, TypeError, IndexError, AttributeError, ValueError):
                    checked[block] = None  # Only defer this draw, never persist a temporary Core error.
            if checked[block] is None or checked[block] == (height, item["parent"], item["root"]):
                try:
                    if unique and checked[block] is not None and self._hour_over(block):
                        continue
                except CoreObservationError:
                    pass  # only defers this draw
                excluded.update(members)

    def _hour_over(self, block):
        """Only under the one-report rule. A place known without its signed hour keeps its ticket as long as a ticket
        issued with its block at most: it was issued before."""
        header = self.gateway._call("getblockheader", [block])
        if type(header) is not dict or header.get("hash", block) != block or type(header.get("time")) is not int:
            raise CoreObservationError("Incomplete report placement time")
        over = header["time"] + reserved_seconds(self.gateway.genesis, header["time"])
        return over <= int(getattr(self.gateway.ticket_assignments, "clock", time)())

    def _expired_owners(self, requests):
        """(request, owner) of the archived reports: their signed hour is known and over."""
        with closing(sqlite3.connect(self.database, timeout=.2)) as db:
            return set(db.execute("""SELECT request_id,json_extract(evidence,'$.compact_gold_reports[0][5]')
                FROM expired_self_reports WHERE genesis=? AND json_valid(evidence)
                AND request_id IN (SELECT value FROM json_each(?))""",
                (self.gateway.genesis, json.dumps(list(requests)))))

    def placed_for_draw(self, requests, head, *, observed_places=None):
        """Resolve indexed batch members against this branch, once per parent and per draw."""
        from light_gateway import BlockUnknown
        g = self.gateway
        unique = rules_for(g.genesis).unique_tickets_active(head["head_height"] + 1)
        try:
            self._recover_cover()
            with closing(sqlite3.connect(self.database, timeout=.2)) as db:
                db.execute("BEGIN")
                # Probe requests before slots. SQLite otherwise starts at every piece of this genesis.
                coverage = db.execute("""SELECT c.block,c.first,m.request_id
                    FROM compact_gold_cover_members m CROSS JOIN compact_gold_cover c ON c.id=m.cover
                    WHERE m.request_id IN (SELECT value FROM json_each(?)) AND c.genesis=?""",
                    (json.dumps(list(requests)), g.genesis)).fetchall()
                rows = db.execute("""SELECT parent,root,request_id,owner FROM compact_gold_report_places
                    WHERE genesis=? AND request_id IN (SELECT value FROM json_each(?))""",
                    (g.genesis, json.dumps(list(requests)))).fetchall()
            over = self._expired_owners(requests) if unique else ()
        except sqlite3.Error as error:
            raise CoreObservationError("Gold report places unavailable") from error
        # Both candidates and verified relay placements use this table. Never treat a row alone
        # as settlement. No SQLite cursor, write lock or selection cache across Core reads.
        indexed = {}
        if observed_places is not None:
            observed_places.update({request: set() for request in requests})
        references = {}
        for block, first, request in coverage:
            references.setdefault((block, first), set()).add(request)
            if observed_places is not None:
                observed_places[request].add((block, first))
        for parent, root, request, owner in rows:
            if observed_places is not None:
                observed_places[request].add((parent, root))
            if parent == head["head_hash"] or (request, owner) in over:
                continue
            indexed.setdefault(parent, {}).setdefault(root, set()).add(request)
        excluded = set()
        for parent, roots in indexed.items():
            try:
                try:
                    header = g._call("getblockheader", [parent])
                except BlockUnknown:
                    # The parent itself was absent after a rebuild. A missing
                    # child/body after a known active header is inconclusive.
                    continue
                if (type(header) is not dict or type(header.get("height")) is not int
                        or header["height"] < 0 or type(header.get("confirmations")) is not int
                        or header.get("hash", parent) != parent):
                    raise CoreObservationError("Incomplete report placement header")
                height = header["height"] + 1
                if header["confirmations"] <= 0 or height > head["head_height"]:
                    continue
                block = g._call("getblockhash", [height])
                if not _hash(block):
                    raise CoreObservationError("Invalid report placement block")
                root = self.block_report_root(block)
                if not unique or (root in roots and not self._hour_over(block)):
                    excluded.update(roots.get(root, ()))
            except (CoreObservationError, KeyError, TypeError, IndexError, AttributeError, ValueError):
                # Defer only uncertain candidates for this one draw. Never persist an exclusion.
                excluded.update(*roots.values())
        self._covered_for_draw(references, excluded, head, over=over, unique=unique)
        return excluded

    def placed_reservations(self, pieces, height):
        """A peer may have the accepted batch, but missed the original report.
        The index also contains candidates. Only a canonical place ends Searching.
        Check the index in one read before looking up any block."""
        keys = {(piece.request, piece.owner) for piece in pieces}
        if not keys:
            return set()
        with closing(sqlite3.connect(self.database, timeout=.2)) as db:
            indexed = db.execute("""SELECT DISTINCT request_id,owner FROM compact_gold_report_places
                WHERE genesis=? AND request_id IN (SELECT value FROM json_each(?))""",
                (self.gateway.genesis, json.dumps([request for request, _ in keys]))).fetchall()
        return {request for request, owner in keys.intersection(indexed)
                if self.report_place(request, owner, height) is not None}

    def report_place(self, request, owner, head_height, report=None, *, strict=False):
        """Where a block of this branch carries the report (request, owner) in its report batch, on a chain that
        audits every report: dict(block, height, position, path), or None. The block is the child of the batch's
        parent on this branch, and its coinbase must commit exactly that batch root."""
        g = self.gateway
        # Multiple candidates can share a parent. Look up the exact committed root
        # rather than taking the newest N rows, which can hide the winning one.
        before = None
        try:
            with closing(sqlite3.connect(self.database, timeout=.2)) as db:
                while True:
                    query = """SELECT DISTINCT parent FROM compact_gold_report_places
                               WHERE genesis=? AND request_id=? AND owner=?"""
                    keys = (g.genesis, request, owner)
                    if before is not None:
                        query += " AND parent<?"
                        keys += (before,)
                    parents = db.execute(query + " ORDER BY parent DESC LIMIT 16", keys).fetchall()
                    if not parents:
                        return None
                    before = parents[-1][0]
                    for parent, in parents:
                        try:
                            header = g._call("getblockheader", [parent])
                            if strict and (type(header) is not dict or type(header.get("height")) is not int
                                           or header["height"] < 0 or type(header.get("confirmations")) is not int
                                           or header.get("hash", parent) != parent):
                                raise CoreObservationError("Incomplete report placement header")
                            height = header["height"] + 1
                            if height > head_height or not header.get("confirmations", 0) > 0:
                                continue
                            block = g._call("getblockhash", [height])
                            if strict and not _hash(block):
                                raise CoreObservationError("Invalid report placement block")
                            root = self.block_report_root(block)
                            row = db.execute("""SELECT position,path FROM compact_gold_report_places
                                               WHERE genesis=? AND request_id=? AND owner=? AND parent=? AND root=?""",
                                             (g.genesis, request, owner, parent, root)).fetchone()
                            if row is not None:
                                path = json.loads(row[1])
                                if report is not None and (not isinstance(path, list)
                                        or report.batch_root(row[0], path, owned=True) != root):
                                    continue
                                return dict(block=block, height=height, position=row[0], path=path)
                        except (KeyError, TypeError, ValueError, IndexError, AttributeError) as error:
                            if strict:
                                raise CoreObservationError("Report placement unavailable") from error
                            continue
                    if len(parents) < 16:
                        return None
        except sqlite3.Error as error:
            raise CoreObservationError("Gold report places unavailable") from error

    _ROOT_PREFIX = "6a18" + b"PGN-GOLD-AUDIT-REPORTS-1".hex() + "20"

    def block_report_root(self, block):
        """The report batch root a block's coinbase commits (Core ReadReportBatchRoot), or None."""
        cache = self.__dict__.setdefault("_block_roots", {})
        if block in cache:
            return cache[block]
        found = None
        # A partial response must not poison the negative cache or authorise
        # reissuing reports on the next draw at this same tip.
        body = self.gateway._call("getblock", [block, 2])
        try:
            _wire(body.get("hash", block) == block, "Report block identity")
            outputs = body["tx"][0]["vout"]
            _wire(type(outputs) is list and outputs, "Report coinbase outputs")
            for output in outputs:
                script = output["scriptPubKey"]["hex"]
                canonical_hex(script)
                if script.startswith(self._ROOT_PREFIX) and len(script) == len(self._ROOT_PREFIX) + 64:
                    found = script[len(self._ROOT_PREFIX):]
        except (AttributeError, IndexError, KeyError, TypeError, ValueError) as error:
            raise CoreObservationError("Incomplete report coinbase") from error
        if len(cache) > 4096:
            cache.clear()
        cache[block] = found
        return found

    @staticmethod
    def exact_members(winner, members):
        """True for a batch's member list as the neighbour relay carries it: [[request_id, count_root,
        scientific_root], ...], distinct requests, the winner among them, at most MAX_REPORT_BATCH."""
        if (type(members) is not list or not 0 < len(members) <= MAX_REPORT_BATCH
                or any(type(member) is not list or len(member) != 3 or not all(map(_hash, member))
                       for member in members)):
            return False
        requests = [member[0] for member in members]
        return len(set(requests)) == len(requests) and winner in requests

    def adoption(self, db, key, root, members, owned=False):
        """How this node stands towards a report batch another node prepared on key's parent.

        The checks of prepare, on the batch it built: every member is a report staged here on that
        exact parent (stage_report checked its signatures and ticket), the winner is one of them, early
        audit keeps the winner alone, and these staged reports give exactly root in exactly the listed
        order. members has passed exact_members. Returns (status, batch), status one of:
          new        every check holds and this root is not known here yet: it may be kept apart
          held       this root is already this node's own batch or a relayed one kept here
          missing    a member is not staged here on that parent (yet)
          differs    a member is staged here with other roots (its owner signed two reports)
          early      more than the winner, while this node runs early audits
          forged     the listed roots, order or root do not make this batch
        """
        genesis,parent,winner = key
        listed = json.dumps([member[0] for member in members], separators=(",", ":"))
        staged = {row[0]: row for row in db.execute(f"""SELECT {self.REPORT_FIELDS} FROM compact_gold_reports
                    WHERE genesis=? AND parent=? AND request_id IN (SELECT value FROM json_each(?))""",
                    (genesis,parent,listed))}
        if len(staged) != len(members):
            return "missing", None
        rows = [staged[request] for request,_,_ in members]
        if any((row[4],row[5]) != (count,science) for row,(_,count,science) in zip(rows,members)):
            return "differs", None
        if _early_pledges(self.gateway) and len(members) != 1:
            return "early", None
        try:
            batch = self.report_batch(genesis, rows, owned)
        except ValueError:
            return "forged", None
        if batch.root != root or [request for request,_,_ in members] != sorted(batch.positions, key=batch.positions.get):
            return "forged", None
        known = db.execute("""SELECT 1 FROM compact_gold_batches WHERE genesis=? AND parent=? AND root=?
                              UNION ALL SELECT 1 FROM compact_gold_relayed_batches
                              WHERE genesis=? AND parent=? AND root=? LIMIT 1""",
                           (genesis,parent,root,genesis,parent,root)).fetchone()
        return ("held" if known else "new"), batch

    def judge_adoption(self, key, root, members):
        """adoption's status, read without writing; CoreObservationError when the store is unavailable."""
        try:
            owned = self.owned(key[1])
            with closing(sqlite3.connect(self.database, timeout=.2)) as db:
                return self.adoption(db, key, root, members, owned)[0]
        except sqlite3.Error as error:
            raise CoreObservationError("Gold report batch unavailable") from error

    def adopt(self, key, root, members):
        """Keep apart a report batch prepared at another node, so this node can judge a Gold claim on that
        commitment. It never becomes this node's own batch: prepare still builds its batch from the
        reports staged here. Relayed batches of older parents are dropped. True when kept now, False when
        already known; InvalidScope unless adoption says new or held."""
        if not self.exact_members(key[2], members) or not _hash(root):
            raise InvalidScope("Expected an exact Gold report batch")
        g = self.gateway
        genesis,parent,winner = key
        g._ready_head(parent, "Gold report batch")
        owned = self.owned(parent)
        try:
            with closing(sqlite3.connect(self.database)) as db, db:
                db.execute("BEGIN IMMEDIATE")
                db.execute("DELETE FROM compact_gold_relayed_batches WHERE genesis=? AND parent<>?", (genesis,parent))
                status, batch = self.adoption(db, key, root, members, owned)
                if status == "new":
                    db.execute("INSERT INTO compact_gold_relayed_batches VALUES (?,?,?,?,?)",
                               (genesis,parent,root,winner,json.dumps(members,separators=(",", ":"))))
                if owned and status in ("new", "held") and batch is not None:
                    staged = {row[0]: row for row in db.execute(f"""SELECT {self.REPORT_FIELDS} FROM compact_gold_reports
                                WHERE genesis=? AND parent=? AND request_id IN (SELECT value FROM json_each(?))""",
                                (genesis,parent,json.dumps([member[0] for member in members])))}
                    self._keep_places(db, genesis, parent, batch, [staged[member[0]] for member in members])
        except sqlite3.Error as error:
            raise CoreObservationError("Gold report batch unavailable") from error
        if status not in ("new", "held"):
            raise InvalidScope("This node cannot keep that Gold report batch: " + status)
        return status == "new"

    def retire_relayed(self, head_hash):
        """Drop the relayed batches of every parent but head_hash: a batch serves a Gold on its parent only."""
        try:
            with closing(sqlite3.connect(self.database, timeout=.2)) as db, db:
                db.execute("DELETE FROM compact_gold_relayed_batches WHERE genesis=? AND parent<>?",
                           (self.gateway.genesis,head_hash))
        except sqlite3.Error as error:
            raise CoreObservationError("Gold report batch unavailable") from error

    def relayed(self, head_hash):
        """[(winner, root, members)] of the relayed batches kept for head_hash."""
        try:
            with closing(sqlite3.connect(self.database, timeout=.2)) as db:
                rows = db.execute("""SELECT winner,root,members FROM compact_gold_relayed_batches
                                     WHERE genesis=? AND parent=?""", (self.gateway.genesis,head_hash)).fetchall()
        except sqlite3.Error as error:
            raise CoreObservationError("Gold report batch unavailable") from error
        return [(winner, root, json.loads(members)) for winner, root, members in rows]

    def deposit_rows(self, key, root):
        """Frozen membership for this parent, even if a different member prepared the batch."""
        with closing(sqlite3.connect(self.database)) as db:
            db.execute("BEGIN")
            batch = self._find(db, key)
            if batch is None or batch[1] != root:
                raise InvalidScope("No local deposit batch on this parent")
            rows = db.execute("""SELECT m.request_id,d.report_id,d.script,a.proof
                FROM compact_gold_batch_members m
                LEFT JOIN compact_gold_assignments a USING(genesis,request_id)
                LEFT JOIN compact_gold_deposits d ON d.genesis=m.genesis AND d.request_id=m.request_id
                    AND d.proof=a.proof
                WHERE m.genesis=? AND m.parent=? AND m.winner=? ORDER BY m.position""",
                (*key[:2], batch[0]))
            from gold_audit_proof import GOLD_MAX_BASE_BYTES
            remaining = GOLD_MAX_BASE_BYTES
            for request, identity, script, proof in rows:
                if type(script) is not bytes or not 0 < len(script) <= remaining:
                    raise InvalidScope("Missing or oversized autonomous deposit")
                remaining -= len(script)
                yield request, identity, script, proof

    def _create(self, db, key, height=None, *, retry=None, audited=()):
        genesis,parent,winner=key
        if height is None and rules_for(genesis).autonomous_audits_from:
            height = self.gateway._call("getblockheader", [parent])["height"] + 1
        fields = self.REPORT_FIELDS
        if retry:
            selected = db.execute(f"""UPDATE compact_gold_reports SET parent=?,signature=?
                WHERE genesis=? AND request_id=? RETURNING {fields}""",
                (parent, retry[1], genesis, winner)).fetchone()
        else:
            selected = db.execute(f"""SELECT {fields} FROM compact_gold_reports
                                     WHERE genesis=? AND parent=? AND request_id=?""", key).fetchone()
        if selected is None:
            raise InvalidScope("Stage the signed winning report on the exact Gold parent")
        # Contenders covered by the shared snapshot reuse it. A winner that
        # arrives after that snapshot may still publish its own report.
        frozen = db.execute("SELECT 1 FROM compact_gold_batches WHERE genesis=? AND parent=? LIMIT 1",
                            (genesis,parent)).fetchone()
        early = _early_pledges(self.gateway)
        if rules_for(genesis).autonomous_audits_active(height):
            # Freeze only a batch that fits with the proof, a maximal claim and the payment reserve.
            from gold_audit_proof import GOLD_BATCH_REST_BYTES, GOLD_BLOCK_RESERVE_BYTES, GOLD_MAX_BASE_BYTES
            budget = GOLD_MAX_BASE_BYTES - GOLD_BLOCK_RESERVE_BYTES - GOLD_BATCH_REST_BYTES - MAX_GOLD_CLAIM_HEX // 2
            now = int(getattr(self.gateway.ticket_assignments, "clock", time)())
            limit = 1 if frozen or early else MAX_REPORT_BATCH
            settlement = getattr(self.gateway, "gold_settlement", None)
            admits = (settlement.admitted_deposits if settlement is not None and settlement.autonomous_admits is None
                      else None)
            columns = ",".join("r." + field for field in fields.split(","))
            # First the tickets whose hour ends first: a report left out of more than prior_anchor_reach blocks loses
            # the draw of its finished audits, and both are computed again (ticket 414 of bench zero-doublon67,
            # 22 Dec 2026: 42 places a block, given by range number).
            staged = db.execute(f"""SELECT {columns},d.script
                    FROM compact_gold_reports r JOIN compact_gold_assignments a USING(genesis,request_id)
                    JOIN compact_gold_deposits d USING(genesis,request_id,proof)
                    WHERE r.genesis=? AND r.parent=?
                    AND (d.deadline>? OR r.request_id IN (SELECT value FROM json_each(?)))
                    ORDER BY r.request_id<>?,d.deadline,r.request_id LIMIT ?""",
                    (genesis,parent,now,json.dumps(list(audited)),winner,limit))
            candidates, following = [], next(staged, None)
            if following is None or following[0] != winner:
                raise InvalidScope("Missing or expired winning deposit")
            # A place costs its script, a zero amount and the CompactSize script length.
            while following is not None and len(following[-1]) + 11 <= budget:
                # The block carries only what Core accepts on this parent. The others keep their report, and their
                # room goes to the next ones: a block after a full one carried 14 to 19 reports instead of 42, the
                # reports of the block before took the other places (same bench). Twice the room is asked at once.
                rows, scripts, asked = [], [], 2 * budget
                while following is not None and len(following[-1]) + 11 <= asked:
                    *row, script = following
                    asked -= len(script) + 11
                    rows.append(row)
                    scripts.append(script)
                    following = next(staged, None)
                verdicts = (admits(parent, height, scripts, winner=None if candidates else 0) if admits
                            else [True] * len(rows))
                if not candidates and not verdicts[0]:
                    raise InvalidScope("The winning ticket is no longer open to its owner on this branch")
                for row, script, admitted in zip(rows, scripts, verdicts, strict=True):
                    if admitted and len(script) + 11 <= budget:
                        candidates.append(row)
                        budget -= len(script) + 11
            if not candidates:
                raise InvalidScope("Missing or expired winning deposit")
            batch = self.report_batch(genesis, candidates, owned=True)
            self._store(db, key, batch, candidates, owned=True)
            return batch.root
        others = [] if frozen or early else db.execute(f"""SELECT {fields} FROM compact_gold_reports r
                                WHERE r.genesis=? AND r.parent=? AND r.request_id<>?
                                AND NOT EXISTS (SELECT 1 FROM compact_gold_member_retries m
                                    WHERE m.genesis=r.genesis AND m.request_id=r.request_id)
                                ORDER BY r.range_hex,r.request_id LIMIT ?""", (*key,MAX_REPORT_BATCH-1)).fetchall()
        candidates = [selected, *others]
        owned = self.owned(parent)
        batch = self.report_batch(genesis, candidates, owned)
        self._store(db, key, batch, candidates, owned)
        return batch.root

    @staticmethod
    def _find(db, key):
        return db.execute("""SELECT b.winner,b.root FROM compact_gold_batch_members m
                             JOIN compact_gold_batches b USING(genesis,parent,winner)
                             WHERE m.genesis=? AND m.parent=? AND m.request_id=?
                             ORDER BY b.winner LIMIT 1""", key).fetchone()

    @staticmethod
    def remember_quote(db, key, root, claim):
        # Only the winner's active generation may be preserved. NULL position
        # means the batch was verified by relay only and cannot be submitted here.
        db.execute("""INSERT OR IGNORE INTO compact_gold_quotes
            (genesis,parent,request_id,root,claim,proof,position,path,signature)
            SELECT a.genesis,?,a.request_id,?,?,a.proof,m.position,m.path,m.signature
            FROM compact_gold_assignments a
            LEFT JOIN compact_gold_batches b ON b.genesis=a.genesis AND b.parent=? AND b.root=?
            LEFT JOIN compact_gold_batch_members m ON m.genesis=b.genesis AND m.parent=b.parent
                AND m.winner=b.winner AND m.request_id=a.request_id
            WHERE a.genesis=? AND a.request_id=?""", (key[1], root, claim, key[1], root, key[0], key[2]))

    def require(self, key, root, *, relayed=False, claim=None):
        """The claim's commitment is this node's own batch for key; with relayed, a batch received
        through the neighbour relay on that parent with that root and member also judges it."""
        try:
            with closing(sqlite3.connect(self.database)) as db:
                batch = self._find(db, key)
                if batch is not None and batch[1] == root:
                    return
                if claim is not None and db.execute("""SELECT 1 FROM compact_gold_quotes q
                        JOIN compact_gold_assignments a USING(genesis,request_id,proof)
                        WHERE q.genesis=? AND q.parent=? AND q.request_id=? AND q.root=? AND q.claim=?
                        AND (q.position IS NOT NULL OR ?)""", (*key, root, claim, relayed)).fetchone():
                    return
                kept = db.execute("""SELECT members FROM compact_gold_relayed_batches
                                     WHERE genesis=? AND parent=? AND root=?""", (*key[:2],root)).fetchone() if relayed else None
                if kept is None or key[2] not in (member[0] for member in json.loads(kept[0])):
                    raise InvalidScope("Gold claim does not match the prepared report batch")
        except sqlite3.Error as error:
            raise CoreObservationError("Gold report batch unavailable") from error

    def accept(self, db, key, root, block, height):
        genesis,parent,_ = key
        batch = self._find(db, key)
        if batch is None or batch[1] != root:
            kept = db.execute("""UPDATE compact_gold_quotes SET block=?,height=?
                WHERE genesis=? AND parent=? AND request_id=? AND root=? AND position IS NOT NULL""",
                              (block, height, *key, root))
            if kept.rowcount:
                return
            raise CoreObservationError("Accepted Gold is missing its active report batch")
        result = db.execute("""UPDATE compact_gold_batches SET block=?,height=?
                               WHERE genesis=? AND parent=? AND winner=? AND root=?""",
                            (block,height,genesis,parent,batch[0],root))
        if result.rowcount != 1:
            raise CoreObservationError("Accepted Gold is missing its active report batch")

    def _own_leaf(self, request, owner, count, science, position, path, root):
        """This exact report is the batch member, not a later report on the same range."""
        try:
            return GoldReport(self.gateway.genesis, request, 0, 0, owner, count, science).batch_root(
                position, json.loads(path), owned=True) == root
        except (IndexError, KeyError, TypeError, ValueError):
            return False

    def has_canonical(self, request, head):
        g = self.gateway
        try:
            with closing(sqlite3.connect(self.database)) as db:
                entries = db.execute("""SELECT b.block,b.height FROM compact_gold_batch_members m
                                       JOIN compact_gold_batches b USING(genesis,parent,winner)
                                       WHERE m.genesis=? AND m.request_id=? AND b.block IS NOT NULL AND b.height<=?
                                       UNION ALL SELECT block,height FROM compact_gold_quotes
                                       WHERE genesis=? AND request_id=? AND height<=? AND block IS NOT NULL
                                       ORDER BY height DESC""", (g.genesis,request,head["head_height"])*2).fetchall()
        except sqlite3.Error as error:
            raise CoreObservationError("Gold report inclusion unavailable") from error
        return any(g._call("getblockhash",[height]) == block for block,height in entries)

    def pending_work(self, head, request_id=None, *, newest_first=False):
        """Read unsettled reports at the relay's exact canonical tip."""
        broker = getattr(self.gateway, "early_audit_challenges", None)
        if broker is not None:
            assignments = getattr(self.gateway, "ticket_assignments", None)
            if assignments is not None:
                plan, _ = self.gateway.gold_plan_at(head)
                assignments.expire_audits(self.gateway, head, plan["anchor"])
            with self._pending_lock:
                rows = self._early_pending_at(head, broker.store)
                selected = rows if request_id is None else [row for row in rows if row[2].request == request_id]
                if newest_first:
                    selected = sorted(selected, key=lambda row: row[4], reverse=True)
                return len(selected), [row[:4] for row in selected]
        if request_id is not None:
            return self._pending_work(head, request_id)
        with self._pending_lock:
            count, rows = self._pending_work(head, None)
            return count, sorted(rows, key=lambda row: row[1], reverse=True) if newest_first else rows

    def early_reports_changed(self):
        with self._pending_lock:
            self._early_projection = None

    def _early_pending_at(self, head, store):
        g = self.gateway
        tip = head["head_hash"]
        cached = self._early_projection
        if cached is not None and cached[0] == tip and monotonic() < cached[1]:
            return cached[2]
        try:
            pending = {request: (anchor, owner, identity, bool(ready))
                       for anchor, request, owner, identity, ready in store.active_reports(g.genesis)}
            rows = []
            with closing(sqlite3.connect(self.database)) as db, db:
                db.execute("BEGIN")
                requests = list(pending)
                for first in range(0, len(requests), 100):
                    group = requests[first:first + 100]
                    rows.extend(db.execute("""SELECT request_id,range_hex,round,actor_script,count_root,scientific_root,rowid
                        FROM compact_gold_reports WHERE genesis=? AND request_id IN (""" + ",".join("?" for _ in group)
                        + ")", (g.genesis, *group)).fetchall())
            settled = {}
            for first in range(0, len(requests), 100):
                states = exact_audit_states(g._call, requests[first:first + 100], tip)
                settled.update((row["request_id"], row) for row in states if row["audited"])
            branch = {}
            active = []
            for request, number, round_index, owner, count, science, arrival in rows:
                if request in settled:
                    continue
                anchor, pledged_owner, identity, ready = pending[request]
                report = GoldReport(g.genesis, request, int(number, 16), round_index, owner, count, science)
                if owner != pledged_owner or report.identity[::-1].hex() != identity:
                    continue
                if anchor not in branch:
                    header = g._call("getblockheader", [anchor])
                    _wire(type(header) is dict and header.get("hash") == anchor
                          and type(header.get("confirmations")) is int
                          and _uint(header.get("height"), 1 << 31), "early audit anchor")
                    branch[anchor] = header["height"] if header["confirmations"] > 0 else None
                height = branch[anchor]
                if height is not None:
                    active.append((anchor, height, report, ready, arrival))
        except (sqlite3.Error, ValueError) as error:
            raise CoreObservationError("Early audit backlog unavailable") from error
        g._ready_head(tip, "early audit projection")
        for request, observed in settled.items():
            anchor, owner, identity, _ = pending[request]
            if (observed.get("certified_report") == identity and observed.get("challenge_anchor") == anchor
                    and observed.get("certified_owner") == owner and _hash(observed.get("settlement_block"))):
                g.retire_early_audit(request, identity, anchor, owner)
        active.sort(key=lambda row: (row[1], row[2].range_number))
        self._early_projection = tip, monotonic() + 1, active
        return active

    def retire_early_metadata(self, scope):
        try:
            with closing(sqlite3.connect(self.database)) as db, db:
                db.execute("PRAGMA secure_delete=ON")
                db.execute("""DELETE FROM compact_gold_reports AS r
                    WHERE genesis=? AND request_id=? AND actor_script=?
                    AND NOT EXISTS (SELECT 1 FROM compact_gold_batch_members m
                                    WHERE m.genesis=r.genesis AND m.request_id=r.request_id)""",
                           (scope.chain, scope.request, scope.owner))
        except sqlite3.Error as error:
            raise CoreObservationError("Could not retire confirmed report metadata") from error

    def _pending_work(self, head, request_id):
        g = self.gateway
        cached = self._pending_projection if request_id is None else None
        tip = head["head_hash"]
        prior = incremental = None
        if cached is not None:
            (old_tip, old_revision, old_changes), old_projection, old_height, old_proof = cached
            if old_tip == tip or (old_height < head["head_height"]
                    and g._call("getblockhash",[old_height]) == old_tip):
                prior = old_proof
        try:
            with closing(sqlite3.connect(self.database,timeout=0.1)) as db:
                db.execute("BEGIN")
                projection = None
                if request_id is None:
                    revision, changes, changed_height = db.execute("""SELECT r.revision,COALESCE(c.revision,0),c.changed_height
                        FROM compact_gold_batch_revision r LEFT JOIN compact_gold_batch_changes c USING(genesis)
                        WHERE r.genesis=?""", (g.genesis,)).fetchone() or (0, 0, None)
                    key = tip, revision, changes
                    if cached is not None and cached[0] == key:
                        projection = cached[1]
                    elif prior is not None and ((revision, changes) == (old_revision, old_changes) or (
                            revision == old_revision + 1 and changes == old_changes + 1
                            and changed_height is not None and changed_height >= old_height)):
                        # A later root may cover an already counted request.
                        # Rebuild in that case to preserve exact deduplication.
                        overlaps = db.execute("""SELECT 1 FROM compact_gold_batches b
                            JOIN compact_gold_batch_members m USING(genesis,parent,winner)
                            JOIN compact_gold_batch_members earlier ON earlier.genesis=m.genesis
                                AND earlier.request_id=m.request_id
                            JOIN compact_gold_batches previous ON previous.genesis=earlier.genesis
                                AND previous.parent=earlier.parent AND previous.winner=earlier.winner
                            WHERE b.genesis=? AND b.height>=? AND b.height<? AND previous.height<?
                            LIMIT 1""", (g.genesis,old_height,head["head_height"],old_height)).fetchone()
                        if overlaps is None:
                            incremental = old_projection
                if projection is None:
                    sql = """SELECT b.block,b.height,m.request_id,r.range_hex,r.round,
                        r.actor_script,r.count_root,r.scientific_root,m.position,m.path,b.root FROM compact_gold_batches b
                        JOIN compact_gold_batch_members m USING(genesis,parent,winner)
                        JOIN compact_gold_reports r ON r.genesis=m.genesis AND r.request_id=m.request_id
                        WHERE b.genesis=? AND b.height<?"""
                    params = (g.genesis,head["head_height"])
                    if request_id is not None:
                        sql += " AND m.request_id=?"
                        params += (request_id,)
                    if incremental is not None:
                        sql += " AND b.height>=?"
                        params += (old_height,)
                    entries = db.execute(sql+" ORDER BY b.height DESC,r.range_hex",params).fetchall()
                    if rules_for(g.genesis).ticket_unique_from:
                        entries = [e for e in entries if self._own_leaf(e[2], e[5], e[6], e[7], *e[8:])]
                    entries = [e[:8] for e in entries]
                ready = {request for request, in db.execute("""SELECT request_id FROM compact_gold_receipts
                    WHERE genesis=? AND checked_head=?""",(g.genesis,head["head_hash"]))}
        except sqlite3.Error as error:
            raise CoreObservationError("Compact Gold backlog unavailable") from error
        if projection is None:
            projection, proof = self._build_pending_projection(entries,head,prior,incremental)
            if request_id is None:
                g._ready_head(head["head_hash"], "compact Gold audit projection")
                self._pending_projection = key, projection, head["head_height"], proof
        checked, pending = projection
        return checked, [(block,height,report,report.request in ready) for block,height,report in pending]

    def _build_pending_projection(self, entries, head, prior, incremental):
        g = self.gateway
        verified_blocks, verified_settled = prior if prior is not None else ({}, frozenset())
        known_blocks, requests = {}, {}
        for block,height,request,number,ordinal,owner,count,science in entries:
            if height not in known_blocks:
                known_blocks[height] = verified_blocks.get(height) or g._call("getblockhash",[height])
            if known_blocks[height] == block and request not in requests:
                requests[request] = (block, height, number, ordinal, owner, count, science)
        carried = incremental[1] if incremental is not None else ()
        waiting = sorted([request for request in requests if request not in verified_settled] +
                         [report.request for _,_,report in carried])
        settled = {request for request in requests if request in verified_settled}
        for first in range(0,len(waiting),100):
            settled.update(settled_audit_requests(g._call,waiting[first:first+100],head["head_hash"]))
        pending = tuple(
            (block, height, GoldReport(g.genesis,request,int(number,16),ordinal,owner,count,science))
            for request, (block, height, number, ordinal, owner, count, science) in requests.items()
            if request not in settled
        ) + tuple(entry for entry in carried if entry[2].request not in settled)
        if incremental is not None:
            return (incremental[0]+len(requests), pending), prior
        # The database returns the newest inclusions first. Only verified results
        # on an ancestor of the current tip can survive a refresh.
        recent = frozenset(islice((request for request in requests if request in settled), MAX_CACHED_SETTLED))
        recent_blocks = dict(islice(known_blocks.items(), MAX_CACHED_SETTLED))
        return (len(requests), pending), (recent_blocks, recent)

    def backlog_snapshot(self, head):
        return self.describe_backlog(*self.pending_work(head))

    @staticmethod
    def describe_backlog(checked, rows, slots=None, *, open_slots=None):
        waiting = [report.request for _,_,report,ready in rows if not ready]
        unsettled = len(waiting)
        unresolved = 2 * unsettled
        backlog = {"scope":"gateway_signed_reports","checked":checked,"unsettled":unsettled,
                   "complete":True,"pending_audits":unresolved}
        if slots is not None:
            occupied = {(request, job["slot"]) for request in waiting for job in slots[request]
                        if job["state"] == "committed" or (job["state"] == "assigned" and not job["expired"])}
            available = unresolved - len(occupied) if open_slots is None else len(open_slots - occupied)
            backlog.update(available_audits=available, occupied_audits=len(occupied))
        return backlog

    def early_audit_assignment(self, head, job):
        g = self.gateway
        broker = g.early_audit_challenges
        request, identity, anchor = job["request_id"], job["report_block"], job["seed_block"]
        scope = broker.store.pending_scope(g.genesis, request)
        if scope is None or scope.head != anchor or not broker.authorize(scope, head):
            return None
        if request in settled_audit_requests(g._call, [request], head["head_hash"]):
            return None
        try:
            with closing(sqlite3.connect(self.database)) as db:
                row = db.execute("""SELECT plan_anchor,range_hex,round,actor_script,count_root,scientific_root
                    FROM compact_gold_reports WHERE genesis=? AND request_id=?""", (g.genesis, request)).fetchone()
                grant = db.execute("SELECT proof FROM compact_gold_assignments WHERE genesis=? AND request_id=?",
                                   (g.genesis,request)).fetchone()
            if row is None:
                return None
            plan, number, round_index, owner, counts, science = row
            report = GoldReport(g.genesis, request, int(number, 16), round_index, owner, counts, science)
            if owner != scope.owner or report.identity[::-1].hex() != identity:
                return None
            nonce, signed_pledge = broker.store.receipt_context(scope, identity)
        except (sqlite3.Error, ValueError) as error:
            raise CoreObservationError("Early audit assignment unavailable") from error
        header = g._call("getblockheader", [anchor])
        if header.get("hash") != anchor or not _uint(header.get("height"), 1 << 31) or header["confirmations"] <= 0:
            return None
        work_request = dict(anchor=plan,actor_script=owner,round=round_index,head_hash=head["head_hash"],engine_contract=True)
        if grant is not None:
            work_request["assigned_ticket"] = grant[0]
        work = g.planned_work(work_request,audit_assignment=True)["work"]
        _wire(work.get("request_id") == request and work.get("range") == str(report.range_number)
              and all(work.get(k) == job[k] for k in ("start", "end")), "canonical early audit range")
        return dict(owner=owner, height=header["height"], range=str(report.range_number), round=round_index,
                    count_root=counts, scientific_root=science,
                    pledge=dict(anchor=anchor, challenger=scope.challenger, seal=scope.digest("SEAL", nonce),
                                pledge=signed_pledge),
                    opening=dict(anchor=anchor, challenger=scope.challenger, nonce=nonce, report=identity),
                    work={**work, "ticket": work["ticket_id"]}, audit_centiles=4)

    def _settlement(self, report, head):
        g = self.gateway
        request = report.request
        rows = g._call("getpgnauditstate", [0,1,request,None,head["head_hash"]])
        if not rows or rows[0].get("audited") is not True:
            return None
        row = rows[0]
        jobs = row.get("jobs", [])
        if (row.get("request_id") != request or row.get("details_root") != report.scientific_root or len(jobs) != 2
                or {job.get("slot") for job in jobs} != {0,1}
                or any(job.get("state") != "passed" for job in jobs)):
            raise CoreObservationError("Compact audit settlement differs from its requested report")
        heights = {job.get("passed_height") for job in jobs}
        if len(heights) != 1:
            raise CoreObservationError("Compact audit slots have an inconsistent settlement height")
        height, = heights
        if type(height) is not int or not 0 < height <= head["head_height"]:
            raise CoreObservationError("Invalid compact audit settlement height")
        block = g._call("getblockhash",[height])
        view = g._call("getpgnworkview",["audits",0,1,request])
        candidates = view.get("reports",[])
        if (view.get("state",{}).get("bestblockhash") != head["head_hash"] or len(candidates) != 1
                or candidates[0].get("request_id") != request or candidates[0].get("miner_script") != report.owner
                or candidates[0].get("report_root") != report.identity[::-1].hex()
                or candidates[0].get("block") != block or candidates[0].get("height") != height):
            raise CoreObservationError("Compact audit settlement belongs to a different report or branch")
        return dict(height=height,block=block)

    def inclusion(self, payload):
        required = {"head_hash","request_id"}
        if (type(payload) is not dict or not required <= payload.keys()
                or payload.keys() - required - {"retained"}
                or not all(_hash(payload[key]) for key in required)):
            raise InvalidScope("Expected an exact Gold report lookup")
        retained = payload.get("retained")
        if "retained" in payload and (
                type(retained) is not dict or retained.keys() != {"block","height","claim"}
                or not _hash(retained["block"]) or not _uint(retained["height"],1<<31) or not retained["height"]
                or type(retained["claim"]) is not str
                or not 0<len(retained["claim"])<=MAX_GOLD_CLAIM_HEX):
            raise InvalidScope("Expected a bounded retained Gold report anchor")
        if retained is not None:
            try:
                canonical_hex(retained["claim"])
            except ValueError as error:
                raise InvalidScope("Invalid retained report claim encoding") from error
        g = self.gateway
        request = payload["request_id"]
        head = g._ready_head(payload["head_hash"], "Gold report inclusion")
        early = _early_pledges(g)
        early_receipt = None
        try:
            with closing(sqlite3.connect(self.database)) as db:
                db.execute("BEGIN")
                staged_here = db.execute("""SELECT 1 FROM compact_gold_reports
                    WHERE genesis=? AND request_id=? AND parent=?""",
                    (g.genesis,request,head["head_hash"])).fetchone() is not None
                if early:
                    row = db.execute("""SELECT head,report FROM challenges
                        WHERE chain=? AND request=? AND receipt IS NOT NULL""",
                        (g.genesis, request)).fetchone()
                    if row is not None:
                        early_receipt = dict(anchor=row[0], report=row[1])
                rows = [] if early else db.execute("""SELECT b.root,b.block,b.height,b.parent,m.position,m.path,m.signature,
                                            r.count_root,r.scientific_root,r.actor_script,r.range_hex,r.round,r.plan_anchor
                                     FROM compact_gold_batch_members m JOIN compact_gold_batches b USING(genesis,parent,winner)
                                     JOIN compact_gold_reports r USING(genesis,request_id)
                                     WHERE m.genesis=? AND m.request_id=? AND b.height<=? AND b.block IS NOT NULL
                                     UNION ALL
                                     SELECT q.root,q.block,q.height,q.parent,q.position,q.path,q.signature,
                                            r.count_root,r.scientific_root,r.actor_script,r.range_hex,r.round,r.plan_anchor
                                     FROM compact_gold_quotes q JOIN compact_gold_assignments USING(genesis,request_id,proof)
                                     JOIN compact_gold_reports r USING(genesis,request_id)
                                     WHERE q.genesis=? AND q.request_id=? AND q.height<=? AND q.block IS NOT NULL
                                     ORDER BY height DESC""", (g.genesis,request,head["head_height"])*2).fetchall()
        except sqlite3.Error as error:
            raise CoreObservationError("Gold report inclusion unavailable") from error
        if rules_for(g.genesis).ticket_unique_from:
            rows = [row for row in rows if self._own_leaf(request, row[9], row[7], row[8], row[4], row[5], row[0])]
        inclusion = None
        for root,block,height,parent,position,path,signature,count,science,actor,number,round_index,anchor in rows:
            if g._call("getblockhash",[height]) != block:
                continue
            inclusion = dict(commitment=root, block=block, height=height, parent=parent, position=position,
                             path=json.loads(path), signature=signature, count_root=count, scientific_root=science,
                             owner=actor, range=str(int(number,16)), round=round_index, anchor=anchor)
            if head["head_height"] > height:
                inclusion["seed"] = g._call("getpgngoldauditseed",[height + 1,head["head_hash"]])
                inclusion["audit_centiles"] = g.gold_audit_centiles_at(head)
            settled_candidate = GoldReport(g.genesis,request,int(number,16),round_index,actor,count,science)
            settlement = self._settlement(settled_candidate,head)
            if settlement is not None:
                inclusion["settlement"] = settlement
            break
        canonical = unbound = None
        if inclusion is None or ("seed" in inclusion and g.gold_followups_at(head)):
            # Pillar (11 Dec 2026): one Gold, one block, one payment. A ticket's second Gold waits for Core to
            # confirm its audited report (settled_compact_report). That was read only when this node did not
            # hold the batch, so a node that published its own first Gold never saw it confirmed and its
            # follow-ups waited for ever (chain 093328ec). Core's own answer is read here too; when this node
            # holds the batch and Core cannot give it, the inclusion is answered as before.
            if inclusion is None:
                try:
                    canonical = self._confirmed_report(head["head_hash"], request)
                except _TicketWithoutBatch as ordinary:
                    unbound = ordinary.hint
                    # No Gold here. Keep the report unresolved and allow retained anchor recovery.
                    canonical = None
            else:
                try:
                    canonical = self._confirmed_report(head["head_hash"], request, inclusion["owner"])
                except CoreObservationError:
                    canonical = None
        recoverable = g.gold_audit_anchor_recovery_at(head)
        if inclusion is None and canonical is None and retained is not None and recoverable:
            native = g._call("getpgngoldreportanchor",
                             [head["head_hash"],retained["height"],retained["block"],retained["claim"]])
            _wire(type(native) is dict and native.get("head_hash")==head["head_hash"]
                  and native.get("genesis")==g.genesis and native.get("request_id")==request
                  and "inclusion" in native,"native Gold report anchor")
            inclusion = native["inclusion"]
            _wire(inclusion is None or (type(inclusion) is dict and inclusion.get("height")==retained["height"]
                                      and inclusion.get("block")==retained["block"]),"recovered Gold report anchor")
        g._ready_head(head["head_hash"], "Gold report inclusion")
        result = {"schema": "PGN_LIGHT_COMPACT_INCLUSION_V1", **head, "request_id": request,
                  "inclusion": inclusion, "staged_here": staged_here, "confirmed_report": canonical,
                  "audit_anchor_recovery": recoverable, "audited": request in (audited_reports(g) or ())}
        if unbound is not None and inclusion is None:
            result["unbound_ticket"] = unbound
            rules = rules_for(g.genesis)
            if rules.steady_target_from:
                header = g._call("getblockheader", [head["head_hash"]])
                result["one_payment_per_gap"] = rules.one_payment_per_gap(header.get("mediantime"))
        if early:
            result["early_receipt"] = early_receipt
        return result

    @lru_cache(maxsize=4096)
    def _confirmed_report(self, head_hash, request, owner=None):
        """Recover a terminal report from Core when this relay never handled it. owner: the report's owner, when
        this node holds its batch; only then is a ticket without a Gold read, and only that owner's."""
        g = self.gateway
        view = g._call("getpgnworkview", ["audits",0,1,request])
        if view.get("state",{}).get("bestblockhash") != head_hash:
            raise CoreObservationError("Gold report lookup changed branch")
        reports, audits = view.get("reports",[]), view.get("audits",[])
        if not audits:
            return None
        # A ticket without a Gold is audited under Core's own key of that ticket (TicketAuditSubject), its row
        # naming the ticket's request: read only as such, never another. Looked up by the request alone, it was
        # never seen audited, so its miner kept it pending and computed its audit again at every look
        # (WIZZ, 11 Dec 2026: ticket 569 audited at block 71, computed again at block 77). Core keys each owner's
        # ticket apart and this lookup carries no owner: another miner's ticket on the same range is never read
        # as this one settled for someone else (auditor note on 04f3915), it is refused as before.
        if (owner is None and len(audits) == 1 and audits[0].get("report_kind") == "ticket"):
            if len(reports) == 1 and _ordinary_ticket(view, g.genesis, request, audits[0], reports[0]):
                raise _TicketWithoutBatch(audits[0])
            raise CoreObservationError("Invalid exact Core audit projection")
        key = request
        if (owner is not None and len(audits) == 1 and audits[0].get("report_kind") == "ticket"
                and audits[0].get("ticket_request") == request and _hash(audits[0].get("request_id"))
                and audits[0].get("certified_owner") == owner
                and len(reports) == 1 and reports[0].get("miner_script") == owner):
            key = audits[0]["request_id"]
        if (len(audits) != 1 or audits[0].get("request_id") != key
                or type(audits[0].get("audited")) is not bool):
            raise CoreObservationError("Invalid exact Core audit projection")
        audit, = audits
        if not audit["audited"]:
            return None
        if (len(reports) != 1 or reports[0].get("request_id") != key
                or key != request and reports[0].get("ticket_request") != request):
            raise CoreObservationError("Confirmed audit has no matching Core report")
        report, = reports
        fields = ("block","height","commitment_block","commitment_height","report_root","miner_script")
        if not all(key in report for key in fields) or not _hash(audit.get("details_root")):
            raise CoreObservationError("Confirmed audit is missing its Gold anchors")
        confirmed = {**{key: report[key] for key in fields}, "details_root": audit["details_root"]}
        if "challenge_anchor" in report:
            if not _hash(report["challenge_anchor"]):
                raise CoreObservationError("Confirmed early audit has an invalid challenge anchor")
            confirmed["challenge_anchor"] = report["challenge_anchor"]
        return confirmed
