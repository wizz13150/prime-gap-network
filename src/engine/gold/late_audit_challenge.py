"""Private Work challenge transport with separate lease owner and challenger."""

from contextlib import closing
from hashlib import sha256
import json
import sqlite3
from time import time

from gold_audit_proof import EarlyAuditScope, GoldReport
from horizon_core_rpc import CoreRpcError
from horizon_gold_proof import canonical_hex
from lease_epoch import epoch_lease_reference
from light_gateway import CoreObservationError, HeadChanged, InvalidScope, _hash, _validate_signature, _wire
from ticket_intent import _script, scoped_audit_challenge


ROUTE = "/v1/late-audit-challenge"
SCHEMA = "PGN_LATE_AUDIT_CHALLENGE_V1"


def require_scope(condition, field):
    if not condition:
        raise InvalidScope(f"Invalid late challenge scope: {field}")


def offer_authorization(genesis, payload):
    signed = {key: payload[key] for key in ("head_hash", "owner", "challenger", "lease")}
    encoded = json.dumps(signed, sort_keys=True, separators=(",", ":"), ensure_ascii=True).encode("ascii")
    identity = sha256(b"PGN/GOLD/LATE-AUDIT-OFFER/1\0" + encoded).hexdigest()
    return scoped_audit_challenge(genesis, identity, payload["head_hash"], payload["owner"])


