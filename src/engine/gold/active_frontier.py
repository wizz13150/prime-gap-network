"""Private authenticated occupancy over a branch-pinned common Work window."""

from contextlib import closing
from dataclasses import asdict, dataclass
from hashlib import sha256
import json
import sqlite3
from struct import pack, unpack_from

from ticket_intent import _id, _script, scoped_audit_challenge


DOMAIN = b"PGN/GOLD/ACTIVE-GRANT/1\0"
WIDTH = 100
ROUTE = "/v1/work-active-grants"


@dataclass(frozen=True)
class Scope:
    genesis: str
    epoch: str
    head: str
    mtp: int


@dataclass(frozen=True)
class Grant:
    head: str
    mtp: int
    ordinal: int
    physical: int
    owner: str
    issuer: str
    proof: str
    signature: str

    @property
    def deadline(self):
        return unpack_from("<Q", bytes.fromhex(self.proof))[0]

    def challenge(self, scope):
        proof_hash = sha256(bytes.fromhex(self.proof)).digest()
        digest = sha256(DOMAIN + _id(scope.epoch) + pack("<QQQ", self.mtp, self.ordinal, self.physical)
                        + _script(self.owner) + proof_hash).hexdigest()
        return scoped_audit_challenge(scope.genesis, digest, self.head, self.issuer)


def from_wire(item):
    if type(item) is not dict or item.keys() != Grant.__dataclass_fields__.keys():
        raise ValueError("Invalid active Work observation")
    grant = Grant(**item)
    _id(grant.head)
    for value in (grant.mtp, grant.ordinal, grant.physical):
        if type(value) is not int or not 0 <= value < 1 << 64:
            raise ValueError("Invalid signed occupation coordinate")
    for value, maximum in ((grant.owner, 256), (grant.issuer, 256), (grant.proof, 8704), (grant.signature, 8192)):
        if not isinstance(value, str) or not 0 < len(value) <= maximum or bytes.fromhex(value).hex() != value:
            raise ValueError("Invalid active Work proof")
    if len(grant.proof) < 2 * 48:
        raise ValueError("Truncated active Work proof")
    return grant


class Frontier:
    def __init__(self, path, issuer, owns, branch_mtp, verify_signature, verify_native, current_scope):
        self.path, self.issuer, self.owns = path, issuer, owns
        self.branch_mtp, self.verify_signature, self.verify_native = branch_mtp, verify_signature, verify_native
        self.current_scope = current_scope
        with closing(sqlite3.connect(path)) as db, db:
            db.execute("""CREATE TABLE IF NOT EXISTS active_work_grants (
                genesis TEXT NOT NULL, epoch TEXT NOT NULL, head TEXT NOT NULL, proof TEXT NOT NULL, data TEXT NOT NULL,
                PRIMARY KEY (genesis,epoch,head,proof))""")

    def _active(self, scope, grant):
        return (grant.mtp <= scope.mtp < grant.deadline
                and self.branch_mtp(scope, grant.head) == grant.mtp)

    def _validate(self, scope, item):
        grant = from_wire(item)
        proof = bytes.fromhex(grant.proof)
        if (proof[-40:-8][::-1].hex() != scope.epoch or unpack_from("<Q", proof[-8:])[0] != grant.ordinal
                or not self.owns(grant.issuer, grant.ordinal)):
            raise ValueError("Unassigned or unrelated native Work grant")
        if not self._active(scope, grant):
            raise ValueError("Work grant is expired or outside the accepted branch")
        if not (self.verify_signature(grant.issuer, grant.challenge(scope), grant.signature)
                and self.verify_native(scope, grant)):
            raise ValueError("Work occupancy lacks its native and branch signatures")
        return grant

    @staticmethod
    def _retain(db, scope, grant):
        db.execute("""INSERT OR IGNORE INTO active_work_grants VALUES(?,?,?,?,?)""",
                   (scope.genesis, scope.epoch, grant.head, grant.proof,
                    json.dumps(asdict(grant), separators=(",", ":"), sort_keys=True)))

    def _require_current(self, scope):
        if self.current_scope() != scope:
            raise ValueError("The accepted Work head changed")

    def receive(self, scope, item):
        """Relay an issuer-authenticated occupancy event, regardless of arrival order."""
        self._require_current(scope)
        self._retain_current(scope, [self._validate(scope, item)])

    def _retain_current(self, scope, grants):
        with closing(sqlite3.connect(self.path, timeout=15)) as db, db:
            db.execute("BEGIN IMMEDIATE")
            self._require_current(scope)
            for grant in grants:
                self._retain(db, scope, grant)

    def native_peer_active_grants(self, payload):
        """Integrate leased occupancy through the existing native Work dispatcher."""
        scope = self.current_scope()
        if (type(payload) is not dict or set(payload) != {"scope", "grants"}
                or payload["scope"] != asdict(scope) or type(payload["grants"]) is not list
                or not 1 <= len(payload["grants"]) <= WIDTH):
            raise ValueError("The Work observations are outside the current branch scope")
        grants = [self._validate(scope, item) for item in payload["grants"]]
        self._retain_current(scope, grants)
        return {"head": scope.head, "received": len(grants)}

    def _observed(self, db, scope):
        rows = db.execute("SELECT data FROM active_work_grants WHERE (genesis,epoch)=(?,?)",
                          (scope.genesis, scope.epoch))
        return [grant for row in rows if self._active(scope, (grant := from_wire(json.loads(row[0]))))]

    def observed(self, scope):
        self._require_current(scope)
        with closing(sqlite3.connect(self.path)) as db:
            return self._observed(db, scope)

    def reserve(self, scope, ranges, sign):
        """Bounded monotonic selection. Publish only the returned, committed grant."""
        with closing(sqlite3.connect(self.path, timeout=15)) as db, db:
            db.execute("BEGIN IMMEDIATE")
            self._require_current(scope)
            occupied = {grant.physical for grant in self._observed(db, scope)}
            remaining = WIDTH
            previous = -1
            for physical, ordinal, issuer in ranges(scope):
                if physical <= previous or not self.owns(issuer, ordinal):
                    raise ValueError("The native Work page violates physical order or issuer ownership")
                previous = physical
                if physical in occupied:
                    continue
                remaining -= 1
                if issuer == self.issuer:
                    self._require_current(scope)
                    grant = self._validate(scope, sign(scope, physical, ordinal))
                    if (grant.head, grant.mtp, grant.issuer, grant.physical, grant.ordinal) != (
                            scope.head, scope.mtp, issuer, physical, ordinal):
                        raise ValueError("The signed Work grant diverges from its exact quote")
                    self._require_current(scope)
                    self._retain(db, scope, grant)
                    return grant
                if remaining == 0:
                    break
            return None

