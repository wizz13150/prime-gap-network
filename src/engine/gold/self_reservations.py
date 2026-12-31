"""Issuer-free Gold tickets: each full node signs its own reservation (plan 81, step 3).

Rules (plan-81/ETAPE3-SANS-EMETTEUR.md, section 2):
1. The owner signs the existing ticket assignment message, anchored at the genesis
   self-reservation identity. Core checks only that signature and the range window.
2. The end is E = issue + reserved_seconds, one hour then two (Alex, 23 Dec 2026), signed in the piece. Nothing moves it:
   not a Gold, not a block, not a fork. A second piece for the same range and owner
   before E is refused.
3. Pool = the 500 lowest free ranges of the chain window, minus the live reservations
   of others. See draw() for the selection rule.
4. Two live reservations on one range: the earlier deadline wins, then the smaller
   digest. Every node computes the same winner whatever the arrival order.
5. One live reservation per worker of an owner (lot 144, voie B, Alex 19 Dec 2026): the worker is the low six
   bits of the first byte of the signed generation, counted only for pieces issued at or after the genesis'
   WORKER_TICKETS_FROM time (before it, every piece is worker 0: one per owner, as before). Still per owner:
   no second piece for the same range before E, the retained hours, and no two workers on one range.
   A received piece issued more than SKEW seconds before its reception cannot displace a reservation
   this node knew in time, or for more than SKEW seconds (no backdating). Two that reach it late and
   together, as at a node that just joined, are ranked by rule 4: their order of arrival proves nothing.
   From FOUR_CARDS_FROM on (Robert and Alex, 23 Dec 2026) a piece names one of four places (its number, whose
   ticket is computed, and the one AHEAD_WORKERS above, the next one): four GPUs for one identity, all its
   computers together. A piece of another place is refused, without a fault of the relay that carried it.
6. Every active staged report spends its range here for every owner (one request id per
   range). On report-audited chains, settlement retires an expired, unplaced report
   before a new draw. Its old signed hour never becomes a new reservation.
7. Door, node-local (9 Dec 2026): a full node that serves Light Miners keeps the reservations they
   sign and deposit (serve). The door never signs for them. It is stricter than the relay between
   neighbours: no piece issued more than SKEW seconds ago, never a range another owner holds here
   (first kept), and at most a fixed number of live reservations of owners without proven work.
"""

from base64 import b64decode, b64encode
from binascii import Error as Base64Error
from contextlib import closing, contextmanager
from dataclasses import dataclass
from hashlib import sha256
import json
import re
from secrets import SystemRandom, token_hex
import sqlite3
import struct
from threading import local
from time import monotonic, time
from weakref import WeakSet

from gold_chain_rules import ONE_HOUR, reserved_seconds, reserved_seconds_until, rules_for
from gold_ticket_plan import read_compact
from horizon_gold_proof import compact
from ticket_intent import _id, _script, _tagged_hash, assigned_ticket_challenge, scoped_audit_challenge

HOUR = ONE_HOUR  # the shortest reservation; how long one lasts: reserved_seconds
SKEW = 120
POOL = 500  # Robert and Alex, 23 Dec 2026 (100 before)
# Draws among the POOL, the oldest ticket kept (Robert and Alex, 31 Dec 2026). With two of 500 the oldest free ticket
# fell about 1700 behind the newest; with five, about 760, under Robert's limit of 1250 for 99.7 % of the time (900,000 draws). The
# same ticket drawn by two miners in the same second: 0.56 %, twice what two of 500 gave (0.27 %), under half of the pool
# of 100 (1.33 %). The second one stops within seconds (SelfReservations.lost).
OLDEST_OF = 5
STALE = "stale"
KEPT = "kept"  # internal verdict of _judge_end_known: the very end is already kept here
# The "local" column: how a stored piece reached this node.
RECEIVED, OWN, SERVED, SERVED_PROVEN = 0, 1, 2, 3
# Door refusals (serve): each is a word the Light Miner can act on.
FORGED, EXPIRED, BACKDATED, AHEAD, TAKEN, HELD, FULL, FIFTH = (
    "forged", "expired", "backdated", "ahead", "taken", "held", "full", "fifth-card")

_HASH = re.compile(r"[0-9a-f]{64}\Z")
# Voie B: the signed issue time (SelfReservation.issued) from which a piece's worker number counts, per genesis.
# Judged on the piece itself, identical at every node (not a tip height nor a median time: Fable design review).
# Absent: never (every piece is worker 0). Set by the delivery that activates the rule, after a public update.
WORKER_TICKETS_FROM = {"551f12d3bf09cd5a48522b80be1846b2df42713422ef93602ceaf86aaa7437bd": 1797868800}  # 21 Dec 2026 16:00 UTC
WORKERS = 64  # worker numbers 0..63: the low six bits of the first generation byte (a total function)
# A card holds its next ticket while it computes the present one, each under a worker number of its own: its number and
# this many above.
AHEAD_WORKERS = WORKERS // 2
# The four GPUs of an identity: the signed issue time from which a piece must name a place below CARD_PLACES. Same time
# as FourCardsFrom551f12d3 (Core gold_chain_rules.h) and fourCardsActivations (horizon_card_workers.h). 0: not yet.
CARD_PLACES = 4
FOUR_CARDS_FROM = {"551f12d3bf09cd5a48522b80be1846b2df42713422ef93602ceaf86aaa7437bd": 1798110000}


def four_cards(genesis, issued):
    """Whether what is signed at this second must name one of the identity's four places."""
    return 0 < FOUR_CARDS_FROM.get(genesis, 0) <= issued


def worker_of(genesis, generation, issued):
    """The worker a piece counts for: 0 before the rule, else the low six bits of its first generation byte."""
    start = WORKER_TICKETS_FROM.get(genesis, 0)
    return int(generation[:2], 16) & (WORKERS - 1) if start and issued >= start else 0


def workers_active(genesis, now):
    """Whether a card above 0 may take its own ticket: only once the rule's signed issue time is reached. Before,
    every piece counts as worker 0, so a second card's piece would replace the attached card's ticket
    (Fable audit of voie B, finding 1)."""
    start = WORKER_TICKETS_FROM.get(genesis, 0)
    return bool(start) and now >= start


def worker_generation(worker):
    """A fresh signed generation naming this worker: random high bits in the first byte, 15 random bytes."""
    if type(worker) is not int or not 0 <= worker < WORKERS:
        raise ValueError("Invalid worker number")
    while True:
        generation = f"{worker | (SystemRandom().randrange(4) << 6):02x}" + token_hex(15)
        if generation != "0" * 32:
            return generation
_GENERATION = re.compile(r"[0-9a-f]{32}\Z")
_SCRIPT = re.compile(r"(?:[0-9a-f]{2}){1,10000}\Z")


def _begin_admission(db, before_write):
    """Never use a branch check from before a wait for another writer."""
    if before_write is None:
        db.execute("BEGIN IMMEDIATE")
        return
    budget = db.execute("PRAGMA busy_timeout").fetchone()[0]
    until = monotonic() + budget / 1000
    while True:
        before_write()  # May call Core. No SQLite transaction here.
        db.execute("PRAGMA busy_timeout=0")
        try:
            db.execute("BEGIN IMMEDIATE")
        except sqlite3.OperationalError as error:
            left = int((until - monotonic()) * 1000)
            if getattr(error, "sqlite_errorcode", 0) & 255 != sqlite3.SQLITE_BUSY or left <= 0:
                raise
            # Use SQLite's own wait within the original timeout. Relinquish
            # this turn without reading or writing and re-observe the branch.
            db.execute(f"PRAGMA busy_timeout={left}")
            db.execute("BEGIN IMMEDIATE")
            db.rollback()
        else:
            db.execute(f"PRAGMA busy_timeout={budget}")
            return


