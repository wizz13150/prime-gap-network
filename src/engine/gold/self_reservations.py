"""Issuer-free Gold tickets: each full node signs its own reservation (plan 81, step 3).

Rules (plan-81/ETAPE3-SANS-EMETTEUR.md, section 2):
1. The owner signs the existing ticket assignment message, anchored at the genesis
   self-reservation identity. Core checks only that signature and the range window.
2. The hour is E = issue + 3600 s, written in the signed piece. Nothing moves it:
   not a Gold, not a block, not a fork. A second piece for the same range and owner
   before E is refused.
3. Pool = the 100 lowest free ranges of the chain window, minus the live reservations
   of others. Equal-chance draw.
4. Two live reservations on one range: the earlier deadline wins, then the smaller
   digest. Every node computes the same winner whatever the arrival order.
5. One live reservation per owner. A received piece issued more than SKEW seconds
   before its reception cannot displace a known reservation (no backdating).
6. Node-local, not consensus: once the owner's report for its live range is staged, that ticket
   is spent for this owner. Its reservation is dropped at once and the range is never drawn
   again by this owner (8 Dec 2026, bench 8 "sansgold": a ticket without Gold kept its miner on
   the same, already computed ticket, first until E, then for good, as the draw favours the
   oldest range and a ticket id depends only on its range). A Gold or report of that ticket
   loses nothing: it carries its own signed lease, which is all Core checks.
"""

from base64 import b64decode
from binascii import Error as Base64Error
from contextlib import closing
from dataclasses import dataclass
from hashlib import sha256
import re
from secrets import SystemRandom, token_hex
import sqlite3
import struct
from time import time

from gold_chain_rules import rules_for
from horizon_gold_proof import compact
from ticket_intent import _id, _script, _tagged_hash, assigned_ticket_challenge

HOUR = 3600
SKEW = 120
POOL = 100
STALE = "stale"

_HASH = re.compile(r"[0-9a-f]{64}\Z")
_GENERATION = re.compile(r"[0-9a-f]{32}\Z")
_SCRIPT = re.compile(r"(?:[0-9a-f]{2}){1,10000}\Z")


def self_reservation_identity(genesis):
    """Bound to the genesis only: valid on every branch, never on another chain."""
    return _tagged_hash("PGN/GOLD/SELF-RESERVATION/1", _id(genesis))


def lane_request(genesis, anchor, range_number):
    """Core VerifiedTicketLanes::RequestIdentity: the request id of a range under a plan anchor."""
    return _tagged_hash("PGN/TICKET-LANE-REQUEST/1", _id(genesis) + _id(anchor) + struct.pack("<Q", range_number))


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
        return self.deadline - HOUR

    def challenge(self):
        return reservation_challenge(self.genesis, self.request, self.range, self.owner,
                                     self.generation, self.deadline)

    def digest(self):
        return sha256(b"PGN/GOLD/SELF-RESERVATION-RANK/1\0" + self.challenge().encode("ascii")).hexdigest()

    def rank(self):
        return self.deadline, self.digest()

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


