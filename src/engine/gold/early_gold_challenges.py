"""Keep one pending challenge for each Gold report until native settlement."""

from contextlib import closing
from functools import lru_cache
from hashlib import sha256
from secrets import token_hex
import json
import sqlite3
from time import time

from gold_audit_proof import EarlyAuditScope, MAX_EARLY_GOLD_RECEIPTS_PER_BLOCK
from gold_chain_rules import rules_for
from gold_ticket_plan import GoldTicketPlan
from horizon_core_rpc import CoreRpcError
from horizon_gold_proof import compact
from lease_epoch import TICKET_HOUR_SECONDS, LeaseEpoch
from light_gateway import CoreObservationError, InvalidScope, _wire
from ticket_intent import _id, _script


class CoreEarlyAuditIssuer:
    """Bind challenge signing to an existing local Work key."""

    def __init__(self, rpc, wallet, chain, address=None):
        self.rpc, self.chain = rpc, chain
        if address is None:
            identity = wallet.identity()
            _wire(bool(identity), "protected Work signing key")
            self.script = identity["script"]
            _wire(bool(self._address(self.script)), "protected Work signing script decoded by Core")
            self._sign_work = wallet.sign_work
        else:
            own = wallet.call("getaddressinfo", [address], wallet=True)
            _wire(type(own) is dict and own.get("ismine") is True and type(own.get("scriptPubKey")) is str,
                  "local audit authority key")
            self.script = own["scriptPubKey"]
            self._sign_work = lambda _actor, challenge: wallet.call("signmessage", [address, challenge], wallet=True)
        self.assigned_owner = None

    @lru_cache(maxsize=128)
    def _actors(self, tip, anchor):
        state = self.rpc.call("getpgngoldticketplan", [tip, anchor])
        _wire(type(state) is dict and state.get("head_hash") == tip and state.get("challenge_anchor") == anchor,
              "branch-scoped Gold ticket roster")
        plan = GoldTicketPlan.from_hex(state["plan"])
        epoch = LeaseEpoch.from_core(state, self.chain)
        return frozenset(plan.actors), frozenset(epoch.issuers if epoch is not None else ())

    def authorize(self, scope, head, *, assigned=False):
        if scope.chain != self.chain or scope.owner == scope.challenger:
            return False
        if rules_for(self.chain).open_audits:
            # Issuer-free chains enroll nobody: any node but the miner may open the audit, and Core
            # checks the beacon anchor and the two drawn auditors when the receipt enters a block.
            return True
        try:
            actors, epoch_issuers = self._actors(head["head_hash"], scope.head)
        except CoreRpcError as error:
            if error.code == -25 and str(error) == "Audit challenge is outside the accepted chain":
                return False
            raise CoreObservationError("Early audit roster unavailable on this branch") from error
        except (KeyError, OSError, RuntimeError, ValueError) as error:
            raise CoreObservationError("Early audit roster unavailable on this branch") from error
        if scope.challenger not in actors and scope.challenger not in epoch_issuers:
            return False
        return (assigned or (scope.challenger in actors and scope.owner in actors)
                or (self.assigned_owner is not None and self.assigned_owner(scope)))

    def sign(self, actor, challenge):
        if actor != self.script:
            raise InvalidScope("This Core does not hold the selected audit authority")
        try:
            return self._sign_work(actor, challenge)
        except (OSError, RuntimeError, ValueError) as error:
            raise CoreObservationError("Local audit authority cannot sign the challenge") from error

    @lru_cache(maxsize=512)
    def _address(self, actor):
        return self.rpc.call("decodescript", [actor]).get("address")

    @lru_cache(maxsize=512)
    def operator_id(self, tip, actor):
        address = self._address(actor)
        _wire(bool(address), "audit operator signing address")
        state = self.rpc.call("getpgnparticipants", [0, 1, address])
        _wire(type(state) is dict and state.get("bestblockhash") == tip
              and state.get("genesis") == self.chain, "audit operator membership at the current tip")
        rows = state.get("participants")
        _wire(type(rows) is list and len(rows) <= 1, "bounded audit operator membership")
        if not rows:
            return sha256(bytes.fromhex(actor)).hexdigest()
        member = rows[0]
        _wire(type(member) is dict and member.get("signing_script") == actor, "exact audit operator script")
        return _id(member["operator_id"])[::-1].hex()

    def verify(self, actor, signature, challenge):
        try:
            address = self._address(actor)
            return bool(address) and self.rpc.call("verifymessage", [address, signature, challenge]) is True
        except (OSError, RuntimeError, ValueError) as error:
            raise CoreObservationError("Core could not verify the early audit signature") from error