def self_reservation_identity(genesis):
    """Bound to the genesis only: valid on every branch, never on another chain."""
    return _tagged_hash("PGN/GOLD/SELF-RESERVATION/1", _id(genesis))


def lane_request(genesis, anchor, range_number):
    """Core VerifiedTicketLanes::RequestIdentity: the request id of a range under a plan anchor."""
    return _tagged_hash("PGN/TICKET-LANE-REQUEST/1", _id(genesis) + _id(anchor) + struct.pack("<Q", range_number))


def native_ticket_id(request):
    """The native files use the wire byte order of the derived ticket ID."""
    return _id(_tagged_hash("PGN/TICKET-LANE-TICKET/1", _id(request))).hex()


def reservation_challenge(genesis, request, range_number, owner, generation, deadline):
    return assigned_ticket_challenge(genesis, self_reservation_identity(genesis), request, range_number,
                                     owner, owner, generation, deadline)


@dataclass(frozen=True)
class SelfReservation:
    genesis: str
    owner: str
    range: int
    request: str
    deadline: int
    generation: str
    signature: str

    def __post_init__(self):
        if (not isinstance(self.genesis, str) or not _HASH.fullmatch(self.genesis)
                or not isinstance(self.request, str) or not _HASH.fullmatch(self.request)
                or not isinstance(self.owner, str) or not _SCRIPT.fullmatch(self.owner)
                or type(self.range) is not int or not 0 <= self.range < 1 << 64
                or type(self.deadline) is not int or not HOUR < self.deadline < 1 << 63
                or not isinstance(self.generation, str) or not _GENERATION.fullmatch(self.generation)
                or self.generation == "0" * 32
                or not isinstance(self.signature, str) or not 0 < len(self.signature) <= 4096):
            raise ValueError("Malformed self reservation")

    @property
    def issued(self):
        return self.deadline - reserved_seconds_until(self.genesis, self.deadline)

    @property
    def worker(self):
        return worker_of(self.genesis, self.generation, self.issued)

    @property
    def slot(self):
        """Who holds one live reservation: the owner and its worker (voie B)."""
        return self.owner, self.worker

    @property
    def fifth_card(self):
        """Signed under the rule of the four GPUs, for none of the four places. Core refuses it too."""
        return (int(self.generation[:2], 16) % AHEAD_WORKERS >= CARD_PLACES
                and four_cards(self.genesis, self.issued))

    def challenge(self):
        return reservation_challenge(self.genesis, self.request, self.range, self.owner,
                                     self.generation, self.deadline)

    def digest(self):
        return sha256(b"PGN/GOLD/SELF-RESERVATION-RANK/1\0" + self.challenge().encode("ascii")).hexdigest()

    def rank(self):
        return self.deadline, self.digest()

    def ticket_hex(self):
        return native_ticket_id(self.request)

    def lease_wire(self):
        """The assigned_ticket Core reads (ReadGoldClaimLease): the owner is its own issuer, the epoch
        reference is the genesis self-reservation identity and the ordinal is the range."""
        try:
            signature = b64decode(self.signature, validate=True)
        except (Base64Error, ValueError) as error:
            raise ValueError("The reservation signature is not a native signature") from error
        return (struct.pack("<Q", self.deadline) + _script(self.owner) + bytes.fromhex(self.generation)
                + compact(len(signature)) + signature + _id(self_reservation_identity(self.genesis))
                + struct.pack("<Q", self.range)).hex()

    @classmethod
    def from_lease(cls, genesis, request, number, owner, proof):
        """Decode only this owner's canonical self-reservation, including epoch and ordinal."""
        raw = bytes.fromhex(proof)
        pos = 8 + len(_script(owner))
        size, start = read_compact(raw, pos + 16)
        piece = cls(genesis, owner, number, request, int.from_bytes(raw[:8], "little"),
                    raw[pos:pos + 16].hex(), b64encode(raw[start:start + size]).decode("ascii"))
        if piece.lease_wire() != proof:
            raise ValueError("Not a canonical self reservation for this range")
        return piece

    def wire(self):
        return dict(genesis=self.genesis, owner=self.owner, range=str(self.range), request=self.request,
                    deadline=self.deadline, generation=self.generation, signature=self.signature)

    @classmethod
    def from_wire(cls, payload):
        if type(payload) is not dict or set(payload) != {"genesis", "owner", "range", "request", "deadline",
                                                         "generation", "signature"}:
            raise ValueError("Malformed self reservation")
        if not isinstance(payload["range"], str) or not payload["range"].isdigit() or len(payload["range"]) > 20:
            raise ValueError("Malformed self reservation range")
        return cls(payload["genesis"], payload["owner"], int(payload["range"]), payload["request"],
                   payload["deadline"], payload["generation"], payload["signature"])


def lease_end_challenge(lease, report):
    """The owner's statement that this exact lease is over, its report staged: what it signs (lease end).

    Why (bench zero-doublon10, 20 Dec 2026; Astra's amendment): on a report-audited chain a report is only valid on
    the head it was signed on. A block that came before it reached the neighbours left them holding the owner's
    finished lease, so they refused or held its next ticket. A report's signature does not name the lease it closes
    (a later lease of the same owner and range has the same request), so the end is a separate statement over the
    exact signed lease (its digest) and the report's identity, on its own domain, inside the Work envelope every
    signer accepts (scoped_audit_challenge: the native signer signs nothing else, Astra). Nothing of consensus changes."""
    if type(lease) is not SelfReservation or not isinstance(report, str) or not _HASH.fullmatch(report):
        raise ValueError("Expected a signed lease and a report identity")
    identity = _tagged_hash("PGN/GOLD/SELF-RESERVATION-END/1", bytes.fromhex(lease.digest()) + _id(report))
    return scoped_audit_challenge(lease.genesis, identity, lease.request, lease.owner)


@dataclass(frozen=True)
class LeaseEnd:
    """A signed end of one exact lease (lease_end_challenge). It frees its owner's worker at every node that holds
    that very lease as the winner of its range, until the lease's own hour E: never another lease."""
    lease: SelfReservation
    report: str
    signature: str

    def __post_init__(self):
        if (type(self.lease) is not SelfReservation or not isinstance(self.report, str)
                or not _HASH.fullmatch(self.report) or not isinstance(self.signature, str)
                or not 0 < len(self.signature) <= 4096):
            raise ValueError("Malformed lease end")

    def challenge(self):
        return lease_end_challenge(self.lease, self.report)

    def wire(self):
        return dict(lease=self.lease.wire(), report=self.report, signature=self.signature)

    @classmethod
    def from_wire(cls, payload, genesis):
        if type(payload) is not dict or set(payload) != {"lease", "report", "signature"}:
            raise ValueError("Malformed lease end")
        lease = SelfReservation.from_wire(payload["lease"])
        if lease.genesis != genesis:
            raise ValueError("A lease end of another chain")
        return cls(lease, payload["report"], payload["signature"])


class PoolShort(Exception):
    """A new ticket would be drawn among fewer ranges than the caller asked for: read the chain further up."""


class PlaceHeld(Exception):
    """Another computer of this identity mines on the place asked for. mine: this node has a live ticket there too, so
    its card finishes it before it takes another place."""

    def __init__(self, mine):
        super().__init__("Another computer of this identity mines on this place")
        self.mine = mine


_DRAW_TAKEN = object()


_KEPT = local()  # .open: this thread's connections, {(path, timeout): _Reader}, while it runs under kept_reads()