class SelfReservations:
    """Own and received reservations of one issuer-free chain, kept across restarts."""

    def __init__(self, path, genesis, verify, *, rules=None, clock=time, rng=None):
        self.rules = rules_for(genesis) if rules is None else rules
        if not self.rules.self_reservation:
            raise ValueError("This genesis keeps its issuer rules")
        self.path, self.genesis, self.verify, self.clock = path, genesis, verify, clock
        self.rng = SystemRandom() if rng is None else rng
        with closing(sqlite3.connect(path)) as db, db:
            db.execute("""CREATE TABLE IF NOT EXISTS self_reservations (
                genesis TEXT NOT NULL, owner TEXT NOT NULL, range TEXT NOT NULL, request TEXT NOT NULL,
                deadline INTEGER NOT NULL, generation TEXT NOT NULL, signature TEXT NOT NULL,
                received INTEGER NOT NULL, local INTEGER NOT NULL DEFAULT 0,
                PRIMARY KEY (genesis, owner, range, generation))""")
            db.execute("CREATE INDEX IF NOT EXISTS self_reservations_live ON self_reservations(genesis,deadline)")

    def _now(self, now):
        return int(self.clock()) if now is None else now

    def _rows(self, db, now):
        rows = db.execute("""SELECT owner,range,request,deadline,generation,signature FROM self_reservations
            WHERE genesis=? AND deadline>?""", (self.genesis, now)).fetchall()
        return [SelfReservation(self.genesis, owner, int(number), request, deadline, generation, signature)
                for owner, number, request, deadline, generation, signature in rows]

    @staticmethod
    def _winners(pieces):
        winners = {}
        for piece in pieces:
            held = winners.get(piece.range)
            if held is None or piece.rank() < held.rank():
                winners[piece.range] = piece
        # One live reservation per owner: an owner keeps only its best-ranked range.
        best = {}
        for piece in winners.values():
            held = best.get(piece.owner)
            if held is None or piece.rank() < held.rank():
                best[piece.owner] = piece
        return {piece.range: piece for piece in best.values()}

    def live(self, now=None):
        """The winning live reservation of each range."""
        now = self._now(now)
        with closing(sqlite3.connect(self.path)) as db:
            return self._winners(self._rows(db, now))

    def judge(self, piece, now=None, *, open_ranges=None):
        """The verdict receive would give, without keeping anything.

        True: valid and new. False: forged or against the rules (strike).
        STALE: expired, already known, or backdated against a known one (no strike).
        open_ranges: the chain window at the head. A known piece whose range left it was spent by a
        Gold claim, so it no longer holds its owner's one live range."""
        now = self._now(now)
        verdict = self._judge_piece(piece, now)
        if verdict is not True:
            return verdict
        with closing(sqlite3.connect(self.path)) as db:
            return self._judge_known(piece, self._rows(db, now), now, open_ranges)

    def _judge_piece(self, piece, now):
        """The checks that need no stored piece (the signature is a Core call: kept out of any transaction)."""
        if type(piece) is not SelfReservation or piece.genesis != self.genesis:
            return False
        if piece.deadline <= now:
            return STALE
        if piece.issued > now + SKEW:
            return False
        if not self.verify(piece.owner, piece.signature, piece.challenge()):
            return False
        return True

    def _judge_known(self, piece, known, now, open_ranges):
        """The verdict against the stored live pieces (read in the caller's transaction)."""
        if any(other == piece for other in known):
            return STALE
        if open_ranges is not None:
            known = [other for other in known if other.range in open_ranges]
        same_owner = [other for other in known if other.owner == piece.owner]
        # The hour cannot be moved: no second piece for the same range and owner before E.
        if any(other.range == piece.range for other in same_owner):
            return False
        # An owner holds one live range; a piece that lost its range no longer counts.
        winners = self._winners(known)
        if any(winners.get(other.range) == other for other in same_owner):
            return False
        rivals = [other for other in known if other.range == piece.range]
        if rivals and piece.issued < now - SKEW and any(piece.rank() < other.rank() for other in rivals):
            return STALE
        return True

    def receive(self, piece, now=None, *, open_ranges=None):
        """Keep a received piece when judge says True; returns the verdict."""
        now = self._now(now)
        verdict = self._judge_piece(piece, now)
        if verdict is not True:
            return verdict
        # Judgement and write in one write transaction (BEGIN IMMEDIATE): two concurrent receptions, in this
        # process or another, never both judge against the same stored pieces before either writes.
        with closing(sqlite3.connect(self.path, timeout=30, isolation_level=None)) as db:
            db.execute("BEGIN IMMEDIATE")
            try:
                verdict = self._judge_known(piece, self._rows(db, now), now, open_ranges)
                if verdict is True:
                    self._keep(db, piece, now, open_ranges)
                db.execute("COMMIT")
            except BaseException:
                db.execute("ROLLBACK")
                raise
        return verdict

    def _keep(self, db, piece, now, open_ranges):
        """Keep a judged piece; the owner's spent tickets (their range left the window) give way to it.
        Pieces past their hour E are dropped here too: judge treats them as unknown (STALE), so a node that
        keeps receiving never grows its table with dead reservations."""
        db.execute("DELETE FROM self_reservations WHERE genesis=? AND deadline<=?", (self.genesis, now))
        if open_ranges is not None:
            for number, in db.execute("SELECT DISTINCT range FROM self_reservations WHERE genesis=? AND owner=?",
                                      (self.genesis, piece.owner)).fetchall():
                if int(number) not in open_ranges:
                    db.execute("DELETE FROM self_reservations WHERE genesis=? AND owner=? AND range=?",
                               (self.genesis, piece.owner, number))
        db.execute("""INSERT OR IGNORE INTO self_reservations
            (genesis,owner,range,request,deadline,generation,signature,received,local)
            VALUES (?,?,?,?,?,?,?,?,0)""", (piece.genesis, piece.owner, str(piece.range), piece.request,
                                             piece.deadline, piece.generation, piece.signature, now))

    def spent(self, owner):
        """Ranges already reported on at this node (rule 6): the staged compact reports, kept by the
        Gold settlement in the same database, whoever reported them. None of them is drawn again.

        A range has one request identity for every miner, and this node keeps one report per request:
        once any miner's report on a range is staged here, no other miner's report on it can be. On
        9 Dec 2026 WIZZ and Dejan both drew range 38; Dejan's report arrived first, WIZZ's could never be
        staged, and WIZZ's node kept serving it that range until E while its miner replayed the report
        (no new search, no block for 40 minutes). owner is kept for the callers; it no longer narrows."""
        if owner is None:
            return set()
        with closing(sqlite3.connect(self.path)) as db:
            if db.execute("SELECT 1 FROM sqlite_master WHERE type='table' AND name='compact_gold_reports'").fetchone() is None:
                return set()
            rows = db.execute("SELECT range_hex FROM compact_gold_reports WHERE genesis=?",
                              (self.genesis,)).fetchall()
        return {int(value, 16) for value, in rows}

    def draw(self, window, now=None, *, owner=None):
        """A range among the 100 lowest free ones, minus the live reservations of others.

        Two equal-chance draws, the older (lower) range kept: the "pouce" draw Alex chose for the
        issuer on 7 Dec 2026 (tirage_mode.py), so old tickets keep a slightly better chance here too.
        A range any miner already reported on is not free (rule 6)."""
        if not isinstance(window, (list, tuple)) or any(type(value) is not int for value in window):
            raise ValueError("Expected the chain window as range numbers")
        taken = {number for number, piece in self.live(now).items() if piece.owner != owner}
        spent = self.spent(owner)
        pool = [number for number in sorted(set(window) - spent)[:POOL] if number not in taken]
        return min(self.rng.choice(pool), self.rng.choice(pool)) if pool else None

    def reserve(self, signer, window, request_for, now=None):
        """The node's own live reservation; a new one only when it has none.

        The same piece, with the same hour E, is returned until E. A reservation that
        lost its range to an earlier one is dropped and a new range is drawn. So is one
        whose range left the chain window: a Gold claimed it on this branch (most often
        this node's own), so the ticket is spent and the next one is a new piece. So is one whose
        report this node already staged (rule 6): the miner moves on to a new ticket at once.
        """
        now = self._now(now)
        if signer.chain != self.genesis:
            raise ValueError("The signing identity belongs to another chain")
        owner = signer.script
        live = self.live(now)
        own = next((piece for piece in live.values() if piece.owner == owner), None)
        if own is not None:
            if own.range in set(window) and own.range not in self.spent(owner):
                return own
            with closing(sqlite3.connect(self.path)) as db, db:
                db.execute("DELETE FROM self_reservations WHERE genesis=? AND owner=? AND range=?",
                           (self.genesis, owner, str(own.range)))
        with closing(sqlite3.connect(self.path)) as db:
            pending = [piece for piece in self._rows(db, now) if piece.owner == owner]
        if pending:
            # Our live piece lost its range: it is withdrawn, not moved.
            with closing(sqlite3.connect(self.path)) as db, db:
                db.execute("DELETE FROM self_reservations WHERE genesis=? AND owner=? AND deadline>?",
                           (self.genesis, owner, now))
        number = self.draw(window, now, owner=owner)
        if number is None:
            return None
        request = request_for(number)
        generation = token_hex(16)
        deadline = now + HOUR
        challenge = reservation_challenge(self.genesis, request, number, owner, generation, deadline)
        piece = SelfReservation(self.genesis, owner, number, request, deadline, generation,
                                signer.sign(owner, challenge))
        if not self.verify(owner, piece.signature, challenge):
            raise ValueError("The local identity did not sign its reservation")
        with closing(sqlite3.connect(self.path)) as db, db:
            db.execute("DELETE FROM self_reservations WHERE genesis=? AND deadline<=?", (self.genesis, now))
            db.execute("""INSERT INTO self_reservations
                (genesis,owner,range,request,deadline,generation,signature,received,local)
                VALUES (?,?,?,?,?,?,?,?,1)""", (self.genesis, owner, str(number), request, deadline,
                                                 generation, piece.signature, now))
        return piece