def add_audit_relaunch(db):
    """The auditors' own clock for a ticket already in a block; the ticket's hour (audit_deadline) never moves."""
    if "audit_relaunch" not in {column[1] for column in db.execute("PRAGMA table_info(challenges)")}:
        db.execute("ALTER TABLE challenges ADD COLUMN audit_relaunch INTEGER")


def ticket_hour_end(db, chain, request, owner):
    """E: one hour after the ticket's issue, on its issuer's clock. None when this node did not issue it.

    E is fixed at issuance: it does not move when the report arrives, when audits restart, at a restart,
    or on another node (which receives it from the issuer).
    """
    if db.execute("SELECT 1 FROM sqlite_master WHERE type='table' AND name='work_epoch_leases'").fetchone() is None:
        return None
    row = db.execute("""SELECT issued_time FROM work_epoch_leases WHERE genesis=? AND request_id=? AND owner=?
                        AND issued_time IS NOT NULL""", (chain, request, owner)).fetchone()
    return row[0] + TICKET_HOUR_SECONDS if row is not None and type(row[0]) is int and row[0] > 0 else None


class ChallengeStore:
    def __init__(self, database):
        self.database = database
        with closing(sqlite3.connect(database)) as db, db:
            db.execute("BEGIN IMMEDIATE")
            db.execute("""CREATE TABLE IF NOT EXISTS challenges (
                chain TEXT NOT NULL, request TEXT NOT NULL, head TEXT NOT NULL,
                owner TEXT NOT NULL, challenger TEXT NOT NULL, nonce TEXT NOT NULL, report TEXT,
                pledge TEXT, receipt BLOB, verified_auditors TEXT,
                PRIMARY KEY (chain, request))""")
            columns = {column[1] for column in db.execute("PRAGMA table_info(challenges)")}
            if "verified_auditors" not in columns:
                db.execute("ALTER TABLE challenges ADD COLUMN verified_auditors TEXT")
            if "audit_deadline" not in columns:
                db.execute("ALTER TABLE challenges ADD COLUMN audit_deadline INTEGER")
            add_audit_relaunch(db)
            db.execute("""CREATE INDEX IF NOT EXISTS challenges_audit_deadline
                ON challenges(chain,audit_deadline) WHERE report IS NOT NULL AND receipt IS NULL""")

    @staticmethod
    def _fix_hour(db, scope, deadline=None):
        """Set the ticket's single deadline once; an existing one is never moved."""
        if deadline is None:
            deadline = ticket_hour_end(db, scope.chain, scope.request, scope.owner)
        if deadline is None:
            # Not issued here and not given by the issuer (an older peer): the pledge is offered at issuance.
            deadline = int(time()) + TICKET_HOUR_SECONDS
        db.execute("UPDATE challenges SET audit_deadline=? WHERE chain=? AND request=? AND audit_deadline IS NULL",
                   (deadline, scope.chain, scope.request))

    def ticket_deadline(self, chain, request):
        with closing(sqlite3.connect(self.database)) as db:
            row = db.execute("SELECT audit_deadline FROM challenges WHERE chain=? AND request=?", (chain, request)).fetchone()
        return row[0] if row is not None and type(row[0]) is int else None

    def reports_in_block(self, chain, requests, *, closed_before=None):
        """Reports past their hour whose ticket already gave a block: their other Golds are still being audited.

        With closed_before, return only those whose hour ended before it: their miner never filed the final receipt."""
        if not requests:
            return set()
        marks = ",".join("?" for _ in requests)
        closed = "" if closed_before is None else " AND audit_deadline<=?"
        values = (chain, *requests) + (() if closed_before is None else (int(closed_before),))
        with closing(sqlite3.connect(self.database)) as db:
            return {row[0] for row in db.execute(f"""SELECT request FROM challenges WHERE chain=? AND receipt IS NULL
                AND report IS NOT NULL AND audit_relaunch IS NOT NULL AND request IN ({marks}){closed}""", values)}

    def issue(self, scope, sign, *, replicate=None):
        with closing(sqlite3.connect(self.database)) as db, db:
            db.execute("""INSERT OR IGNORE INTO challenges (chain,request,head,owner,challenger,nonce)
                          VALUES (?,?,?,?,?,?)""",
                       (scope.chain, scope.request, scope.head, scope.owner, scope.challenger, token_hex(32)))
            nonce, _, pledge = self._record(db, scope)
            self._fix_hour(db, scope)
        seal = scope.digest("SEAL", nonce)
        if pledge is None:
            pledged = sign(scope.pledge(seal))
            with closing(sqlite3.connect(self.database)) as db, db:
                db.execute("""UPDATE challenges SET pledge=? WHERE chain=? AND request=? AND nonce=?
                              AND pledge IS NULL""", (pledged, scope.chain, scope.request, nonce))
                actual, _, pledge = self._record(db, scope)
                if actual != nonce:
                    raise ValueError("The challenge changed while sealing the pledge")
        if replicate is not None:
            replicate(nonce, pledge)
        return seal, pledge

    def pending_scope(self, chain, request):
        with closing(sqlite3.connect(self.database)) as db:
            row = db.execute("""SELECT head,owner,challenger FROM challenges
                                WHERE chain=? AND request=?""", (chain, request)).fetchone()
        return EarlyAuditScope(chain, row[0], request, row[1], row[2]) if row else None

    def report_deadlines(self, chain, requests):
        if not requests:
            return {}
        marks = ",".join("?" for _ in requests)
        with closing(sqlite3.connect(self.database)) as db:
            return dict(db.execute(f"""SELECT request,audit_deadline FROM challenges
                WHERE chain=? AND receipt IS NULL AND audit_deadline IS NOT NULL AND request IN ({marks})""",
                                   (chain, *requests)))

    def retain_pledge(self, scope, nonce, pledge, verify, *, bind=None, deadline=None):
        seal = scope.digest("SEAL", nonce)
        if not verify(pledge, scope.pledge(seal)):
            raise ValueError("Challenger pledge is invalid")
        with closing(sqlite3.connect(self.database)) as db, db:
            db.execute("BEGIN IMMEDIATE")
            if bind is not None:
                bind(db)
            db.execute("INSERT OR IGNORE INTO challenges (chain,request,head,owner,challenger,nonce,pledge) VALUES (?,?,?,?,?,?,?)",
                       (scope.chain, scope.request, scope.head, scope.owner, scope.challenger, nonce, pledge))
            if self._record(db, scope)[0] != nonce:
                raise ValueError("Replica already holds a different challenge")
            db.execute("""UPDATE challenges SET pledge=? WHERE chain=? AND request=? AND pledge IS NULL""",
                       (pledge, scope.chain, scope.request))
            self._fix_hour(db, scope, deadline)

    def reveal(self, scope, report, signature, verify):
        with closing(sqlite3.connect(self.database)) as db, db:
            nonce, _, _ = self._record(db, scope)
            seal = scope.digest("SEAL", nonce)
            if not verify(signature, scope.acknowledgement(seal, report)):
                raise ValueError("Owner acknowledgement is invalid")
            db.execute("BEGIN IMMEDIATE")
            current, accepted, _ = self._record(db, scope)
            if current != nonce:
                raise ValueError("The challenge changed during acknowledgement")
            if accepted is not None and accepted != report:
                raise ValueError("This ticket already acknowledged a different report")
            # The report does not move the ticket's hour, and it cannot arrive after it.
            self._fix_hour(db, scope)
            if accepted is None and db.execute("""SELECT audit_deadline<=? FROM challenges
                    WHERE chain=? AND request=?""", (int(time()), scope.chain, scope.request)).fetchone()[0]:
                raise ValueError("The ticket's hour ended before its report")
            db.execute("""UPDATE challenges SET report=? WHERE chain=? AND request=? AND report IS NULL""",
                       (report, scope.chain, scope.request))
        return nonce

    def retain_replica(self, scope, nonce, report, owner_signature, issuer_signature, verify_owner, verify_issuer, *,
                       bind=None, deadline=None):
        seal = scope.digest("SEAL", nonce)
        if not verify_owner(owner_signature, scope.acknowledgement(seal, report)):
            raise ValueError("Owner acknowledgement is invalid")
        if not verify_issuer(issuer_signature, scope.replication(seal, report)):
            raise ValueError("Challenger replication signature is invalid")
        with closing(sqlite3.connect(self.database)) as db, db:
            db.execute("BEGIN IMMEDIATE")
            if bind is not None:
                bind(db)
            db.execute("""INSERT OR IGNORE INTO challenges
                (chain,request,head,owner,challenger,nonce,report) VALUES (?,?,?,?,?,?,?)""",
                (scope.chain, scope.request, scope.head, scope.owner, scope.challenger, nonce, report))
            existing_nonce, existing_report, _ = self._record(db, scope)
            if existing_nonce != nonce or (existing_report is not None and existing_report != report):
                raise ValueError("Replica already has a different challenge or report")
            if existing_report is None:
                db.execute("UPDATE challenges SET report=? WHERE chain=? AND request=?",
                           (report, scope.chain, scope.request))
            # The issuer's hour, as the issuer fixed it; it never moves on this node either.
            self._fix_hour(db, scope, deadline)

    def reveal_after_replica(self, scope, report, owner_signature, verify_owner, sign_issuer, replicate):
        nonce = self.reveal(scope, report, owner_signature, verify_owner)
        attestation = sign_issuer(scope.replication(scope.digest("SEAL", nonce), report))
        replicate(nonce, attestation)
        return nonce

    def receipt_context(self, scope, report):
        with closing(sqlite3.connect(self.database)) as db:
            nonce, accepted, pledge = self._record(db, scope)
        if accepted != report or not pledge:
            raise ValueError("The audit has no acknowledged challenge")
        return nonce, pledge

    def retain_receipt(self, scope, report, receipt, auditors):
        verified = json.dumps(auditors, separators=(",", ":"))
        with closing(sqlite3.connect(self.database)) as db, db:
            updated = db.execute("""UPDATE challenges SET receipt=?, verified_auditors=?
                       WHERE chain=? AND request=? AND head=? AND owner=? AND challenger=? AND report=?
                       AND (receipt IS NULL OR receipt=?) AND (verified_auditors IS NULL OR verified_auditors=?)""",
                       (receipt, verified, scope.chain, scope.request, scope.head, scope.owner, scope.challenger,
                        report, receipt, verified)).rowcount
            if updated != 1:
                raise ValueError("The verified receipt differs from the active audit")

    def receipt_auditors(self, chain, scopes):
        if not scopes:
            return {}
        with closing(sqlite3.connect(self.database)) as db:
            rows = db.execute("""SELECT c.request, c.verified_auditors FROM json_each(?) q
                       JOIN challenges c ON c.chain=? AND c.request=json_extract(q.value,'$[0]')
                           AND c.report=json_extract(q.value,'$[1]') AND c.head=json_extract(q.value,'$[2]')
                       WHERE c.receipt IS NOT NULL AND c.verified_auditors IS NOT NULL""",
                       (json.dumps(scopes, separators=(",", ":")), chain)).fetchall()
        return {request: json.loads(auditors) for request, auditors in rows}

    def ready_receipts(self, chain, preferred=None):
        with closing(sqlite3.connect(self.database)) as db:
            rows = db.execute("""SELECT head,request,owner,challenger,receipt FROM challenges
                    WHERE chain=? AND receipt IS NOT NULL ORDER BY (request=?) DESC, rowid LIMIT 2500""",
                              (chain, preferred)).fetchall()
        return [(EarlyAuditScope(chain, anchor, request, owner, challenger), receipt)
                for anchor, request, owner, challenger, receipt in rows]

    def active_reports(self, chain, request=None):
        with closing(sqlite3.connect(self.database)) as db:
            query = """SELECT head,request,owner,report,receipt IS NOT NULL FROM challenges
                       WHERE chain=? AND report IS NOT NULL"""
            params = (chain,)
            if request is not None:
                query += " AND request=?"
                params += (request,)
            return db.execute(query + " ORDER BY rowid", params).fetchall()

    def retire_settled(self, scope, report):
        """Discard the exact dialogue identified by an accepted native receipt."""
        with closing(sqlite3.connect(self.database)) as db, db:
            db.execute("PRAGMA secure_delete=ON")
            db.execute("""DELETE FROM challenges
                          WHERE chain=? AND request=? AND head=? AND owner=? AND challenger=? AND report=?""",
                       (scope.chain, scope.request, scope.head, scope.owner, scope.challenger, report))

    @staticmethod
    def _record(db, scope):
        row = db.execute("""SELECT head,owner,challenger,nonce,report,pledge FROM challenges
                            WHERE chain=? AND request=?""", (scope.chain, scope.request)).fetchone()
        if row is None or row[:3] != (scope.head, scope.owner, scope.challenger):
            raise ValueError("This ticket already belongs to another challenge scope")
        return row[3:]