class _Reader:
    """One connection that only reads. A cursor still alive when its reading ends is closed with it: left half read, it
    would hold the snapshot of its first row, and every later turn of the thread would read that old state."""

    def __init__(self, path, timeout):
        self.db, self.cursors = sqlite3.connect(path, timeout=timeout), WeakSet()

    def execute(self, *query):
        cursor = self.db.execute(*query)
        self.cursors.add(cursor)
        return cursor

    def rest(self):
        """Between two readings. False: something was begun here, this connection is not kept."""
        for cursor in list(self.cursors):
            cursor.close()
        return not self.db.in_transaction

    def close(self):
        self.db.close()


@contextmanager
def kept_reads():
    """Around the life of a thread that reads the node's database every second or two: reading() keeps its connections.
    A new connection reads and parses the whole schema (about 60 tables, 5 ms each time) before its first row: the
    sweep of the relay opened a dozen every 2 s, for as long as the node runs (ALEX, 24 Dec 2026)."""
    _KEPT.open = {}
    try:
        yield
    finally:
        held, _KEPT.open = _KEPT.open, None
        for db in held.values():
            db.close()


@contextmanager
def reading(path, timeout=5.0):
    """A connection to read with, never to write: closed after use, or this thread's own under kept_reads(). Between two
    readings a kept one holds no cursor, so no lock and no snapshot: each reading sees all that was written before it,
    exactly as through a new connection. One that failed is never used again. In both cases a cursor taken out of the
    reading raises sqlite3.ProgrammingError."""
    held, key = getattr(_KEPT, "open", None), (str(path), timeout)
    if held is None or key[0] == ":memory:":
        with closing(sqlite3.connect(path, timeout=timeout)) as db:
            yield db
        return
    db = held.pop(key, None)  # taken while in use: a nested reading opens its own
    if db is None:
        db = _Reader(path, timeout)
    try:
        yield db
        rested = db.rest()
    except BaseException:
        db.close()
        raise
    if key in held or not rested:
        db.close()
    else:
        held[key] = db


def _at_once(db, columns, rest, args):
    """The rows of `SELECT columns` + rest, read as one row. sqlite3 gives the interpreter away at each row and takes it
    back only after the threads that compute: a node read the leases of its hour for seconds at each reservation, after
    a block (bench zero-doublon71, 22 Dec 2026: 5.4 s to offer a ticket; same cause as autonomous_rounds._staged)."""
    (rows,), = db.execute("SELECT json_group_array(json_array(" + columns + "))" + rest, args)
    return json.loads(rows)