class LateAuditChallenge:
    def __init__(self, epoch, authority, broker, *, clock=time):
        if (authority.chain != epoch.genesis or authority.script not in epoch.issuers
                or broker.issuer != authority.script or broker.mirror_pledge is not None
                or broker.mirror_report is not None):
            raise ValueError("The local broker cannot hold a private late challenge")
        self.epoch, self.authority, self.broker = epoch, authority, broker
        self.database = broker.store.database
        self.clock = clock
        with closing(sqlite3.connect(self.database)) as db, db:
            db.execute("BEGIN IMMEDIATE")
            db.execute("""CREATE TABLE IF NOT EXISTS late_audit_lease (
                chain TEXT NOT NULL, request TEXT NOT NULL, head TEXT NOT NULL, owner TEXT NOT NULL,
                challenger TEXT NOT NULL, lease_hash TEXT NOT NULL, expires INTEGER,
                PRIMARY KEY (chain, request))""")
            if "expires" not in {column[1] for column in db.execute("PRAGMA table_info(late_audit_lease)")}:
                db.execute("ALTER TABLE late_audit_lease ADD COLUMN expires INTEGER")
            db.execute("""CREATE TABLE IF NOT EXISTS late_audit_operator_scope (
                chain TEXT NOT NULL, request TEXT NOT NULL, owner_operator TEXT NOT NULL,
                challenger_operator TEXT NOT NULL, PRIMARY KEY (chain, request))""")

    def _require_ancestor(self, tip, anchor):
        if anchor == tip:
            return
        try:
            historical = self.authority.rpc.call("getpgngoldticketplan", [tip, anchor])
        except CoreRpcError as error:
            if error.code in (-5, -8, -25):
                raise HeadChanged("The signed challenge anchor is outside the accepted branch") from error
            raise CoreObservationError("Native challenge ancestry is unavailable") from error
        _wire(type(historical) is dict and historical.get("head_hash") == tip
              and historical.get("challenge_anchor") == anchor, "exact accepted challenge ancestry")
        self.epoch.require_current(historical, tip)

    def _verify_lease(self, payload):
        anchor, owner, lease = payload["head_hash"], payload["owner"], payload["lease"]
        epoch, core = self.epoch, self.authority.rpc.call
        try:
            _script(owner)
            proof = canonical_hex(lease)
            require_scope(epoch_lease_reference(lease) == (owner, epoch.identity), "local owner-signed epoch lease")
            expiry = int.from_bytes(proof[:8], "little")
            require_scope(expiry > int(self.clock()), "live local Work lease")
            ordinal = int.from_bytes(proof[-8:], "little")
            _, round_index = epoch.locator(owner, ordinal)
            tip = core("getbestblockhash", [])
            _wire(_hash(tip), "verified Work head")
            if tip == anchor:
                epoch.require_current(core("getpgngoldticketplan", [tip]), tip)
            else:
                self._require_ancestor(tip, anchor)
            quote = core("pgnpreviewticketlane", dict(anchor=epoch.anchor, plan_witness="", round=round_index,
                                                       actor=owner, assigned_ticket=lease, expected_head=tip))
        except CoreRpcError as error:
            if error.code in (-8, -25):
                raise InvalidScope("The native Work lease was rejected") from error
            raise CoreObservationError("Native Work lease verification is unavailable") from error
        except (ValueError, TypeError) as error:
            raise InvalidScope("Invalid or expired local Work lease") from error
        _wire(type(quote) is dict and quote.get("verified_head") == tip and quote.get("anchor") == epoch.anchor
              and quote.get("genesis") == epoch.genesis and type(quote.get("verified_height")) is int
              and quote["verified_height"] >= 0 and _hash(quote.get("request_id"))
              and type(quote.get("range")) is str and quote["range"].isdigit(),
              "native late Work challenge scope")
        return quote, round_index, expiry, sha256(proof).hexdigest()

    def _fence(self, tip, expiry):
        if self.authority.rpc.call("getbestblockhash", []) != tip:
            raise HeadChanged("The Work head changed during the challenge")
        require_scope(expiry > int(self.clock()), "live local Work lease")

    @staticmethod
    def _distinct_operators(operators):
        return (operators is not None and all(_hash(operator) and operator != "0" * 64 for operator in operators)
                and operators[0] != operators[1])

    def _operator_at(self, head, script, *, auditing=False):
        try:
            decoded = self.authority.rpc.call("decodescript", [script])
            address = decoded.get("address") if type(decoded) is dict else None
            require_scope(type(address) is str and bool(address), "native signing address")
            state = self.authority.rpc.call("getpgnparticipants", [0, 1, address])
        except CoreRpcError as error:
            raise CoreObservationError("Anchored native operator membership is unavailable") from error
        _wire(type(state) is dict and state.get("genesis") == self.epoch.genesis, "native operator registry")
        if state.get("bestblockhash") != head:
            raise HeadChanged("The operator registry changed during the challenge")
        mode = state.get("admission_mode")
        _wire(mode in ("open", "registered"), "native operator admission mode")
        rows = state.get("participants")
        _wire(type(rows) is list and len(rows) <= 1, "bounded operator registry lookup")
        if not rows:
            require_scope(mode == "open", "registered native operator at the challenge head")
            # NativeAuditOperator uses the raw signing script when no alias is recorded.
            return sha256(canonical_hex(script)).hexdigest()
        member = rows[0]
        _wire(type(member) is dict and member.get("signing_script") == script, "exact operator signing script")
        require_scope(not auditing or mode == "open" or member.get("may_audit") is True,
                      "native challenger permission")
        return member.get("operator_id")

    def _expired_lease(self, request, lease_hash):
        with closing(sqlite3.connect(self.database, timeout=5)) as db:
            row = db.execute("""SELECT lease_hash FROM late_audit_lease JOIN challenges USING (chain,request)
                              WHERE chain=? AND request=? AND lease_hash<>? AND expires<=?
                              AND report IS NULL""", (self.epoch.genesis, request, lease_hash, int(self.clock()))).fetchone()
        return row[0] if row is not None else None

    def _bind(self, request, head, owner, lease_hash, expiry, *, create, superseded):
        key = self.epoch.genesis, request
        expected = head, owner, self.authority.script, lease_hash
        binding_sql = """SELECT head,owner,challenger,lease_hash,expires FROM late_audit_lease
                         WHERE (chain,request)=(?,?)"""
        operator_sql = """SELECT owner_operator,challenger_operator FROM late_audit_operator_scope
                          WHERE (chain,request)=(?,?)"""
        operators = (self._operator_at(head, owner),
                     self._operator_at(head, self.authority.script, auditing=True)) if create else None
        if operators is not None:
            require_scope(self._distinct_operators(operators), "distinct native operators")

        def bind(db):
            actual = db.execute(binding_sql, key).fetchone()
            if actual is not None and actual[:4] != expected and superseded is not None:
                require_scope(actual[3] == superseded and actual[4] is not None and actual[4] <= int(self.clock()),
                              "expired exact lease generation")
                removed = db.execute("DELETE FROM challenges WHERE chain=? AND request=? AND report IS NULL", key)
                require_scope(removed.rowcount == 1, "unsubmitted expired report")
                db.execute("DELETE FROM late_audit_operator_scope WHERE chain=? AND request=?", key)
                db.execute("DELETE FROM late_audit_lease WHERE chain=? AND request=?", key)
                actual = None
            if actual is None and operators is not None:
                db.execute("INSERT INTO late_audit_lease VALUES (?, ?, ?, ?, ?, ?, ?)", (*key, *expected, expiry))
                db.execute("INSERT INTO late_audit_operator_scope VALUES (?, ?, ?, ?)", (*key, *operators))
                actual = (*expected, expiry)
            require_scope(actual is not None and actual[:4] == expected and actual[4] in (None, expiry),
                          "exact retained lease owner and challenge head")
            stored = db.execute(operator_sql, key).fetchone()
            require_scope(self._distinct_operators(stored) and (operators is None or stored == operators),
                          "retained native operators")
        return bind

    def late_audit_challenge(self, payload):
        fields = {"kind", "head_hash", "owner", "challenger", "lease"}
        require_scope(type(payload) is dict and payload.get("kind") in ("offer", "ack"), "late challenge operation")
        offer = payload["kind"] == "offer"
        extra = {"authorization"} if offer else {"request", "count_root", "scientific_root", "ack"}
        require_scope(payload.keys() == fields | extra and _hash(payload["head_hash"]), "late challenge request fields")
        anchor, owner, challenger = payload["head_hash"], payload["owner"], payload["challenger"]
        require_scope(type(owner) is str and type(payload["lease"]) is str and len(payload["lease"]) <= 3072
                      and challenger == self.authority.script and owner != challenger, "separate enrolled challenger")
        if offer:
            _validate_signature(payload["authorization"])
            try:
                message = offer_authorization(self.epoch.genesis, payload)
            except ValueError as error:
                raise InvalidScope("Invalid owner or offer challenge") from error
            require_scope(self.authority.verify(owner, payload["authorization"], message), "owner authorization")
        quote, round_index, expiry, lease_hash = self._verify_lease(payload)
        tip = quote["verified_head"]
        request = quote["request_id"]
        packet = {"genesis": self.epoch.genesis, "head_hash": tip}
        existing = self.broker.store.pending_scope(self.epoch.genesis, request)
        superseded = self._expired_lease(request, lease_hash) if offer and anchor == tip and existing is not None else None
        require_scope(existing is None or superseded is not None
                      or (existing.head, existing.owner, existing.challenger) == (anchor, owner, challenger),
                      "current scope of the retained challenge")
        if offer and anchor != tip and existing is None:
            raise HeadChanged("A new challenge requires the current Work head")
        bind = self._bind(request, anchor, owner, lease_hash, expiry,
                          create=offer and (existing is None or superseded is not None), superseded=superseded)
        self._fence(tip, expiry)
        try:
            if offer:
                result = self.broker.offer(packet, request, owner, challenger=challenger,
                                           bind=bind, replace=superseded is not None)
            else:
                with closing(sqlite3.connect(self.database, timeout=5)) as db:
                    bind(db)
                require_scope(payload["request"] == request and _hash(payload["count_root"]) and _hash(payload["scientific_root"]),
                              "exact report acknowledgement")
                _validate_signature(payload["ack"])
                report = GoldReport(self.epoch.genesis, request, int(quote["range"]), round_index, owner,
                                    payload["count_root"], payload["scientific_root"], payload["lease"])
                result = self.broker.acknowledge(packet, report, payload["ack"])
                scope = EarlyAuditScope(self.epoch.genesis, anchor, request, owner, challenger)
                seal = scope.digest("SEAL", result["nonce"])
                result["replication_signature"] = self.authority.sign(challenger, scope.replication(seal, result["report"]))
        except ValueError as error:
            raise InvalidScope("The late challenge did not match its signed scope") from error
        self._fence(tip, expiry)
        _wire((result.get("anchor"), result.get("challenger")) == (anchor, challenger), "pinned late challenge scope")
        return {**packet, "schema": SCHEMA, "ready": True, "head_height": quote["verified_height"],
                "request": request, "challenge": result}
