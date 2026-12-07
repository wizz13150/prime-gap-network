"""Persist a node's share of an authenticated lease epoch."""

from base64 import b64decode
from contextlib import closing
from hashlib import sha256
from secrets import randbelow, token_hex
import sqlite3
from struct import iter_unpack, pack, unpack
from time import time

from horizon_gold_proof import compact
from light_gateway import CoreObservationError, DECIMAL, RoundAlreadyAudited, _hash, _wire
from ticket_intent import _script, assigned_ticket_challenge
from tirage_mode import choisir, mode_tirage, noter


class _NoEpochRanges(ValueError):
    pass


class _QualifiedEpochRange(Exception):
    pass


class _PublishedEpochRange(CoreObservationError):
    """The current branch publishes or certifies this range."""


class EpochIssuance:
    def __init__(self, path, epoch, issuer, verify, *, branch_availability=False):
        self.path, self.epoch, self.issuer, self.verify = path, epoch, issuer, verify
        self.branch_availability = branch_availability
        self.width = epoch.share(issuer)
        if not self.width:
            raise ValueError("The issuer has no slots in this lease epoch")
        with closing(sqlite3.connect(path)) as db, db:
            self.initialize(db)

    @staticmethod
    def initialize(db):
        db.execute("""CREATE TABLE IF NOT EXISTS work_epoch_windows (
            epoch TEXT NOT NULL, issuer TEXT NOT NULL, next_index BLOB NOT NULL, available BLOB NOT NULL,
            PRIMARY KEY (epoch, issuer))""")
        db.execute("""CREATE TABLE IF NOT EXISTS work_epoch_leases (
            epoch TEXT NOT NULL, owner TEXT NOT NULL, client_round INTEGER NOT NULL,
            ordinal BLOB NOT NULL, proof TEXT NOT NULL, genesis TEXT, anchor TEXT, issuer TEXT,
            request_id TEXT, expires INTEGER, submitted INTEGER NOT NULL DEFAULT 0, issued_time INTEGER,
            PRIMARY KEY (epoch, owner, client_round), UNIQUE (epoch, ordinal), UNIQUE (genesis, request_id))""")
        columns = lambda: {row[1] for row in db.execute("PRAGMA table_info(work_epoch_leases)")}
        if "issued_time" not in columns():
            try:
                db.execute("ALTER TABLE work_epoch_leases ADD COLUMN issued_time INTEGER")
            except sqlite3.OperationalError:
                if "issued_time" not in columns():
                    raise
        db.execute("""CREATE TABLE IF NOT EXISTS work_epoch_verified_ranges (
            epoch TEXT NOT NULL, ordinal BLOB NOT NULL, PRIMARY KEY (epoch, ordinal))""")
        db.execute("""CREATE TABLE IF NOT EXISTS work_epoch_owned_challenges (
            epoch TEXT NOT NULL, request TEXT NOT NULL, lease_hash TEXT NOT NULL,
            head TEXT NOT NULL, challenger TEXT NOT NULL, seal TEXT, pledge TEXT,
            report TEXT, nonce TEXT, replica TEXT,
            PRIMARY KEY (epoch,request,lease_hash), CHECK ((seal IS NULL) = (pledge IS NULL)))""")

    def _owned_offer_key(self, db, request, proof, now, *, unsubmitted=False, allow_expired=False):
        epoch = self.epoch
        lease = db.execute("""SELECT submitted,expires FROM work_epoch_leases
            WHERE epoch=? AND genesis=? AND anchor=? AND owner=? AND issuer=?
            AND request_id=? AND proof=?""",
            (epoch.identity, epoch.genesis, epoch.anchor, self.issuer, self.issuer, request, proof)).fetchone()
        if lease is None or (unsubmitted and lease[0]) or (not allow_expired and lease[1] <= now):
            raise ValueError("The exact local Work lease is no longer available")
        return epoch.identity, request, sha256(bytes.fromhex(proof)).hexdigest()

    @staticmethod
    def _read_owned_offer(db, key):
        return db.execute("""SELECT head,challenger,seal,pledge FROM work_epoch_owned_challenges
                             WHERE (epoch,request,lease_hash)=(?,?,?)""", key).fetchone()

    def owned_offer(self, request, proof, now, *, db=None):
        if db is not None:
            return self._read_owned_offer(db, self._owned_offer_key(db, request, proof, now))
        with closing(sqlite3.connect(self.path, timeout=0.15)) as db:
            return self.owned_offer(request, proof, now, db=db)

    def bind_owned_offer(self, request, proof, head, challenger, now):
        with closing(sqlite3.connect(self.path, timeout=0.15)) as db, db:
            db.execute("BEGIN IMMEDIATE")
            key = self._owned_offer_key(db, request, proof, now, unsubmitted=True)
            db.execute("""INSERT OR IGNORE INTO work_epoch_owned_challenges
                          (epoch,request,lease_hash,head,challenger) VALUES (?,?,?,?,?)""",
                       (*key, head, challenger))
            return self._read_owned_offer(db, key)

    def retain_owned_offer(self, request, proof, head, challenger, seal, pledge, now):
        with closing(sqlite3.connect(self.path, timeout=0.15)) as db, db:
            db.execute("BEGIN IMMEDIATE")
            key = self._owned_offer_key(db, request, proof, now, unsubmitted=True)
            db.execute("""UPDATE work_epoch_owned_challenges SET seal=?,pledge=?
                          WHERE (epoch,request,lease_hash)=(?,?,?) AND head=? AND challenger=? AND seal IS NULL""",
                       (seal, pledge, *key, head, challenger))
            if self._read_owned_offer(db, key) != (head, challenger, seal, pledge):
                raise ValueError("The retained audit challenge differs from the signed offer")

    @staticmethod
    def _read_owned_replica(db, key):
        return db.execute("""SELECT head,challenger,seal,pledge,report,nonce,replica
            FROM work_epoch_owned_challenges WHERE (epoch,request,lease_hash)=(?,?,?)""", key).fetchone()

    def owned_replica(self, request, proof, now):
        with closing(sqlite3.connect(self.path, timeout=0.15)) as db:
            replica = self._read_owned_replica(db, self._owned_offer_key(db, request, proof, now, allow_expired=True))
            return replica if replica is not None and replica[4] is not None else None

    def retain_owned_replica(self, db, request, proof, now, offer, report, nonce, replica):
        key = self._owned_offer_key(db, request, proof, now)
        if self._read_owned_offer(db, key) != offer:
            raise ValueError("The signed audit offer changed before the report was replicated")
        db.execute("""UPDATE work_epoch_owned_challenges SET report=?,nonce=?,replica=?
            WHERE (epoch,request,lease_hash)=(?,?,?) AND report IS NULL""", (report, nonce, replica, *key))
        if self._read_owned_replica(db, key) != (*offer, report, nonce, replica):
            raise ValueError("The local Work lease already contains a different audit replica")

    @staticmethod
    def _never_reissued(db):
        """SQL kept out of every reissue: an expired lease (alias t) whose request id is already known.

        The request id hashes only (genesis, anchor, range), and a chain rebuilt on the same genesis keeps
        the same lease epoch, so the same range gives the same id again. On 7 December WIZZ reissued
        be2b01bc..., reported at 09:42 and published before the rebuild: its old publication and batch
        records stayed under that id and the new report was never published. An id that reached a Gold
        publication or batch, on any branch, or still has a stored report, stays retired. A ticket given
        back at its hour without any of these (report without audit, no report) still goes back to the pool.
        """
        tables = {row[0] for row in db.execute("SELECT name FROM sqlite_master WHERE type='table'")}
        known = []
        for table in ("genesis_gold_publications", "compact_gold_batch_members", "compact_gold_reports"):
            if table in tables:
                known.append(f"SELECT 1 FROM {table} k WHERE k.genesis=t.genesis AND k.request_id=t.request_id")
        return "".join(f"\n                    AND NOT EXISTS ({query})" for query in known)

    def _draw(self, db, head_blocked=()):
        epoch = self.epoch
        key = epoch.identity, self.issuer
        shard, stride = epoch.issuers.index(self.issuer), len(epoch.issuers)
        previous = db.execute("""SELECT next_index, available FROM work_epoch_windows
                                 WHERE (epoch, issuer) = (?, ?)""", key).fetchone()
        first_index = max(0, (epoch.allocation_start - shard + stride - 1) // stride)
        next_index = unpack("<Q", previous[0])[0] if previous else first_index
        available = [value for value, in iter_unpack("<Q", previous[1])] if previous else []
        if (next_index < first_index or len(available) > self.width or len(set(available)) != len(available)
                or any(not epoch.owns(self.issuer, epoch.original_ordinal(value)) or value // stride >= next_index
                       for value in available)):
            raise ValueError("The retained window differs from the active lease epoch")

        def refill():
            nonlocal next_index
            while len(available) < self.width:
                candidate = shard + next_index * stride
                if candidate >= epoch.allocation_limit:
                    return
                next_index += 1
                if epoch.owns(self.issuer, epoch.original_ordinal(candidate)):
                    available.append(candidate)

        refill()
        if not available:
            raise _NoEpochRanges("This lease epoch has no remaining ranges for the issuer")
        if head_blocked:
            eligible = [i for i, value in enumerate(available)
                        if epoch.original_ordinal(value) not in head_blocked]
            if not eligible:
                raise _PublishedEpochRange("All available Work ranges are occupied on the requested head")
            position = eligible[randbelow(len(eligible))]
        else:
            position = randbelow(len(available))
        ordinal = available.pop(position)
        refill()
        encoded = b"".join(pack("<Q", value) for value in available)
        db.execute("""INSERT INTO work_epoch_windows VALUES (?, ?, ?, ?)
                      ON CONFLICT (epoch, issuer) DO UPDATE
                      SET next_index=excluded.next_index, available=excluded.available""",
                   (*key, pack("<Q", next_index), encoded))
        return epoch.original_ordinal(ordinal)

    def issue(self, owner, client_round, head, signature, sign_lease, *, record=None, reuse_at=None):
        self._verify_request(owner, client_round, head, signature)
        return self._reserve(owner, client_round, sign_lease, record=record, reuse_at=reuse_at)

    def _verify_request(self, owner, client_round, head, signature):
        chosen, challenge = self.epoch.assignment(owner, client_round, head)
        if chosen != self.issuer:
            raise ValueError("The work request belongs to a different issuer")
        if not self.verify(owner, signature, challenge):
            raise ValueError("The work request is not signed for this lease epoch")

    def _reserve(self, owner, client_round, sign_lease, *, record, reuse_at, guard=None, active=None):
        epoch = self.epoch
        key = epoch.identity, owner, client_round
        with closing(sqlite3.connect(self.path, timeout=15)) as db, db:
            db.execute("BEGIN IMMEDIATE")
            if guard is not None:
                guard()
            if active is not None:
                active.require_head()
            db.execute("""CREATE TABLE IF NOT EXISTS work_retired_client_rounds (
                epoch TEXT NOT NULL, owner TEXT NOT NULL, client_round INTEGER NOT NULL,
                PRIMARY KEY (epoch, owner, client_round))""")
            if db.execute("SELECT 1 FROM work_retired_client_rounds WHERE (epoch,owner,client_round)=(?,?,?)", key).fetchone():
                raise _NoEpochRanges("work_route_retired")
            previous = db.execute("""SELECT t.ordinal, t.proof, EXISTS (SELECT 1 FROM work_epoch_verified_ranges v
                                     WHERE v.epoch=t.epoch AND v.ordinal=t.ordinal) FROM work_epoch_leases t
                                     WHERE (t.epoch, t.owner, t.client_round) = (?, ?, ?)""", key).fetchone()
            if previous is not None and previous[2]:
                raise RoundAlreadyAudited()
            if active is not None and previous is not None and active.retry_is_live(db, previous[1], owner):
                return unpack("<Q", previous[0])[0], previous[1]
            window = active.window(db) if active is not None else None
            expired = None
            scanned = ()
            blocked_expired = False
            pooled = previous is None and window is not None and reuse_at is not None
            tirage = None
            retired_ids = self._never_reissued(db)
            if pooled:
                # Returned ranges and never issued ranges share one equal draw over the active window.
                leased = {unpack("<Q", row[0])[0] for row in db.execute(
                    "SELECT ordinal FROM work_epoch_leases WHERE epoch=?", (epoch.identity,))}
                pool = {ordinal: None for ordinal in window if ordinal not in leased}
                for row in db.execute(f"""SELECT t.ordinal,t.request_id,t.proof,t.owner,t.expires FROM work_epoch_leases t
                    WHERE t.epoch=? AND t.issuer=? AND t.expires<=? AND t.submitted=0
                    AND NOT EXISTS (SELECT 1 FROM work_epoch_verified_ranges v
                                    WHERE v.epoch=t.epoch AND v.ordinal=t.ordinal)
                    AND NOT EXISTS (SELECT 1 FROM challenges c WHERE c.chain=t.genesis AND c.request=t.request_id
                                    AND c.owner=t.owner AND c.report IS NOT NULL){retired_ids}""",
                        (epoch.identity, self.issuer, reuse_at)).fetchall():
                    ordinal = unpack("<Q", row[0])[0]
                    if ordinal in window and active.deadline(row[2]) <= reuse_at:
                        pool[ordinal] = row
                proof = None
                mode = mode_tirage(self.path)
                while pool:
                    candidats = list(pool)
                    ordinal = choisir(candidats, window, mode, randbelow)
                    drawn = pool.pop(ordinal)
                    try:
                        proof = sign_lease(ordinal, window[ordinal])
                    except _PublishedEpochRange:
                        blocked_expired = blocked_expired or drawn is not None
                    except _QualifiedEpochRange:
                        if drawn is not None:
                            # Core proved this exact physical range at the epoch checkpoint.
                            # Keep the original receipt and stop offering its completed range.
                            db.execute("INSERT INTO work_epoch_verified_ranges (epoch,ordinal) VALUES (?,?)",
                                       (epoch.identity, drawn[0]))
                    else:
                        expired = drawn
                        tirage = mode, candidats
                        break
            while reuse_at is not None and not pooled:
                scope = (*key, self.issuer, reuse_at) if previous is not None else (epoch.identity, self.issuer, reuse_at)
                previous_key = " AND (t.owner,t.client_round)=(?,?)" if previous is not None else ""
                after = " AND (t.expires,t.ordinal)>(?,?)" if scanned else ""
                expired = db.execute(f"""SELECT t.ordinal,t.request_id,t.proof,t.owner,t.expires FROM work_epoch_leases t
                    WHERE t.epoch=?{previous_key} AND t.issuer=? AND t.expires<=? AND t.submitted=0
                    AND NOT EXISTS (SELECT 1 FROM work_epoch_verified_ranges v
                                    WHERE v.epoch=t.epoch AND v.ordinal=t.ordinal)
                    AND NOT EXISTS (SELECT 1 FROM challenges c WHERE c.chain=t.genesis AND c.request=t.request_id
                                    AND c.owner=t.owner AND c.report IS NOT NULL){retired_ids}{after}
                    ORDER BY expires,ordinal LIMIT 1""", (*scope, *scanned)).fetchone()
                if expired is None:
                    break
                encoded, _, old_proof, _, expires = expired
                ordinal = unpack("<Q", encoded)[0]
                scanned = (expires, encoded)
                if window is not None and (ordinal not in window or active.deadline(old_proof) > reuse_at):
                    if previous is not None:
                        raise _NoEpochRanges("The expired Work reservation is outside the active window")
                    continue
                try:
                    proof = sign_lease(ordinal) if window is None else sign_lease(ordinal, window[ordinal])
                except _PublishedEpochRange:
                    if previous is not None:
                        raise
                    blocked_expired = True
                except _QualifiedEpochRange:
                    # Core proved this exact physical range at the epoch checkpoint.
                    # Keep the original receipt and stop offering its completed range.
                    db.execute("INSERT INTO work_epoch_verified_ranges (epoch,ordinal) VALUES (?,?)",
                               (epoch.identity, encoded))
                    if previous is not None:
                        db.commit()
                        raise RoundAlreadyAudited() from None
                else:
                    break
            if previous is not None and expired is None:
                if active is not None:
                    raise _NoEpochRanges("The historical Work lease cannot be assigned on this head")
                return unpack("<Q", previous[0])[0], previous[1]
            if expired is not None:
                encoded, request, prior_proof, prior_owner, _ = expired
                ordinal = unpack("<Q", encoded)[0]
                owned_key = epoch.identity, request, sha256(bytes.fromhex(prior_proof)).hexdigest()
                owned_offer = self._read_owned_offer(db, owned_key)
                if owned_offer is not None:
                    db.execute("""DELETE FROM challenges WHERE chain=? AND request=? AND owner=?
                                  AND head=? AND challenger=? AND report IS NULL""",
                               (epoch.genesis, request, prior_owner, *owned_offer[:2]))
                db.execute("DELETE FROM work_epoch_owned_challenges WHERE (epoch,request,lease_hash)=(?,?,?)",
                           owned_key)
                db.execute("DELETE FROM work_epoch_leases WHERE (epoch,ordinal)=(?,?)", (epoch.identity, encoded))
                db.execute("""DELETE FROM challenges WHERE chain=? AND request=? AND owner=?
                              AND challenger=? AND report IS NULL""", (epoch.genesis, request, prior_owner, self.issuer))
            elif not pooled or proof is None:
                head_blocked = set()
                if pooled:
                    head_blocked.update(window)
                elif window is not None:
                    if window:
                        args = tuple(pack("<Q", ordinal) for ordinal in window)
                        marks = ",".join("?" for _ in args)
                        rows = db.execute(f"""SELECT ordinal FROM work_epoch_leases WHERE epoch=?
                                              AND ordinal IN ({marks})""", (epoch.identity, *args))
                        head_blocked.update(unpack("<Q", row[0])[0] for row in rows)
                while True:
                    db.execute("SAVEPOINT work_epoch_draw")
                    try:
                        if window is None:
                            ordinal = self._draw(db, head_blocked)
                        else:
                            eligible = [candidate for candidate in window if candidate not in head_blocked]
                            if not eligible:
                                # Operator lever for draining an issuer (route retirement, see
                                # tools/horizon-work-recovery/route-retirement.py). Set on that issuer only:
                                #   PGN_WORK_DRAINED_ISSUER = its own issuer script
                                #   PGN_WORK_DRAINED_HEAD   = the exact head on which it has nothing left to give
                                # A new round from another miner that finds no range on that head is then retired
                                # for good (work_retired_client_rounds) instead of asking again forever.
                                # Unset, or on any other head, nothing changes.
                                from os import environ
                                if (previous is None and owner != self.issuer
                                        and self.issuer == environ.get("PGN_WORK_DRAINED_ISSUER")
                                        and active.scope.head == environ.get("PGN_WORK_DRAINED_HEAD")):
                                    db.execute("INSERT INTO work_retired_client_rounds VALUES (?,?,?)", key)
                                    raise _NoEpochRanges("work_route_retired")
                                raise _NoEpochRanges("No issuer-owned range is available in the active Work window")
                            ordinal = eligible[randbelow(len(eligible))]
                    except (_NoEpochRanges, _PublishedEpochRange):
                        db.execute("RELEASE work_epoch_draw")
                        db.commit()
                        if blocked_expired and not head_blocked:
                            raise _PublishedEpochRange("All expired Work ranges are occupied on the requested head") from None
                        raise
                    try:
                        proof = sign_lease(ordinal) if window is None else sign_lease(ordinal, window[ordinal])
                    except _PublishedEpochRange:
                        # The proof is branch-specific. Keep the ordinal in the same window and
                        # exclude it only from this transaction's draw at the authenticated head.
                        db.execute("ROLLBACK TO work_epoch_draw")
                        head_blocked.add(ordinal)
                    except _QualifiedEpochRange:
                        if window is not None:
                            head_blocked.add(ordinal)
                    else:
                        db.execute("RELEASE work_epoch_draw")
                        break
                    db.execute("RELEASE work_epoch_draw")
            if not isinstance(proof, str) or not proof:
                raise ValueError("The native issuer returned no lease proof")
            db.execute("""INSERT INTO work_epoch_leases (epoch,owner,client_round,ordinal,proof,issued_time)
                          VALUES (?, ?, ?, ?, ?, ?)""",
                       (*key, pack("<Q", ordinal), proof, int(time())))
            if record is not None:
                record(db, key)
            if expired is not None:
                db.execute("""UPDATE expired_gold_reports SET replacement_proof=?
                              WHERE genesis=? AND request_id=? AND lease_proof=?""",
                           (proof, epoch.genesis, request, prior_proof))
            draw_note = (*tirage, window, ordinal, owner) if tirage is not None else None
            result = ordinal, proof
        # The draw journal is written only once the transaction is committed, so a draw
        # that was rolled back never reaches the measurements of the draw experiment.
        if draw_note is not None:
            noter(self.path, *draw_note)
        return result

    def issue_native(self, core, head, owner, client_round, authorization, deadline, sign, *, reuse_at=None, active=None):
        """Quote and verify through the same active Core before committing the signed lease."""
        self._verify_request(owner, client_round, head, authorization)
        return self._issue_native(core, head, owner, client_round, deadline, sign, reuse_at=reuse_at, active=active)

    def issue_owned_native(self, authority, head, client_round, deadline, *, reuse_at=None, active=None):
        """Reserve locally through the Full Node's already bound Work authority."""
        owner = authority.script
        if (owner != self.issuer or authority.chain != self.epoch.genesis or not _hash(head)
                or type(client_round) is not int or not 0 <= client_round < 1 << 32):
            raise ValueError("The reservation differs from the local Full Node identity")
        core = authority.rpc.call

        def verify_active_scope():
            if core("getbestblockhash", []) != head:
                raise ValueError("The local Work head changed before reservation")
            self.epoch.require_current(core("getpgngoldticketplan", [head]), head)

        return self._issue_native(core, head, owner, client_round, deadline, authority.sign,
                                  reuse_at=reuse_at, guard=verify_active_scope, active=active)

    def _issue_native(self, core, head, owner, client_round, deadline, sign, *, reuse_at, guard=None, active=None):
        epoch = self.epoch
        request = None
        grant = None
        if active is not None:
            _wire(active.scope.head == head and active.epoch == epoch and active.authority.script == self.issuer
                  and reuse_at == active.scope.mtp and deadline > reuse_at, "active Work scope and median clock")
            active.require_head()

        def signed_ticket(ordinal, expected_range=None):
            nonlocal request, grant
            _, round_index = epoch.locator(self.issuer, ordinal)
            scope = dict(anchor=epoch.anchor, plan_witness="", round=round_index, expected_head=head)
            availability = self.branch_availability and epoch.end_range_68 is not None
            terms = dict(scope, actor=self.issuer, lease_ordinal=ordinal)
            if availability:
                terms["branch_availability"] = True
            quoted = core("pgnpreviewticketlane", terms)
            _wire(type(quoted) is dict and quoted.get("verified_head") == head
                  and quoted.get("anchor") == epoch.anchor and _hash(quoted.get("request_id"))
                  and isinstance(quoted.get("range"), str) and DECIMAL.fullmatch(quoted["range"]),
                  "native Work epoch quote")
            _wire(not availability or quoted.get("branch_availability") is True, "branch availability acknowledgement")
            late = "late_qualified_block" in quoted
            if late:
                _wire(availability and _hash(quoted["late_qualified_block"]) and "qualified_ordinal" not in quoted,
                      "late qualified Work range block")
            published = "published_gold_block" in quoted
            if published:
                _wire(_hash(quoted["published_gold_block"]), "published Work range block")
            if "qualified_ordinal" in quoted:
                _wire(epoch.end_range_68 is not None and type(quoted["qualified_ordinal"]) is int
                      and quoted["qualified_ordinal"] == ordinal, "qualified Work epoch quote")
                raise _QualifiedEpochRange
            if published or late:
                raise _PublishedEpochRange("The Work range is published or qualified on the requested head")
            if active is not None:
                _wire(quoted["range"] == expected_range, "active Work range matches the native page")
                active.require_head()
            generation = token_hex(16)
            message = assigned_ticket_challenge(epoch.genesis, epoch.identity, quoted["request_id"],
                                                int(quoted["range"]), owner, self.issuer, generation, deadline)
            signature = b64decode(sign(self.issuer, message), validate=True)
            wire = (pack("<Q", deadline) + _script(self.issuer) + bytes.fromhex(generation)
                    + compact(len(signature)) + signature + bytes.fromhex(epoch.identity)[::-1] + pack("<Q", ordinal))
            verified = core("pgnpreviewticketlane", dict(scope, actor=owner, assigned_ticket=wire.hex()))
            identity = ("verified_head", "anchor", "request_id", "range")
            _wire(type(verified) is dict and all(verified.get(key) == quoted[key] for key in identity),
                  "native Work epoch proof")
            request = verified["request_id"]
            if active is not None:
                grant = active.stamp(ordinal, expected_range, owner, wire.hex())
            return wire.hex()

        def retain_native_terms(db, key):
            db.execute("""UPDATE work_epoch_leases SET genesis=?,anchor=?,issuer=?,request_id=?,expires=?
                          WHERE (epoch,owner,client_round)=(?,?,?)""",
                       (epoch.genesis, epoch.anchor, self.issuer, request, deadline, *key))
            if active is not None:
                active.retain(db, grant)

        ordinal, proof = self._reserve(owner, client_round, signed_ticket, record=retain_native_terms,
                                       reuse_at=reuse_at, guard=guard, active=active)
        return ordinal // epoch.logical_lanes, proof