class SelfReservations:
    """Own and received reservations of one issuer-free chain, kept across restarts."""

    def __init__(self, path, genesis, verify, *, rules=None, clock=time, rng=None):
        self.rules = rules_for(genesis) if rules is None else rules
        if not self.rules.self_reservation:
            raise ValueError("This genesis keeps its issuer rules")
        self.path, self.genesis, self.verify, self.clock = path, genesis, verify, clock
        self.rng = SystemRandom() if rng is None else rng
        self.open_for = None  # seconds since this node came level with its neighbours; None: it was always there
        with closing(sqlite3.connect(path)) as db, db:
            db.execute("""CREATE TABLE IF NOT EXISTS self_reservations (
                genesis TEXT NOT NULL, owner TEXT NOT NULL, range TEXT NOT NULL, request TEXT NOT NULL,
                deadline INTEGER NOT NULL, generation TEXT NOT NULL, signature TEXT NOT NULL,
                received INTEGER NOT NULL, local INTEGER NOT NULL DEFAULT 0,
                PRIMARY KEY (genesis, owner, range, generation))""")
            db.execute("CREATE INDEX IF NOT EXISTS self_reservations_live ON self_reservations(genesis,deadline)")
            # A reorg can reopen a withdrawn range before E. Keep our exact signed piece until
            # then, separately from live reservations: no relay, quota or draw sees it as held.
            db.execute("""CREATE TABLE IF NOT EXISTS own_reservation_hours (
                genesis TEXT NOT NULL, owner TEXT NOT NULL, range TEXT NOT NULL, request TEXT NOT NULL,
                deadline INTEGER NOT NULL, generation TEXT NOT NULL, signature TEXT NOT NULL,
                PRIMARY KEY (genesis,owner,range,request))""")
            # A signed ticket can be relayed and withdrawn before this node ever
            # draws with its owner. Retain the hour outside live inventory and quota.
            db.execute("""CREATE TABLE IF NOT EXISTS retired_reservation_hours (
                genesis TEXT NOT NULL, owner TEXT NOT NULL, range TEXT NOT NULL, request TEXT NOT NULL,
                deadline INTEGER NOT NULL, generation TEXT NOT NULL, signature TEXT NOT NULL,
                PRIMARY KEY (genesis,owner,range,request))""")
            db.execute("""CREATE INDEX IF NOT EXISTS retired_reservation_expiry
                ON retired_reservation_hours(genesis,deadline)""")
            # Lease ends (LeaseEnd): kept until the lease's own hour E, with the lease itself to announce them.
            db.execute("""CREATE TABLE IF NOT EXISTS ended_self_leases (
                genesis TEXT NOT NULL, owner TEXT NOT NULL, range TEXT NOT NULL, request TEXT NOT NULL,
                deadline INTEGER NOT NULL, generation TEXT NOT NULL, lease_signature TEXT NOT NULL,
                report TEXT NOT NULL, signature TEXT NOT NULL,
                PRIMARY KEY (genesis, owner, range, generation))""")
            db.execute("""CREATE TABLE IF NOT EXISTS searched_hints (
                genesis TEXT NOT NULL, range TEXT NOT NULL, PRIMARY KEY (genesis, range))""")

    def _now(self, now):
        return int(self.clock()) if now is None else now

    def _rows(self, db, now, *, proposal=None):
        sql = " FROM self_reservations WHERE genesis=? AND deadline>?"
        args = (self.genesis, now)
        if proposal is not None:
            # Rank all rivals on the proposed range and on each range held by its owner.
            # The second pass chooses between those winners per worker, never across owners.
            sql += """ AND (range=? OR range IN (
                SELECT range FROM self_reservations WHERE genesis=? AND owner=? AND deadline>?))"""
            args += (str(proposal.range), self.genesis, proposal.owner, now)
        return [SelfReservation(self.genesis, owner, int(number), request, deadline, generation, signature)
                for owner, number, request, deadline, generation, signature
                in _at_once(db, "owner,range,request,deadline,generation,signature", sql, args)]

    @staticmethod
    def _winners(pieces, ended=frozenset()):
        winners = {}
        for piece in pieces:
            held = winners.get(piece.range)
            if held is None or piece.rank() < held.rank():
                winners[piece.range] = piece
        # One live reservation per worker of an owner: each keeps only its best-ranked range. An ended lease (LeaseEnd)
        # no longer holds its worker, yet still holds its range until its hour E: nobody else computes a range already
        # reported. So does a second piece of one worker under the rule of the four GPUs (_judge_known, relayed).
        best = {}
        for piece in winners.values():
            if piece in ended:
                continue
            held = best.get(piece.slot)
            if held is None or piece.rank() < held.rank():
                best[piece.slot] = piece
        result = {piece.range: piece for piece in best.values()}
        for piece in winners.values():
            if piece in ended or four_cards(piece.genesis, piece.issued):
                result.setdefault(piece.range, piece)
        return result

    def ended_ranges(self, now=None):
        """The ranges of the leases ended here (LeaseEnd) whose hour E is ahead: nobody draws them again."""
        now = self._now(now)
        with closing(sqlite3.connect(self.path)) as db:
            return {lease.range for lease in self._ended_set(db, now)}

    def _view(self, db, rows, now):
        """_winners with the leases ended here, and that set. The row of an ended lease leaves the table as its owner
        takes its next ticket, yet it still holds its range against a rival (bench zero-doublon77, ticket 1318: two
        miners drew it in the same second, the second computed it again after the report of the first)."""
        ended, ranges = self._ended_set(db, now), {piece.range for piece in rows}
        return self._winners([*rows, *(piece for piece in ended if piece.range in ranges)], ended), ended

    def own_range(self, owner, now=None, *, worker=0):
        """The range of the live reservation this owner's worker holds here, or None (an ended lease holds none)."""
        now = self._now(now)
        with closing(sqlite3.connect(self.path)) as db:
            winners, ended = self._view(db, self._rows(db, now), now)
        piece = next((piece for piece in winners.values() if piece.slot == (owner, worker) and piece not in ended), None)
        return None if piece is None else piece.range

    def live_ranges(self, now=None):
        """Every range a live reservation kept here names, winner or not."""
        now = self._now(now)
        with closing(sqlite3.connect(self.path)) as db:
            return {int(number) for number, in db.execute(
                "SELECT range FROM self_reservations WHERE genesis=? AND deadline>?", (self.genesis, now))}

    def is_live(self, piece, now=None):
        """Is this exact piece the live winner? Other workers' unrelated ranges cannot affect it."""
        now = self._now(now)
        with closing(sqlite3.connect(self.path)) as db:
            rows = self._rows(db, now, proposal=piece)
            return piece in rows and self._view(db, rows, now)[0].get(piece.range) == piece

    def live(self, now=None):
        """The winning live reservation of each range."""
        now = self._now(now)
        with reading(self.path) as db:
            return self._view(db, self._rows(db, now), now)[0]

    def lost(self, piece, now=None):
        """True when another miner holds an earlier live reservation on this piece's range.

        Two miners that draw within the seconds a reservation needs to travel can draw the same range. The
        order is the one every node uses (rank: hour E, then digest), so exactly one of them keeps the ticket
        and all the others learn they lost it. A report already staged changes nothing here: the holder of
        the range is never told to stop."""
        winner = self.live(now).get(piece.range)
        # Under the rule of the four GPUs two computers of one identity can draw one range too: the same order.
        return (winner is not None and (winner.owner != piece.owner or four_cards(piece.genesis, piece.issued))
                and winner.rank() < piece.rank())

    def judge(self, piece, now=None, *, open_ranges=None, placed=frozenset()):
        """The verdict receive would give, without keeping anything.

        True: valid and new. False: forged or against the rules (strike).
        STALE: expired, already known, or backdated against a known one (no strike).
        open_ranges: the chain window at the head. A known piece whose range left it was spent by a
        Gold claim, so it no longer holds its owner's one live range.
        placed: the ranges whose report a block of this branch holds. Their tickets are spent even at a node
        that never received the report before its block (ALEX, 17 Dec 2026: it kept WIZZ on ticket 92, whose
        report was in a block, and refused every later ticket of WIZZ for the rest of that hour)."""
        now = self._now(now)
        verdict = self._judge_piece(piece, now)
        if verdict is not True:
            return verdict
        with closing(sqlite3.connect(self.path)) as db:
            return self._judge_known(db, piece, self._rows(db, now, proposal=piece), now, open_ranges,
                                     self._spent(db, piece.owner) | placed, relayed=True)

    def authentic(self, piece, now=None):
        """True when the piece alone is valid (chain, hour, its owner's signature); else the verdict of judge."""
        return self._judge_piece(piece, self._now(now))

    def _judge_piece(self, piece, now):
        """The checks that need no stored piece (the signature is a Core call: kept out of any transaction)."""
        if type(piece) is not SelfReservation or piece.genesis != self.genesis:
            return False
        if piece.deadline <= now:
            return STALE
        if piece.issued > now + SKEW:
            return False
        if piece.fifth_card:
            return STALE  # refused for good, without a strike: an older relay may carry it in good faith
        if not self.verify(piece.owner, piece.signature, piece.challenge()):
            return False
        return True

    def _archived(self, db, piece):
        if not self.rules.report_audits_from:
            return False
        # The store can be initialized before the settlement tables.
        return (db.execute("SELECT 1 FROM sqlite_schema WHERE name='expired_self_reports'").fetchone() is not None
                and db.execute("""SELECT 1 FROM expired_self_reports
                    WHERE genesis=? AND request_id=? AND proof=?""",
                               (piece.genesis, piece.request, piece.lease_wire())).fetchone() is not None)

    def _judge_known(self, db, piece, known, now, open_ranges, spent=frozenset(), *, relayed=False):
        """The verdict against the stored live pieces (read in the caller's transaction).
        spent: the ranges this node holds the piece owner's report for (rule 6).
        relayed: another node already keeps this piece. Under the rule of the four GPUs two computers of one identity
        can take one place at two nodes in the same seconds, and both compute. Each node then keeps both pieces, never
        a third: the first one (rank) holds the place, both hold their ranges, so nobody else computes either."""
        shared = relayed and four_cards(piece.genesis, piece.issued)
        if any(other == piece for other in known) or self._archived(db, piece):
            return STALE
        if piece.range in spent:
            # The owner already reported on this range: its ticket is spent, whatever piece carries it.
            return STALE
        if open_ranges is not None:
            known = [other for other in known if other.range in open_ranges]
        # Rule 6 seen from here: a reported ticket no longer holds its owner's one live range. Without
        # this, a miner that finished early and took its next ticket was refused by every neighbour
        # until the first hour ended, and the neighbour that relayed its new piece took a strike.
        known = [other for other in known if other.owner != piece.owner or other.range not in spent]
        same_owner = [other for other in known if other.owner == piece.owner]
        # The hour cannot be moved: no second piece for the same range and owner before E.
        twins = [other for other in same_owner if other.range == piece.range]
        if shared and twins and all(piece.rank() < other.rank() for other in twins):
            pass  # two computers drew one range: the first one keeps it everywhere (lost); an hour never moves later
        elif twins:
            if shared or all(other.worker != piece.worker for other in same_owner if other.range == piece.range):
                # Two cards of one owner drew one range at two doors at once: the first kept wins, the other
                # is not kept and no relay takes a strike for it (Fable audit of voie B, finding 8).
                return STALE
            return False
        saved = self._withdrawn(db, piece.owner, piece.range, piece.request, now)
        if (saved is not None and (saved.generation, saved.deadline) != (piece.generation, piece.deadline)
                and not (shared and piece.rank() < saved.rank())):
            return STALE  # a retired hour cannot be renewed through a different relay
        # A worker of an owner holds one live range; a piece that lost its range, or whose lease ended, no longer
        # counts. Two workers of one owner never share a range (the line above, per owner).
        if same_owner:
            winners, ended = self._view(db, known, now)
            holders = sum(winners.get(other.range) == other and other not in ended
                          for other in same_owner if other.worker == piece.worker and other not in twins)
            if holders > shared:
                return False
        rivals = [other for other in known if other.range == piece.range]
        # A node that opened less than SKEW ago was not there when the older piece was signed: receiving the later one
        # first tells it nothing, and only the rank does. It kept the loser, refused the winner every other node holds,
        # and its miner computed the whole ticket a second time (bench lot158, 31 Dec 2026).
        newcomer = self.open_for is not None and self.open_for() < SKEW
        if rivals and piece.issued < now - SKEW and not newcomer:
            # Received within SKEW of its issue, or more than SKEW ago: an older piece no longer displaces it.
            settled = {(owner, generation) for owner, generation, deadline, received in db.execute(
                """SELECT owner,generation,deadline,received FROM self_reservations WHERE genesis=? AND range=?""",
                (self.genesis, str(piece.range)))
                if received <= max(deadline - reserved_seconds_until(self.genesis, deadline) + SKEW, now - SKEW)}
            if any(piece.rank() < other.rank() and (other.owner, other.generation) in settled for other in rivals):
                return STALE
        return True

    def receive(self, piece, now=None, *, open_ranges=None, placed=frozenset(), wait=30):
        """Keep a received piece when judge says True; returns the verdict. placed: as in judge. wait: seconds a busy
        database may take (the relay thread waits little and is offered the piece again)."""
        supplied_time = now
        now = self._now(now)
        verdict = self._judge_piece(piece, now)
        if verdict is not True:
            return verdict
        # Judgement and write in one write transaction (BEGIN IMMEDIATE): two concurrent receptions, in this
        # process or another, never both judge against the same stored pieces before either writes.
        with closing(sqlite3.connect(self.path, timeout=wait, isolation_level=None)) as db:
            db.execute("BEGIN IMMEDIATE")
            try:
                now = self._now(supplied_time)
                if piece.deadline <= now:
                    db.execute("ROLLBACK")
                    return STALE
                verdict = self._judge_known(db, piece, self._rows(db, now, proposal=piece), now, open_ranges,
                                            self._spent(db, piece.owner) | placed, relayed=True)
                if verdict is True:
                    self._keep(db, piece, now, open_ranges, placed=placed)
                db.execute("COMMIT")
            except BaseException:
                db.execute("ROLLBACK")
                raise
        return verdict

    def _remember_own(self, db, owner, now):
        db.execute("DELETE FROM own_reservation_hours WHERE genesis=? AND deadline<=?", (self.genesis, now))
        db.execute("DELETE FROM retired_reservation_hours WHERE genesis=? AND deadline<=?", (self.genesis, now))
        db.execute("""INSERT OR IGNORE INTO own_reservation_hours
            SELECT genesis,owner,range,request,deadline,generation,signature FROM self_reservations
            WHERE genesis=? AND owner=? AND local=? AND deadline>? ORDER BY deadline,generation""",
                   (self.genesis, owner, OWN, now))

    def _retire(self, db, owner, now, number=None):
        # Same transaction as the removal. Only unexpired pieces that already
        # passed admission are eligible. Never extend an earlier retained hour.
        where = " AND range=?" if number is not None else ""
        key = (self.genesis, owner, OWN, now) + ((str(number),) if number is not None else ())
        db.execute("""INSERT OR IGNORE INTO retired_reservation_hours
            SELECT genesis,owner,range,request,deadline,generation,signature
            FROM self_reservations WHERE genesis=? AND owner=? AND local<>? AND deadline>?"""
                   + where + " ORDER BY deadline,generation", key)

    def _withdrawn(self, db, owner, number, request, now):
        row = db.execute("""SELECT deadline,generation,signature FROM own_reservation_hours
            WHERE genesis=? AND owner=? AND range=? AND request=? AND deadline>?""",
                         (self.genesis, owner, str(number), request, now)).fetchone()
        if row is None:
            row = db.execute("""SELECT deadline,generation,signature FROM retired_reservation_hours
                WHERE genesis=? AND owner=? AND range=? AND request=? AND deadline>?""",
                             (self.genesis, owner, str(number), request, now)).fetchone()
        return None if row is None else SelfReservation(self.genesis, owner, number, request, *row)

    def _keep(self, db, piece, now, open_ranges, origin=RECEIVED, placed=frozenset()):
        """Keep a judged piece; the owner's spent tickets (their range left the window, this node holds
        the owner's report for it, or a block holds that report: placed) give way to it.
        Pieces past their hour E are dropped here too: judge treats them as unknown (STALE), so a node that
        keeps receiving never grows its table with dead reservations."""
        db.execute("DELETE FROM self_reservations WHERE genesis=? AND deadline<=?", (self.genesis, now))
        self._remember_own(db, piece.owner, now)
        spent = self._spent(db, piece.owner) | placed
        for number, in db.execute("SELECT DISTINCT range FROM self_reservations WHERE genesis=? AND owner=?",
                                  (self.genesis, piece.owner)).fetchall():
            if int(number) in spent or (open_ranges is not None and int(number) not in open_ranges):
                self._retire(db, piece.owner, now, number)
                db.execute("DELETE FROM self_reservations WHERE genesis=? AND owner=? AND range=?",
                           (self.genesis, piece.owner, number))
        db.execute("""INSERT OR IGNORE INTO self_reservations
            (genesis,owner,range,request,deadline,generation,signature,received,local)
            VALUES (?,?,?,?,?,?,?,?,?)""", (piece.genesis, piece.owner, str(piece.range), piece.request,
                                             piece.deadline, piece.generation, piece.signature, now, origin))

    def _spent(self, db, owner):
        """See spent(): every miner's staged report spends its range; owner no longer narrows."""
        if db.execute(
                "SELECT 1 FROM sqlite_master WHERE type='table' AND name='compact_gold_reports'").fetchone() is None:
            return set()
        rows = _at_once(db, "range_hex", " FROM compact_gold_reports WHERE genesis=?", (self.genesis,))
        if self.rules.report_audits_from and db.execute(
                "SELECT 1 FROM sqlite_schema WHERE name='expired_self_reports'").fetchone():
            rows += _at_once(db, "range_hex",
                             " FROM expired_self_reports WHERE genesis=? AND included_in IS NOT NULL", (self.genesis,))
        return {int(value, 16) for value, in rows}

    def _ended_set(self, db, now):
        """The leases their owner ended here (LeaseEnd), until their own hour E. Such a lease still holds its range
        against every later rival (nobody else computes it), but no longer holds its owner's worker: that is all an
        end changes (Astra, 20 Dec 2026: the exclusion of the range and the freeing of the exact lease stay apart, so
        an earlier rival is ranked as without the end, whatever the order of arrival)."""
        if db.execute("SELECT 1 FROM sqlite_master WHERE type='table' AND name='ended_self_leases'").fetchone() is None:
            return frozenset()
        return frozenset(SelfReservation(self.genesis, owner, int(number), request, deadline, generation, signature)
                         for owner, number, request, deadline, generation, signature in _at_once(
                             db, "owner,range,request,deadline,generation,lease_signature",
                             " FROM ended_self_leases WHERE genesis=? AND deadline>?", (self.genesis, now)))

    # ------------------------------------------------------------ lease ends (LeaseEnd)
    def judge_end(self, end, now=None):
        """True: a valid end of a lease held here (winning or not), or the very end kept here. False: forged. STALE:
        over, or another end of the same lease. None: the lease has not reached this node yet (judged again when it
        does)."""
        now = self._now(now)
        verdict = self._judge_end_piece(end, now)
        if verdict is not True:
            return verdict
        with closing(sqlite3.connect(self.path)) as db:
            verdict = self._judge_end_known(db, end, now)
        return True if verdict is KEPT else verdict

    def _judge_end_piece(self, end, now):
        if type(end) is not LeaseEnd or end.lease.genesis != self.genesis:
            return False
        if end.lease.deadline <= now:
            return STALE
        if end.lease.issued > now + SKEW:
            return False
        if not self.verify(end.lease.owner, end.signature, end.challenge()):
            return False
        return True

    def _judge_end_known(self, db, end, now):
        lease = end.lease
        kept = db.execute("""SELECT request,deadline,lease_signature,report,signature FROM ended_self_leases
                             WHERE genesis=? AND owner=? AND range=? AND generation=?""",
                          (self.genesis, lease.owner, str(lease.range), lease.generation)).fetchone()
        if kept is not None:
            # The very end kept here is judged valid again (this node announces it); any other is refused.
            return KEPT if kept == (lease.request, lease.deadline, lease.signature, end.report, end.signature) else STALE
        rows = self._rows(db, now)
        if not any(other == lease for other in rows):
            # The origin door retires a lease once its owner's report is staged and the next ticket comes: the exact
            # lease it retired still ends. Elsewhere an unknown lease waits (judged again when it arrives).
            if self._withdrawn(db, lease.owner, lease.range, lease.request, now) != lease:
                return None
        # Kept even when the lease now loses its range (Astra): the end only frees its owner's worker and never moves
        # the ranking, so every node keeps the same ends whatever the order of arrival, and a rival that expires
        # never brings an ended lease back to its owner.
        return True

    def end(self, end, now=None, *, wait=30):
        """Keep a lease end judge_end says True; returns the verdict. wait: as in receive."""
        supplied = now
        now = self._now(now)
        verdict = self._judge_end_piece(end, now)
        if verdict is not True:
            return verdict
        lease = end.lease
        with closing(sqlite3.connect(self.path, timeout=wait, isolation_level=None)) as db:
            db.execute("BEGIN IMMEDIATE")
            try:
                now = self._now(supplied)
                verdict = self._judge_end_known(db, end, now)
                if verdict is KEPT:
                    verdict = True
                elif verdict is True:
                    db.execute("DELETE FROM ended_self_leases WHERE genesis=? AND deadline<=?", (self.genesis, now))
                    db.execute("INSERT INTO ended_self_leases VALUES (?,?,?,?,?,?,?,?,?)",
                               (self.genesis, lease.owner, str(lease.range), lease.request, lease.deadline,
                                lease.generation, lease.signature, end.report, end.signature))
                db.execute("COMMIT")
            except BaseException:
                db.execute("ROLLBACK")
                raise
        return verdict

    def staged_report(self, lease):
        """The identity (as a LeaseEnd names it) of the report this node staged for this exact lease, or None.
        The door a Light Miner ends its lease at checks it before keeping the end (Astra: a signed end alone does not
        prove the report)."""
        if type(lease) is not SelfReservation or lease.genesis != self.genesis:
            return None
        with closing(sqlite3.connect(self.path)) as db:
            if db.execute("SELECT 1 FROM sqlite_master WHERE type='table' AND name='compact_gold_reports'").fetchone() \
                    is None:
                return None
            if db.execute("SELECT 1 FROM sqlite_master WHERE type='table' AND name='compact_gold_assignments'") \
                    .fetchone() is None:
                return None
            # The report and the proof of this very lease, both (Astra: a missing proof is no proof).
            row = db.execute("""SELECT r.round,r.count_root,r.scientific_root FROM compact_gold_reports r
                                JOIN compact_gold_assignments a ON a.genesis=r.genesis AND a.request_id=r.request_id
                                WHERE r.genesis=? AND r.request_id=? AND r.actor_script=? AND r.range_hex=?
                                  AND a.proof=?""",
                             (self.genesis, lease.request, lease.owner, f"{lease.range:016x}",
                              lease.lease_wire())).fetchone()
            if row is None:
                return None
        from gold_audit_proof import GoldReport
        report = GoldReport(self.genesis, lease.request, lease.range, row[0], lease.owner, row[1], row[2])
        return report.identity[::-1].hex()

    def ended(self, now=None):
        """The lease ends kept here whose lease is not over yet: what this node announces."""
        now = self._now(now)
        with reading(self.path) as db:
            rows = _at_once(db, "owner,range,request,deadline,generation,lease_signature,report,signature",
                            " FROM ended_self_leases WHERE genesis=? AND deadline>?", (self.genesis, now))
        rows.sort(key=lambda row: row[3])
        return [LeaseEnd(SelfReservation(self.genesis, owner, int(number), request, deadline, generation, lease),
                         report, signature)
                for owner, number, request, deadline, generation, lease, report, signature in rows]

    def spent(self, owner):
        """Ranges already reported on at this node (rule 6): the staged compact reports, kept by the
        Gold settlement in the same database, whoever reported them. Only active reports count.

        A range has one request identity for every miner, and this node keeps one report per request:
        once any miner's report on a range is staged here, no other miner's report on it can be. On
        9 Dec 2026 WIZZ and Dejan both drew range 38; Dejan's report arrived first, WIZZ's could never be
        staged, and WIZZ's node kept serving it that range until E while its miner replayed the report
        (no new search, no block for 40 minutes). owner is kept for the callers; it no longer narrows."""
        with closing(sqlite3.connect(self.path)) as db:
            return self._spent(db, owner)

    def hinted(self):
        """Free ranges a neighbour says were already searched without a Gold (relay kind "searched").

        Why: a ticket without Gold leaves no trace on the chain, only the staged report each node keeps
        (spent). A node whose store is empty (a new install, lost data) therefore drew among the lowest
        free ranges, which the others had searched long ago: on 9 Dec 2026 WIZZ, reinstalled at 20:31,
        computed 28 such tickets in a row and the chain had no block for three hours.
        Hearsay, not evidence: only legacy chains use these undated hints. On report-audited
        chains the ledger filters validated ranges in the Core window itself."""
        if self.rules.report_audits_from:
            return set()
        with closing(sqlite3.connect(self.path)) as db:
            rows = db.execute("SELECT range FROM searched_hints WHERE genesis=?", (self.genesis,)).fetchall()
        return {int(value) for value, in rows}

    def learn(self, ranges, window):
        """Keep the hinted ranges that are free in the chain window and drop those that left it, so the
        table never holds more than one window. Returns how many are new."""
        if self.rules.report_audits_from:
            return 0
        window = set(window)
        with closing(sqlite3.connect(self.path, timeout=30)) as db, db:
            known = {int(value) for value, in db.execute(
                "SELECT range FROM searched_hints WHERE genesis=?", (self.genesis,)).fetchall()}
            new = {number for number in ranges if number in window} - known
            db.executemany("DELETE FROM searched_hints WHERE genesis=? AND range=?",
                           [(self.genesis, str(number)) for number in known - window])
            db.executemany("INSERT OR IGNORE INTO searched_hints VALUES (?,?)",
                           [(self.genesis, str(number)) for number in new])
        return len(new)

    def held(self, owner, now=None, *, open_ranges=None, worker=0):
        """The live reservation this owner's worker holds here (winner of its range, not spent, in the window)."""
        now = self._now(now)
        with closing(sqlite3.connect(self.path)) as db:
            rows, spent = self._rows(db, now), self._spent(db, owner)
            winners, ended = self._view(db, rows, now)
        return next((piece for piece in winners.values()
                     if piece.slot == (owner, worker) and piece.range not in spent and piece not in ended
                     and (open_ranges is None or piece.range in open_ranges)), None)

    def on_place(self, owner, worker, now=None, *, open_ranges=None, placed=frozenset()):
        """The live tickets of this owner on the place of this worker number, both numbers, the first one first."""
        now = self._now(now)
        with closing(sqlite3.connect(self.path)) as db:
            winners, ended = self._view(db, self._rows(db, now), now)
            spent = self._spent(db, owner) | placed
        return self._of_place(winners, ended, owner, worker, spent, open_ranges)

    @staticmethod
    def _of_place(winners, ended, owner, worker, spent, open_ranges):
        return sorted((p for p in winners.values() if p.owner == owner and p not in ended
                       and p.worker % AHEAD_WORKERS == worker % AHEAD_WORKERS and p.range not in spent
                       and (open_ranges is None or p.range in open_ranges)), key=SelfReservation.rank)

    def _signed_here(self, db, piece):
        """Whether this node signed this very piece: the relay also brings those of the identity's other computers."""
        key = (self.genesis, piece.owner, str(piece.range), piece.generation)
        return (db.execute("""SELECT 1 FROM self_reservations WHERE genesis=? AND owner=? AND range=? AND generation=?
                              AND local=?""", (*key, OWN)).fetchone() is not None
                or db.execute("""SELECT 1 FROM own_reservation_hours WHERE genesis=? AND owner=? AND range=?
                                 AND generation=?""", key).fetchone() is not None)

    def _own_on_place(self, db, winners, ended, slot, spent, admitted):
        """This node's live ticket under this number, or None. PlaceHeld when another computer has the place: always
        with a ticket under this very number, else unless this node's ticket there came first."""
        place = self._of_place(winners, ended, *slot, spent, admitted)
        mine = [p for p in place if self._signed_here(db, p)]
        own = next((p for p in mine if p.slot == slot), None)
        others = [p for p in place if p not in mine]
        if own is None and others and (not mine or place[0] in others or any(p.slot == slot for p in others)):
            raise PlaceHeld(bool(mine))
        return own

    def _strangers(self, db, now, open_ranges, asking=None):
        """The cards without proven work that hold a ticket of this door (its quota), the one asking apart. A card holds
        its ticket and its next one, under two worker numbers (AHEAD_WORKERS), on one place."""
        rows = db.execute("""SELECT owner,range,generation,deadline FROM self_reservations
            WHERE genesis=? AND deadline>? AND local=?""", (self.genesis, now, SERVED)).fetchall()
        spent, cards = {}, set()
        for owner, number, generation, deadline in rows:
            if owner not in spent:
                spent[owner] = self._spent(db, owner)
            if int(number) not in spent[owner] and (open_ranges is None or int(number) in open_ranges):
                cards.add((owner, worker_of(self.genesis, generation, deadline - reserved_seconds_until(
                    self.genesis, deadline)) % AHEAD_WORKERS))
        return len(cards - ({(asking[0], asking[1] % AHEAD_WORKERS)} if asking else set()))

    def strangers(self, now=None, *, open_ranges=None, asking=None):
        """asking: the owner and the worker number of the card that wants a ticket, if any."""
        with closing(sqlite3.connect(self.path)) as db:
            return self._strangers(db, self._now(now), open_ranges, asking)

    def serve(self, piece, now=None, *, open_ranges, strangers, proven=False, before_write=None):
        """Keep a reservation a Light Miner signed and deposited at this door (rule 7).

        Returns True when the piece is held here (kept now, or already the winner of its range: a retry
        or a restart deposits the same piece again), else the refusal: FORGED, EXPIRED, BACKDATED, AHEAD,
        TAKEN (another owner holds the range here), HELD (the owner holds another live range, or tries
        to move its hour), FULL (the door's quota of owners without proven work).
        strangers: that quota. proven: the caller checked this owner's recent Gold on the chain."""
        supplied_time = now
        now = self._now(now)
        if type(piece) is not SelfReservation or piece.genesis != self.genesis:
            return FORGED
        if piece.deadline <= now:
            return EXPIRED
        if piece.fifth_card:
            return FIFTH
        with closing(sqlite3.connect(self.path)) as db:
            winners, ended = self._view(db, self._rows(db, now), now)
            winner = winners.get(piece.range)
            if winner == piece:
                # An ended lease (LeaseEnd) is done: its owner's next ticket is served, never this one again.
                return True if piece.range not in self._spent(db, piece.owner) and piece not in ended else EXPIRED
            # A Light Miner can change nodes long after its signature. When already occupied,
            # report that conflict even if the deposit would otherwise be too old to accept.
            if self.rules.report_audits_from and winner is not None:
                if winner.owner != piece.owner:
                    return TAKEN
                if winner.rank() < piece.rank():
                    return HELD
        if piece.issued > now + SKEW:
            return AHEAD
        if piece.issued < now - SKEW:
            # Stricter than the relay: a door never takes an old piece, so it cannot be used to
            # displace a reservation with a backdated one (audit B2, second form).
            return BACKDATED
        if not self.verify(piece.owner, piece.signature, piece.challenge()):
            return FORGED
        # A new Light deposit must still refer to the branch that admitted it.
        # The fast path for an already held piece above never rewrites its hour.
        with closing(sqlite3.connect(self.path, timeout=30, isolation_level=None)) as db:
            _begin_admission(db, before_write)
            try:
                now = self._now(supplied_time)
                if piece.deadline <= now:
                    db.execute("ROLLBACK")
                    return EXPIRED
                known = self._rows(db, now)
                spent = self._spent(db, piece.owner)
                verdict = self._judge_known(db, piece, known, now, open_ranges, spent)
                live_siblings = [other for other in known if other.owner == piece.owner
                                 and other.worker != piece.worker and other.range not in spent
                                 and (open_ranges is None or other.range in open_ranges)]
                if verdict is STALE and any(other.range == piece.range for other in live_siblings):
                    verdict = HELD  # another card of this owner holds the range
                elif verdict is STALE:
                    verdict = EXPIRED
                elif verdict is False:
                    verdict = HELD
                elif any(other.range == piece.range and other.owner != piece.owner for other in known):
                    verdict = TAKEN  # first kept: a served piece never competes for a range
                elif not proven and self._strangers(db, now, open_ranges, piece.slot) >= strangers:
                    verdict = FULL
                else:
                    self._keep(db, piece, now, open_ranges, SERVED_PROVEN if proven else SERVED)
                db.execute("COMMIT")
            except BaseException:
                db.execute("ROLLBACK")
                raise
        return verdict

    def available(self, window, now=None, *, owner=None, exclude=(), offer_request=None, worker=0):
        """Every range of the window this owner may draw now, in order.

        What is reserved by others, reported on, or already computed by the owner is taken out first, so
        the pool draw() cuts from this list is refilled the moment a ticket is taken."""
        if not isinstance(window, (list, tuple)) or any(type(value) is not int for value in window):
            raise ValueError("Expected the chain window as range numbers")
        # Others' ranges and this owner's other workers' ranges: two workers never draw the same range.
        gone = {number for number, piece in self.live(now).items()
                if piece.slot != (owner, worker) or four_cards(piece.genesis, piece.issued)}
        gone |= self.spent(owner)
        gone |= self.ended_ranges(now)  # reported: drawn by nobody, its own owner included, until the lease's E
        gone.update(exclude)
        if offer_request is not None:
            # A fresh door signature cannot resume a withdrawn ticket. Exclude only the
            # matching request until E. Local reserve can still recover the original piece.
            with closing(sqlite3.connect(self.path)) as db:
                rows = db.execute("""SELECT range,request FROM retired_reservation_hours
                                     WHERE genesis=? AND owner=? AND deadline>?""",
                                  (self.genesis, owner, now))
                eligible = set(window)
                for number, request in rows:
                    number = int(number)
                    if number in eligible and offer_request(number) == request:
                        gone.add(number)
        return sorted(set(window) - gone)

    def draw(self, window, now=None, *, owner=None, exclude=(), offer_request=None, minimum=0, worker=0):
        """A range among the POOL lowest available ones.

        Alex, 16 Dec 2026: a ticket that is taken is replaced at once, 100 tickets are always available.
        The issuer did so (epoch_issuance, refill). From 8 Dec (be2b840) this draw cut the 100 lowest free
        ranges first and removed the reserved ones after: the pool shrank with every miner, and with 100
        live tickets the next miner got nothing.

        OLDEST_OF equal-chance draws, the oldest (lowest) range kept: the "pouce" draw Alex chose for the
        issuer on 7 Dec 2026 (tirage_mode.py), stronger since the pool holds 500: no old ticket is left behind.
        A range any miner already reported on is not free (rule 6); exclude: more ranges the
        owner says it already computed (a Light Miner that changed door).
        Ranges a neighbour says were searched (hinted) are drawn only when no other is left.

        minimum: PoolShort is raised below it, judged on the very list the ticket is chosen from: a
        reservation that arrived since the caller last looked cannot shrink the pool."""
        free = self.available(window, now, owner=owner, exclude=exclude, offer_request=offer_request, worker=worker)
        if len(free) < minimum:
            raise PoolShort(len(free))
        hinted = self.hinted()
        for candidates in ([number for number in free if number not in hinted], free):
            pool = candidates[:POOL]
            if pool:
                return min(self.rng.choice(pool) for _ in range(OLDEST_OF))
        return None

    def reserve(self, signer, window, request_for, now=None, *, open_ranges=None, observed_places=None,
                before_write=None, minimum=0, worker=0):
        """The node's own live reservation for this worker; a new one only when it has none.

        The same piece, with the same hour E, is returned until E. A reservation that
        lost its range to an earlier one is dropped and a new range is drawn. So is one
        whose range left the chain window: a Gold claimed it on this branch (most often
        this node's own), so the ticket is spent and the next one is a new piece. So is one whose
        report this node already staged (rule 6): the miner moves on to a new ticket at once.

        window: the ranges a new ticket is drawn from. open_ranges: the ranges a claim is still valid on,
        when the chain says more than the drawing list (relay_self_reservations.open_ranges); the
        drawing list itself otherwise. minimum: see draw; a live ticket is kept whatever the pool holds.
        """
        # A rival may win between the draw and the signature. Re-read once, outside
        # the writer transaction. All other failures must remain visible to the caller.
        for _ in range(2):
            result = self._reserve_once(signer, window, request_for, now, open_ranges, observed_places,
                                        before_write, minimum, worker)
            if result is not _DRAW_TAKEN:
                return result
        return None

    def _reserve_once(self, signer, window, request_for, now, open_ranges, observed_places,
                      before_write, minimum, worker):
        issued = self._now(now)
        if signer.chain != self.genesis:
            raise ValueError("The signing identity belongs to another chain")
        if worker and not workers_active(self.genesis, issued):
            raise ValueError("Tickets per card are not active on this chain yet")
        four = four_cards(self.genesis, issued)
        if four and worker % AHEAD_WORKERS >= CARD_PLACES:
            raise ValueError("An identity has four places")
        owner = signer.script
        slot = (owner, worker)
        admitted = set(window) if open_ranges is None else open_ranges
        # A draw and the local signature are proposals. Do not hold a SQLite writer across
        # the signer or verifier (Core calls). Recheck the proposal in the committing snapshot.
        with closing(sqlite3.connect(self.path)) as db:
            rows = self._rows(db, issued)
            previous = {p for p in rows if p.slot == slot}
            winners, ended = self._view(db, rows, issued)
            if four:
                own = self._own_on_place(db, winners, ended, slot, self._spent(db, owner), admitted)
            else:
                own = next((p for p in winners.values() if p.slot == slot and p not in ended), None)
            adopting = own is not None and own.range in admitted and own.range not in self._spent(db, owner)
            if adopting:
                # A relay may have restored this signer's own piece to an empty store.
                # Preserve its origin (including a served miner's quota) and remember its
                # exact hour on adoption, before any withdrawal by reserve or _keep.
                origin = db.execute("""SELECT local FROM self_reservations
                    WHERE genesis=? AND owner=? AND range=? AND generation=?""",
                    (self.genesis, owner, str(own.range), own.generation)).fetchone()
                if origin == (OWN,) or self._withdrawn(db, owner, own.range, own.request, issued) == own:
                    return own
        number = None if adopting else self.draw(window, issued, owner=owner, minimum=minimum, worker=worker)
        piece = None
        if number is not None:
            request = request_for(number)
            with closing(sqlite3.connect(self.path)) as db:
                piece = self._withdrawn(db, owner, number, request, issued)
                elsewhere = four and piece is not None and not self._signed_here(db, piece)
            if elsewhere or (piece is not None and piece.worker != worker):
                # Another card withdrew this range: its hour is that card's, never handed to a sibling
                # (Fable audit of voie B, finding 2). The caller asks again and draws another range.
                return None
            if piece is None:
                generation = worker_generation(worker)
                deadline = issued + reserved_seconds(self.genesis, issued)
                challenge = reservation_challenge(self.genesis, request, number, owner, generation, deadline)
                piece = SelfReservation(self.genesis, owner, number, request, deadline, generation,
                                        signer.sign(owner, challenge))
            if not self.verify(owner, piece.signature, piece.challenge()):
                raise ValueError("The local identity did not sign its reservation")
        # A tip change while signing can reactivate an existing placement
        # without touching SQLite. Check after verification, before taking
        # any writer lock or withdrawing a previously accepted piece.
        with closing(sqlite3.connect(self.path, timeout=30)) as db, db:
            _begin_admission(db, before_write)
            current = self._now(now)
            rows = self._rows(db, current)
            spent = self._spent(db, owner)
            winners, ended = self._view(db, rows, current)
            if four:
                own = self._own_on_place(db, winners, ended, slot, spent, admitted)
            else:
                own = next((p for p in winners.values() if p.slot == slot and p not in ended), None)
            if own is not None and own.range in admitted and own.range not in spent:
                # This also covers a piece delivered while our local signer was busy.
                saved = self._withdrawn(db, owner, own.range, own.request, current)
                if saved is not None and saved != own:
                    return None  # never adopt a different generation before the retained hour
                if saved is None:
                    db.execute("""INSERT INTO own_reservation_hours
                        (genesis,owner,range,request,deadline,generation,signature) VALUES (?,?,?,?,?,?,?)""",
                        (self.genesis, owner, str(own.range), own.request, own.deadline, own.generation, own.signature))
                return own
            if adopting:
                return None  # the proposed adoption no longer holds in the committing snapshot
            if piece is not None and observed_places is not None and piece.request in observed_places:
                # The selection may predate a relay delivery, even at the same tip. Compare
                # placement keys inside our existing writer, before any withdrawal or insert.
                # A new candidate only triggers a fresh selection, never a durable exclusion.
                known = observed_places[piece.request]
                places = db.execute('''SELECT parent,root FROM compact_gold_report_places
                    WHERE genesis=? AND request_id=? UNION ALL
                    SELECT c.block,c.first FROM compact_gold_cover_members m
                    CROSS JOIN compact_gold_cover c ON c.id=m.cover WHERE c.genesis=? AND m.request_id=?''',
                    (self.genesis, piece.request, self.genesis, piece.request))
                if any(place not in known for place in places):
                    return None
            if any(p.slot == slot and p not in previous for p in rows):
                return None  # a different head or concurrent request: let the caller refresh
            if (piece is not None and piece.deadline > current and number in admitted and number not in spent
                    and number in winners and winners[number].owner != owner and winners[number] not in ended):
                return _DRAW_TAKEN
            self._remember_own(db, owner, current)
            # Only this worker's pieces give way: its siblings' live tickets stay (Fable design review, B2).
            for old in (p for p in rows if p.slot == slot):
                self._retire(db, owner, current, old.range)
                db.execute("DELETE FROM self_reservations WHERE genesis=? AND owner=? AND range=? AND generation=?",
                           (self.genesis, owner, str(old.range), old.generation))
            db.execute("DELETE FROM self_reservations WHERE genesis=? AND deadline<=?", (self.genesis, current))
            if (piece is None or piece.deadline <= current or number not in admitted or number in spent
                    or number in self._view(db, [p for p in rows if p.slot != slot], current)[0]
                    or any(p.owner == owner and p.slot != slot and p.range == number for p in rows)
                    or number in {lease.range for lease in self._ended_set(db, current)}):
                return None  # report, competing reservation or expiry during signing
            saved = self._withdrawn(db, owner, number, request, current)
            if saved is not None and saved != piece:
                return None  # a different generation was withdrawn during signing
            db.execute("""INSERT INTO self_reservations
                (genesis,owner,range,request,deadline,generation,signature,received,local)
                VALUES (?,?,?,?,?,?,?,?,?)""", (self.genesis, owner, str(number), request, piece.deadline,
                                               piece.generation, piece.signature, current, OWN))
            return piece
