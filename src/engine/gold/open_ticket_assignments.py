"""Allocate the issuer's exclusive native ranges to authenticated wallet requests."""

from base64 import b64decode
from contextlib import closing
from secrets import token_hex
import sqlite3
from struct import pack
from time import time

from horizon_gold_proof import canonical_hex, compact
from light_gateway import CoreObservationError, InvalidScope, _hash, _uint, _validate_signature, _wire
from ticket_intent import _script, assigned_ticket_challenge, early_ticket_challenge


class OpenTicketAssignments:
    def __init__(self, database, issuer, *, clock=time):
        self.database, self.issuer, self.clock = database, issuer, clock
        with closing(sqlite3.connect(database)) as db, db:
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

    @staticmethod
    def mark_submitted(db, genesis, request):
        for table in ("open_gold_tickets", "replica_gold_tickets"):
            db.execute(f"UPDATE {table} SET submitted=1 WHERE genesis=? AND request_id=? AND submitted=0",
                       (genesis, request))

    def close_submitted(self, genesis, request):
        with closing(sqlite3.connect(self.database)) as db, db:
            self.mark_submitted(db, genesis, request)

    def public_deadlines(self, genesis, requests):
        if not requests:
            return {}
        placeholders = ",".join("?" for _ in requests)
        register = {}
        try:
            with closing(sqlite3.connect(self.database)) as db, db:
                for table in ("open_gold_tickets", "replica_gold_tickets"):
                    rows = db.execute(f"""SELECT request_id,owner,expires FROM {table}
                        WHERE genesis=? AND request_id IN ({placeholders})""", (genesis, *requests))
                    for request, owner, expires in rows:
                        register.setdefault((request, owner), expires)
        except sqlite3.Error as error:
            raise CoreObservationError("Ticket deadlines are temporarily unavailable") from error
        return register

    def assigned_owner(self, scope, *, for_attestation=False):
        with closing(sqlite3.connect(self.database)) as db:
            lease = self._read(db, scope.chain, scope.request)
            if lease is None or lease[0] != scope.owner:
                return False
            if for_attestation or lease[2] > int(self.clock()):
                return True
            return db.execute("""SELECT 1 FROM challenges c WHERE c.chain=? AND c.request=?
               AND c.owner=? AND c.report IS NOT NULL UNION ALL
               SELECT 1 FROM compact_gold_reports r WHERE r.genesis=? AND r.request_id=? AND r.actor_script=?
               LIMIT 1""", (scope.chain, scope.request, scope.owner)*2).fetchone() is not None

    @staticmethod
    def _read(db, genesis, request):
        return db.execute("""SELECT owner,proof,expires FROM open_gold_tickets
                             WHERE genesis=? AND request_id=? UNION ALL
                             SELECT owner,proof,expires FROM replica_gold_tickets
                             WHERE genesis=? AND request_id=? LIMIT 1""", (genesis, request)*2).fetchone()

    def verify_replica(self, gateway, head, scope, ticket):
        if (type(ticket) is not dict or ticket.keys() != {"anchor", "round", "proof"}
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
        deadline = int.from_bytes(encoded[:8], "little")
        return deadline

    def retain_replica(self, db, scope, ticket, deadline):
        key = scope.chain, scope.request
        current = db.execute("""SELECT owner,issuer,expires,proof,submitted FROM replica_gold_tickets
                               WHERE genesis=? AND request_id=?""", key).fetchone()
        replacement = scope.owner, scope.challenger, deadline, ticket["proof"]
        if current is not None and current[:4] == replacement:
            return
        now = int(self.clock())
        if deadline <= now:
            raise InvalidScope("Replica ticket lease already expired")
        if current is not None:
            if current[1] != scope.challenger or current[2] > now:
                raise InvalidScope("Replica ticket conflicts with an active lease")
            submitted = db.execute("""SELECT 1 FROM challenges WHERE chain=? AND request=? AND report IS NOT NULL
                UNION ALL SELECT 1 FROM compact_gold_reports WHERE genesis=? AND request_id=? LIMIT 1""",
                                   key*2).fetchone()
            if current[4] or submitted:
                raise InvalidScope("Replica cannot replace a lease with a submitted report")
            db.execute("DELETE FROM challenges WHERE chain=? AND request=? AND owner=? AND challenger=? AND report IS NULL",
                       (*key, current[0], current[1]))
        db.execute("""INSERT INTO replica_gold_tickets (genesis,request_id,owner,issuer,expires,proof)
                   VALUES (?,?,?,?,?,?)
                   ON CONFLICT(genesis,request_id) DO UPDATE SET owner=excluded.owner,issuer=excluded.issuer,
                       expires=excluded.expires,proof=excluded.proof""", (*key, *replacement))

    def require_current(self, db, claim, *, early):
        local = self._read(db, claim.chain, claim.request)
        if local is None:
            return
        if local[:2] != (claim.owner, claim.assigned_ticket):
            raise InvalidScope("The ticket was reissued to a different lease")
        if local[2] <= int(self.clock()):
            report = db.execute("""SELECT 1 FROM compact_gold_reports
                                 WHERE genesis=? AND request_id=? AND actor_script=?""",
                                (claim.chain, claim.request, claim.owner)).fetchone()
            acknowledged = early and db.execute("""SELECT 1 FROM challenges
                WHERE chain=? AND request=? AND owner=? AND report=?""",
                (claim.chain, claim.request, claim.owner, claim.identity[::-1].hex())).fetchone()
            if not (report or acknowledged):
                raise InvalidScope("The ticket lease expired before the report was submitted")

    def accept(self, gateway, head, anchor, owner, client_round, authorization):
        signer = self.issuer
        _validate_signature(authorization)
        tip = head["head_hash"]
        challenge = early_ticket_challenge(gateway.genesis, anchor, client_round, tip, owner)
        if not signer.verify(owner, authorization, challenge):
            raise InvalidScope("The wallet did not authorize a new ticket")
        plan, _ = gateway.gold_plan_at(head)
        if plan["anchor"] != anchor:
            raise InvalidScope("The requested ticket plan is no longer active")
        owner_address = gateway._call("decodescript", [owner]).get("address")
        _wire(isinstance(owner_address, str) and bool(owner_address), "assigned wallet address")
        policy = gateway._call("getpgnticketrequest", [owner_address, owner_address, None, tip])
        duration = policy.get("lease_seconds")
        _wire(type(duration) is int and duration > 0, "native ticket lease duration")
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
                    started = db.execute(f"""SELECT 1 FROM open_gold_tickets t
                        WHERE t.genesis=? AND t.anchor=? AND t.owner=? AND t.client_round=? AND ({reported})""",
                                         key).fetchone()
                    if existing[2] > now or started:
                        return existing[0], existing[1]
                expired = db.execute(f"""SELECT issuer_round,request_id,owner FROM open_gold_tickets t
                    WHERE t.genesis=? AND t.anchor=? AND t.issuer=? AND t.submitted=0
                    AND t.expires<=? AND NOT ({reported})
                    ORDER BY issuer_round LIMIT 1""", (*issuer_scope, now)).fetchone() if existing is None else (
                        existing[0], existing[3], owner)
                if expired:
                    round_index, previous_request, previous_owner = expired
                    if challenges is not None:
                        db.execute("""DELETE FROM challenges WHERE chain=? AND request=? AND owner=?
                                      AND challenger=? AND report IS NULL""",
                                   (gateway.genesis, previous_request, previous_owner, signer.script))
                    db.execute("DELETE FROM open_gold_tickets WHERE genesis=? AND anchor=? AND issuer=? AND issuer_round=?",
                               (*issuer_scope,round_index))
                else:
                    round_index, = db.execute("""SELECT coalesce(max(issuer_round)+1,0) FROM open_gold_tickets
                        WHERE genesis=? AND anchor=? AND issuer=?""", issuer_scope).fetchone()
                args = [anchor,"",signer.script,round_index] + [None]*6 + [tip]
                work = gateway._call("pgnpreviewticketlane", args)
                _wire(type(work) is dict and work.get("verified_head") == tip, "exclusive native issuer ticket")
                request_id = work["request_id"]
                generation, deadline = token_hex(16), now + duration
                message = assigned_ticket_challenge(gateway.genesis,anchor,request_id,int(work["range"]),
                                                    owner,signer.script,generation,deadline)
                signature = b64decode(signer.sign(signer.script,message),validate=True)
                wire = pack("<Q", deadline) + _script(signer.script) + bytes.fromhex(generation)
                proof = (wire + compact(len(signature)) + signature).hex()
                db.execute("""INSERT INTO open_gold_tickets (genesis,anchor,issuer,owner,client_round,issuer_round,
                           request_id,expires,proof) VALUES (?,?,?,?,?,?,?,?,?)""",
                           (gateway.genesis,anchor,signer.script,owner,client_round,round_index,request_id,deadline,proof))
        except sqlite3.Error as error:
            raise CoreObservationError("Ticket assignments are temporarily unavailable") from error
        return round_index, proof