class EarlyGoldChallengeBroker:
    """Put the pledge in the ticket response and open it on signed report submission."""

    def __init__(self, store, issuer, sign, verify, authorize, *, mirror_pledge=None, mirror_report=None,
                 mirror_receipt=None):
        self.store, self.issuer = store, issuer
        self.sign, self.verify, self.authorize = sign, verify, authorize
        self.mirror_pledge, self.mirror_report = mirror_pledge, mirror_report
        self.mirror_receipt = mirror_receipt

    def offer(self, head, request, owner, *, ticket=None, challenger=None):
        chain, tip = head["genesis"], head["head_hash"]
        scope = self.store.pending_scope(chain, request)
        if scope is None:
            challenger = self.issuer if challenger is None else challenger
            if owner == challenger:
                raise CoreObservationError("This gateway needs another authority for this miner")
            scope = EarlyAuditScope(chain, tip, request, owner, challenger)
        elif challenger is not None and scope.challenger != challenger:
            raise InvalidScope("The ticket belongs to a different Work signing key")
        if scope.owner != owner or not self.authorize(scope, head):
            raise InvalidScope("The early audit pledge is outside its authorized ticket scope")
        sign = lambda value: self.sign(scope.challenger, value)
        mirror = None
        if self.mirror_pledge is not None and scope.challenger == self.issuer:
            # The other node keeps the ticket's hour exactly as this issuer fixed it.
            hour = lambda: self.store.ticket_deadline(scope.chain, scope.request)
            if ticket is None:
                mirror = lambda nonce, pledge: self.mirror_pledge(scope, nonce, pledge, deadline=hour())
            else:
                mirror = lambda nonce, pledge: self.mirror_pledge(scope, nonce, pledge, ticket=ticket, deadline=hour())
        seal, pledge = self.store.issue(scope, sign, replicate=mirror)
        return {"anchor": scope.head, "challenger": scope.challenger, "seal": seal, "pledge": pledge}

    def acknowledge(self, head, claim, signature):
        scope = self.store.pending_scope(head["genesis"], claim.request)
        if scope is None or scope.owner != claim.owner or not self.authorize(scope, head):
            raise InvalidScope("The report has no authorized early audit pledge")
        identity = claim.identity[::-1].hex()
        verify = lambda sig, value: self.verify(scope.owner, sig, value)
        if self.mirror_report is not None and scope.challenger == self.issuer:
            sign = lambda value: self.sign(scope.challenger, value)
            mirror = lambda nonce, proof: self.mirror_report(
                scope, identity, nonce, signature, proof, deadline=self.store.ticket_deadline(scope.chain, scope.request))
            nonce = self.store.reveal_after_replica(scope, identity, signature, verify, sign, mirror)
        else:
            nonce = self.store.reveal(scope, identity, signature, verify)
        return {"anchor": scope.head, "challenger": scope.challenger, "nonce": nonce, "report": identity}

    def complete(self, head, request, report, claim, opening, answers, verify_receipt, *, replicate=True):
        scope = self.store.pending_scope(head["genesis"], request)
        if scope is None or not self.authorize(scope, head):
            raise InvalidScope("The receipt has no authorized early audit pledge")
        actors = tuple(answer["actor"] for answer in answers)
        nonce, pledge = self.store.receipt_context(scope, report)
        admitted = verify_receipt([scope.head, claim, scope.challenger, nonce, pledge, opening, answers])
        if (type(admitted) is not dict or admitted.get("request_id") != request
                or admitted.get("report_id") != report or admitted.get("challenge_anchor") != scope.head
                or admitted.get("head_hash") != head["head_hash"]
                or admitted.get("compact_counts_opening_verified") is not True
                or admitted.get("answers_verified") is not True):
            raise InvalidScope("Core did not verify the complete early Gold audit")
        encoded = admitted.get("receipt_hex")
        if type(encoded) is not str or not 0 < len(encoded) <= 16384:
            raise InvalidScope("Core did not return a bounded early Gold receipt")
        try:
            receipt = bytes.fromhex(encoded)
        except ValueError as error:
            raise InvalidScope("Core returned an invalid early Gold receipt") from error
        if receipt.hex() != encoded:
            raise InvalidScope("Core returned a noncanonical early Gold receipt")
        self.store.retain_receipt(scope, report, receipt, actors)
        if replicate and self.mirror_receipt is not None and scope.challenger == self.issuer:
            self.mirror_receipt(head["head_hash"], dict(request_id=request, report_id=report,
                                                       claim=claim, opening=opening, answers=answers))
        return encoded

    def collect(self, head, winner, max_bytes):
        tag = b"PGN-EARLY-BATCH-1"
        selected, size = [], 0
        for scope, receipt in self.store.ready_receipts(head["genesis"]):
            if len(selected) == MAX_EARLY_GOLD_RECEIPTS_PER_BLOCK:
                break
            if scope.request == winner or not self.authorize(scope, head):
                continue
            framed = compact(len(receipt)) + receipt
            if len(tag) + len(compact(len(selected) + 1)) + size + len(framed) > max_bytes:
                continue
            selected.append((_id(scope.request), receipt, framed))
            size += len(framed)
        if not selected:
            return None
        if len(selected) == 1:
            return selected[0][1].hex()
        selected.sort(key=lambda entry: entry[0])
        return (tag + compact(len(selected)) + b"".join(entry[2] for entry in selected)).hex()
