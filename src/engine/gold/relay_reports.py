"""Work reports and compact audit offers carried by the neighbour relay (plan 81, section 16).

Three kinds of piece, registered with NeighbourRelay.add_kind:
  report  a signed compact Gold report: the exact payload a miner gives the
          planned-report route (PlannedGoldSettlement.stage_report). Its owner
          signs it on one parent, so a report is current while that parent is
          this node's head.
  audit   a signed compact audit offer: the job and the report owner's signature
          the compact-audit-offer route takes (CompactAuditRelay.offer). The
          signature covers the job and its seed block, not the head, so the same
          offer keeps the same piece id from one block to the next.
  rosette one near miss (Silver, Bronze or Rust) of an audited range, with its
          proof: the claim its finder staged (CompactGoldRosettes.stage). Every
          node keeps it until a Gold block pays it, so the next Gold of any
          miner carries the near misses of all of them (Robert, 17 Dec 2026).

verify runs the checks of the gateway path on the piece, without storing it:
  report  stage_report: exact fields and signatures, the planned work at the
          signed parent (pgnpreviewticketlane), the owner's signature over
          GoldReport.challenge(parent), the ticket lease (require_current) and,
          on the node that holds the early audit pledge, the owner's
          acknowledgement and the ticket's hour.
  audit   CompactAuditRelay.offer: exact job, canonical report and seed
          (_inclusion), owner and centile profile, replacement roster, and the
          owner's signature (CompactAuditRelay._verify).
  rosette the claim is exact, and this node's own Core verifies it at its head
          (getpgnrosetteclaims). Nothing in it is signed, so a refusal is judged
          forged only once the audit it names is buried: before, this node may
          lack the block that carries the audit, or be on another branch.
Verdicts: True valid; False malformed, foreign chain or bad signature (strike);
None cannot judge now (unknown head or block, no inclusion yet); STALE out of
time (older head, ticket hour or audit window over), refused without a strike.

deliver hands the piece to the gateway route itself (planned_report,
compact_audit_offer): the store accepts it only through the full gateway path.
"""

from collections import OrderedDict, deque
from contextlib import closing
from hashlib import sha256
import json
import sqlite3
from threading import Lock
from time import monotonic, time

from compact_gold_batches import audited_reports
from compact_gold_rosettes import claim_position, claim_wire_key
from gold_audit_proof import GoldReport
from gold_chain_rules import rules_for
from horizon_gold_proof import canonical_hex
from relay_open_audits import SETTLE_DEPTH
from self_reservations import SelfReservation
from light_gateway import (ActorOrRoundNotAssigned, CoreObservationError, DECIMAL, HeadChanged, InvalidScope, SCRIPT,
                           TicketPlanInactive, _hash, _validate_signature)
from work_relay import MAX_PIECE, STALE


REPORT = "report"
AUDIT = "audit"
ROSETTE = "rosette"
EARLY_ROSETTE = "early-rosette"
MAX_REPORT_BYTES = MAX_PIECE   # the relay's own piece limit, well under the Core's 64 KB frame
MAX_AUDIT_BYTES = MAX_PIECE
HELD_REPORTS = 1024            # reports remembered for announcement, newest kept
HELD_AUDITS = 512              # open audit offers announced per sweep, newest first
ROSETTE_DOMAIN = b"PGN/RELAY-ROSETTE/1\0"
MAX_ROSETTE_BYTES = MAX_PIECE  # measured on chain 551f12d3: 4 KB each
HELD_ROSETTES = 1024           # unpaid near misses announced per sweep: the oldest and the newest (a block carries about 100)
ROSETTE_CHECKS = 600           # neighbours' near misses this node's Core verifies per minute at most
HELD_EARLY_ROSETTES = 512      # near misses waiting for their audit announced per sweep, the newest
ROSETTE_REANNOUNCE = 60.0      # seconds between two announcements of the same waiting near misses
REPORT_SCOPE = frozenset({"anchor", "actor_script", "round", "head_hash"})
REPORT_ROOTS = frozenset({"count_root", "scientific_root", "signature"})


def _canonical(item):
    return json.dumps(item, sort_keys=True, separators=(",", ":"), ensure_ascii=True).encode("ascii")


def _decode(data, keys, limit):
    """The JSON object of a piece; ValueError unless it is exact, canonical and bounded."""
    raw = bytes(data)
    if not 0 < len(raw) <= limit:
        raise ValueError("Piece size out of bounds")
    try:
        item = json.loads(raw.decode("ascii"))
    except (UnicodeError, RecursionError) as error:
        raise ValueError("Malformed piece") from error
    if type(item) is not dict or item.keys() != keys or type(item.get("genesis")) is not str:
        raise ValueError("Malformed piece")
    if raw != _canonical(item):
        raise ValueError("Piece is not canonical")
    return item


def encode_report(genesis, payload):
    return _canonical({"genesis": genesis, "report": payload})


def decode_report(data):
    """(genesis, payload) of a report piece; ValueError when malformed."""
    item = _decode(data, {"genesis", "report"}, MAX_REPORT_BYTES)
    if type(item["report"]) is not dict:
        raise ValueError("Malformed report piece")
    return item["genesis"], item["report"]


def encode_audit(genesis, job, signature):
    return _canonical({"genesis": genesis, "job": job, "signature": signature})


def decode_audit(data):
    """(genesis, job, signature) of an audit piece; ValueError when malformed."""
    item = _decode(data, {"genesis", "job", "signature"}, MAX_AUDIT_BYTES)
    return item["genesis"], item["job"], item["signature"]


def encode_rosette(genesis, entry):
    return ROSETTE_DOMAIN + canonical_hex(genesis, 32) + entry


def decode_rosette(data):
    """(genesis, claim) of a rosette piece; ValueError unless it holds exactly one canonical claim."""
    raw = bytes(data)
    start = len(ROSETTE_DOMAIN) + 32
    if not start < len(raw) <= MAX_ROSETTE_BYTES or not raw.startswith(ROSETTE_DOMAIN):
        raise ValueError("Malformed rosette piece")
    claim_position(raw[start:])
    return raw[len(ROSETTE_DOMAIN):start].hex(), raw[start:]


def early_pledges(gateway):
    """Reports carry the owner's early acknowledgement only where tickets give an early audit pledge:
    never on an issuer-free chain (PlannedWorkGateway.early_pledges)."""
    return getattr(gateway, "early_pledges", gateway.early_audit_challenges is not None)


def head_verdict(gateway, head_hash):
    """True when head_hash is this node's ready head; None when the block is unknown here or ahead of
    this node (checked again later); STALE when it is a known block that is no longer the head."""
    head = gateway._head()
    if not head["ready"]:
        return None
    if head_hash == head["head_hash"]:
        return True
    try:
        header = gateway._call("getblockheader", [head_hash])
    except (CoreObservationError, OSError, RuntimeError, ValueError):
        return None
    if type(header) is not dict or header.get("hash", head_hash) != head_hash:
        return None
    height = header.get("height")
    if type(height) is not int or height > head["head_height"]:
        return None
    return STALE


def audit_job_exact(job):
    """The job checks of CompactAuditRelay.offer, unchanged."""
    hashes = {"request_id", "report_block", "seed_block"}
    required = hashes | {"slot", "auditor", "salts", "start", "end"}
    early = type(job) is dict and job.get("early") is True
    available = type(job) is dict and job.get("open") is True and job.get("reassign") is True
    return not (type(job) is not dict or not required <= job.keys() or job.keys() - required - {"reassign", "early", "open"}
                or ("early" in job and not early)
                or ("open" in job and not available)
                or ("reassign" in job and job["reassign"] is not True)
                or any(not _hash(job[key]) for key in hashes)
                or type(job["slot"]) is not int or job["slot"] not in (0, 1)
                or type(job["auditor"]) is not str or not SCRIPT.fullmatch(job["auditor"])
                or any(type(job[key]) is not str or len(job[key]) > 29 or not DECIMAL.fullmatch(job[key])
                       for key in ("start", "end"))
                or int(job["start"]) >= int(job["end"])
                or type(job["salts"]) is not list or len(job["salts"]) not in ((0,) if early else (4, 5))
                or not all(map(_hash, job["salts"])))


class ReportKind:
    """Signed compact Gold reports (the planned-report route, archive-free Gold)."""

    name = REPORT

    def __init__(self, gateway, *, clock=time):
        self.gateway, self.clock = gateway, clock
        self._held = {}  # canonical piece -> head_hash it was signed on
        self._lock = Lock()
        self._identities = OrderedDict()  # piece digest -> identity of the report verify accepted (wake_keys)

    def wake_keys(self, data):
        """Waits for nothing relayed (its block); brings its miner and, once verified, its identity: the takes of
        its audits wait for it (WorkRelay's keyed wake)."""
        _, payload = decode_report(data)
        identity = self._identities.get(sha256(data).digest())
        return (), {("owner", payload["actor_script"])} | ({("report", identity)} if identity else set())

    # ------------------------------------------------------------ the gateway's checks
    def _fields(self):
        fields = set(REPORT_SCOPE | REPORT_ROOTS)
        if early_pledges(self.gateway):
            fields.add("early_ack")
        return fields

    def _exact(self, payload):
        fields = self._fields()
        if (type(payload) is not dict or not fields.issubset(payload) or set(payload) - fields - {"assigned_ticket", "deposit"}
                or any(not _hash(payload[key]) for key in ("count_root", "scientific_root"))):
            return False
        try:
            _validate_signature(payload["signature"])
            if "early_ack" in fields:
                _validate_signature(payload["early_ack"])
        except InvalidScope:
            return False
        return True

    def verify(self, data):
        g = self.gateway
        try:
            genesis, payload = decode_report(data)
        except ValueError:
            return False
        if genesis != g.genesis or not self._exact(payload) or not _hash(payload["head_hash"]):
            return False
        head = head_verdict(g, payload["head_hash"])
        if head is not True:
            return head
        try:
            observation = g.planned_work({key: payload[key] for key in REPORT_SCOPE | {"assigned_ticket"}
                                          if key in payload})
        except HeadChanged:
            return None
        except TicketPlanInactive:
            return STALE
        except (InvalidScope, ActorOrRoundNotAssigned):
            return False
        work, parent = observation["work"], observation["head_hash"]
        if parent != payload["head_hash"]:
            return None
        height = observation["head_height"] + 1
        rules = rules_for(genesis)
        autonomous = rules.autonomous_audits_active(height)
        if autonomous != ("deposit" in payload) or (autonomous and early_pledges(g)):
            return False
        try:
            claim = GoldReport(g.genesis, work["request_id"], int(work["range"]), payload["round"],
                               payload["actor_script"], payload["count_root"], payload["scientific_root"],
                               payload.get("assigned_ticket"))
        except (ValueError, TypeError):
            return False
        address = g._call("decodescript", [payload["actor_script"]]).get("address")
        if not isinstance(address, str) or not address:
            return False
        if g._call("verifymessage", [address, payload["signature"], claim.challenge(parent)]) is not True:
            return False
        if g.ticket_assignments is not None:
            with closing(sqlite3.connect(g.gold_settlement.database)) as db:
                try:
                    g.ticket_assignments.require_current(db, claim, early=early_pledges(g))
                except InvalidScope:
                    return STALE  # reissued or past its lease: time, not a forgery
        if rules.report_audits_from:
            try:
                piece = SelfReservation.from_lease(g.genesis, claim.request, claim.range_number,
                                                   claim.owner, claim.assigned_ticket)
            except (TypeError, ValueError):
                return False
            if piece.deadline <= int(self.clock()) and claim.request not in (audited_reports(g) or ()):
                return STALE
        if autonomous:
            try:
                g.gold_settlement.check_report_deposit(payload["deposit"], claim, parent, height)
            except (HeadChanged, CoreObservationError):
                return None
            except InvalidScope:
                return False
        self._identities[sha256(data).digest()] = claim.identity[::-1].hex()
        while len(self._identities) > 4096:
            self._identities.popitem(last=False)
        if early_pledges(g):
            return self._early_ack(claim, payload["early_ack"])
        return True

    def _early_ack(self, claim, signature):
        """The owner's acknowledgement, judged only where the early audit pledge lives (its issuer)."""
        broker = self.gateway.early_audit_challenges
        store = broker.store
        scope = store.pending_scope(self.gateway.genesis, claim.request)
        if scope is None:
            return True  # another node issued this ticket: its own check runs there
        if scope.owner != claim.owner:
            return False
        identity = claim.identity[::-1].hex()
        with closing(sqlite3.connect(store.database)) as db:
            try:
                nonce, accepted, _ = store._record(db, scope)
            except ValueError:
                return None
        if accepted is not None and accepted != identity:
            return False  # this ticket already acknowledged a different report
        deadline = store.ticket_deadline(scope.chain, scope.request)
        if accepted is None and deadline is not None and deadline <= int(self.clock()):
            return STALE  # the ticket's hour ended before its report
        if not broker.verify(scope.owner, signature, scope.acknowledgement(scope.digest("SEAL", nonce), identity)):
            return False
        return True

    # ------------------------------------------------------------ delivery and announcement
    def deliver(self, data):
        _, payload = decode_report(data)
        result = self.gateway.planned_report(payload)
        self.observe(payload)
        return result

    def observe(self, payload):
        """Remember a report this node staged (from a miner or a neighbour) so it is announced."""
        if type(payload) is dict and "deposit" in payload:
            # Only the durable row can still attest that this exact reservation is live.
            return
        try:
            # Its near misses travel as pieces of their own (EarlyRosetteKind).
            piece = encode_report(self.gateway.genesis, {key: payload[key] for key in payload if key != "rosettes"})
        except (TypeError, ValueError):
            return
        if len(piece) > MAX_REPORT_BYTES or type(payload) is not dict or not _hash(payload.get("head_hash")):
            return
        with self._lock:
            self._held.pop(piece, None)
            self._held[piece] = payload["head_hash"]
            while len(self._held) > HELD_REPORTS:
                del self._held[next(iter(self._held))]

    def watch(self, planned_report):
        """Wrap the gateway's planned_report: every report it stages is also announced."""
        def staged(payload):
            result = planned_report(payload)
            self.observe(payload)
            return result
        return staged

    def pieces(self):
        g = self.gateway
        head = g._head()
        if not head["ready"]:
            return []
        current = head["head_hash"]
        autonomous = rules_for(g.genesis).autonomous_audits_active(head["head_height"] + 1)
        with self._lock:
            for piece in [piece for piece, signed_on in self._held.items() if signed_on != current]:
                del self._held[piece]  # signed on an older head: the miner signs again on the new one
            held = [] if autonomous else list(self._held)
        held.extend(self._stored(current, autonomous))
        return list(dict.fromkeys(held))

    def _stored(self, current, autonomous=False):
        """Staged reports signed on the current head, rebuilt from the store. Under early audit each
        needs the owner's acknowledgement stage_report kept (compact_gold_report_acks); a report staged
        before that table existed has none and is announced only by the node that saw it arrive."""
        g = self.gateway
        early = early_pledges(g)
        ack = ",k.early_ack" if early else ",NULL"
        acks = " JOIN compact_gold_report_acks k USING(genesis,request_id)" if early else ""
        deposit = ",d.script" if autonomous else ",NULL"
        deposits = ""
        params = (g.genesis, current, HELD_REPORTS)
        if autonomous:
            from autonomous_deposit import _MAX_SCRIPT
            deposits = """ JOIN compact_gold_deposits d ON d.genesis=r.genesis AND d.request_id=r.request_id
                            AND d.proof=a.proof AND length(d.script) BETWEEN 1 AND ?
                            AND (d.deadline>? OR d.request_id IN (SELECT value FROM json_each(?)))"""
            params = (_MAX_SCRIPT, int(self.clock()), json.dumps(list(audited_reports(g) or ())), *params)
        try:
            with closing(sqlite3.connect(g.gold_settlement.database, timeout=0.2)) as db:
                rows = db.execute(f"""SELECT r.plan_anchor,r.round,r.actor_script,r.count_root,r.scientific_root,
                        r.signature,a.proof{ack}{deposit} FROM compact_gold_reports r LEFT JOIN compact_gold_assignments a
                        USING(genesis,request_id){acks}{deposits} WHERE r.genesis=? AND r.parent=?
                        ORDER BY r.rowid DESC LIMIT ?""", params).fetchall()
        except sqlite3.Error:
            return []
        pieces = []
        for anchor, round_index, actor, count_root, scientific_root, signature, proof, early_ack, script in rows:
            payload = {"anchor": anchor, "actor_script": actor, "round": round_index, "head_hash": current,
                       "count_root": count_root, "scientific_root": scientific_root, "signature": signature}
            if proof is not None:
                payload["assigned_ticket"] = proof
            if early:
                payload["early_ack"] = early_ack
            if autonomous:
                if type(script) is not bytes:
                    continue
                payload["deposit"] = script.hex()
            piece = encode_report(g.genesis, payload)
            if len(piece) <= MAX_REPORT_BYTES:
                pieces.append(piece)
        return pieces


class AuditKind:
    """Signed compact audit offers (the compact-audit-offer route)."""

    name = AUDIT

    def __init__(self, gateway, *, clock=time):
        self.gateway, self.clock = gateway, clock

    @property
    def audits(self):
        return self.gateway.compact_audits

    def _window_over(self, owner, job, now):
        """True once an early job's audit window (the ticket's hour, or its relaunch) is over here."""
        if not job.get("early"):
            return False
        relay = self.audits
        try:
            with closing(sqlite3.connect(relay.database, timeout=0.2)) as db:
                row = db.execute(f"""SELECT {relay.AUDIT_WINDOW} FROM challenges WHERE chain=? AND owner=?
                    AND request=? AND report=? AND head=?""",
                    relay._local_scope(self.gateway.genesis, owner, job)).fetchone()
        except sqlite3.Error:
            return False  # no pledge store on this node: the hour is judged where the ticket lives
        return row is not None and row[0] is not None and row[0] <= now

    def verify(self, data):
        g, relay = self.gateway, self.audits
        try:
            genesis, job, signature = decode_audit(data)
        except ValueError:
            return False
        if genesis != g.genesis or not audit_job_exact(job):
            return False
        try:
            _validate_signature(signature)
        except InvalidScope:
            return False
        head = g._ready_head(None, "relayed compact audit offer")
        inclusion = relay._inclusion(head, job)
        if inclusion is None:
            return None  # no canonical report and seed here yet
        early = job.get("early") is True
        available = type(job) is dict and job.get("open") is True and job.get("reassign") is True
        if available and job["auditor"] != inclusion["owner"]:
            return False
        if not early and len(job["salts"]) != inclusion.get("audit_centiles", 5):
            return False
        if early and not available and not relay._may_replace(head, job["auditor"], inclusion):
            return False
        try:
            relay._verify(inclusion["owner"], job["seed_block"], "offer", job, signature)
        except InvalidScope:
            return False
        if self._window_over(inclusion["owner"], job, int(self.clock())):
            return STALE
        return True

    def deliver(self, data):
        _, job, signature = decode_audit(data)
        head = self.gateway._ready_head(None, "relayed compact audit offer")
        return self.gateway.compact_audit_offer({"head_hash": head["head_hash"], "job": job, "signature": signature})

    def pieces(self):
        g, relay = self.gateway, self.audits
        now = int(self.clock())
        try:
            with closing(sqlite3.connect(relay.database, timeout=0.2)) as db:
                rows = db.execute("""SELECT job,owner_signature FROM compact_gold_audit_slots
                    WHERE genesis=? AND answer IS NULL ORDER BY rowid DESC LIMIT ?""",
                    (g.genesis, HELD_AUDITS)).fetchall()
                pieces = []
                for raw, signature in rows:
                    job = json.loads(bytes(raw).decode("utf-8") if isinstance(raw, (bytes, bytearray)) else raw)
                    if job.get("early"):
                        row = None
                        try:
                            row = db.execute(f"""SELECT {relay.AUDIT_WINDOW} FROM challenges WHERE chain=?
                                AND request=? AND report=? AND head=?""",
                                (g.genesis, job["request_id"], job["report_block"], job["seed_block"])).fetchone()
                        except sqlite3.Error:
                            pass
                        if row is not None and row[0] is not None and row[0] <= now:
                            continue  # its hour is over: not announced
                    piece = encode_audit(g.genesis, job, signature)
                    if len(piece) <= MAX_AUDIT_BYTES:
                        pieces.append(piece)
        except sqlite3.Error:
            return []
        return pieces


class RosetteKind:
    """Audited near misses waiting for a Gold block (the rosette-claims route), one claim per piece.

    The store is CompactGoldRosettes, on disk: what a node received survives its restart and is announced
    again. The sender keeps its own copy until a block pays the claim, so a lost piece loses nothing."""

    name = ROSETTE

    def __init__(self, gateway, *, reannounce=None, wake=None, clock=monotonic):
        self.gateway, self.reannounce, self.wake, self.clock = gateway, reannounce, wake, clock
        self._tip = None  # the head of the last turn: a new one wakes the claims refused on the old one
        self._verified = OrderedDict()  # piece digest -> Core's row, between verify and deliver
        self._refused = OrderedDict()   # piece digest -> head at which Core refused it, or saw it paid
        self._checks = deque()
        self._pieces = None, []
        self._announced = None, None    # head and time of the last announcement

    @property
    def queue(self):
        return self.gateway.gold_settlement.rosettes

    def _may_check(self):
        now = self.clock()
        while self._checks and self._checks[0] <= now - 60.0:
            self._checks.popleft()
        if len(self._checks) >= ROSETTE_CHECKS:
            return False
        self._checks.append(now)
        return True

    @staticmethod
    def _keep(memory, key, value):
        memory[key] = value
        while len(memory) > 4096:
            memory.popitem(last=False)

    def _forged(self, head, request):
        """Core refused this claim although the audit it names is buried here: no branch makes it valid."""
        rows = self.gateway._call("getpgnauditstate", [0, 1, None, [request], head["head_hash"]])
        if type(rows) is not list or len(rows) != 1 or type(rows[0]) is not dict or rows[0].get("audited") is not True:
            return False
        jobs = rows[0].get("jobs")
        heights = [job.get("passed_height") for job in jobs if type(job) is dict] if type(jobs) is list else []
        return (len(heights) == 2 and all(type(height) is int for height in heights)
                and head["head_height"] - max(heights) >= SETTLE_DEPTH)

    def verify(self, data):
        g, queue = self.gateway, self.queue
        try:
            genesis, entry = decode_rosette(data)
        except ValueError:
            return False
        if genesis != g.genesis:
            return False
        held = queue.held(entry)
        if held is not None:
            return True if held else STALE  # one proof per near miss: a second encoding is never relayed
        head = g._head()
        if not head["ready"] or not queue.room():
            return None
        digest, tip = sha256(data).digest(), head["head_hash"]
        if self._refused.get(digest) == tip or not self._may_check():
            return None
        try:
            row = queue.check(tip, entry)
        except InvalidScope:
            if g._head()["head_hash"] != tip:
                return None
            if self._forged(head, claim_wire_key(entry)[0][::-1].hex()):
                return False
            self._keep(self._refused, digest, tip)
            return None
        # Paid by a block here: set aside with it (deliver), as this node's own paid claims are, and back in line if a
        # reorganisation unpays it. Core redoes a whole proof of 16 ms per question: kept waiting instead, a paid claim
        # was asked about again at every new head (bench zero-doublon42, 20 Dec 2026: 77 of 87 claims were paid).
        self._keep(self._verified, digest, (tip, row))
        return True

    def wake_keys(self, data):
        """A claim Core refused waits for a new head (Astra, 20 Dec 2026: judged again at once, under the relay's
        budget, not up to 32 s later while two Golds pass)."""
        return {("head",)}, ()

    def deliver(self, data):
        tip, row = self._verified.pop(sha256(data).digest(), (None, None))
        if row is None:
            _, entry = decode_rosette(data)
            if self.queue.held(entry):
                return False
            tip = self.gateway._ready_head(None, "relayed rosette claim")["head_hash"]
            row = self.queue.check(tip, entry)
        return self.queue.receive(row, tip)

    def pieces(self):
        g, queue = self.gateway, self.queue
        head = g._head()
        if not head["ready"]:
            return []
        tip = head["head_hash"]
        if tip != self._tip:
            self._tip = tip
            if self.wake is not None:
                self.wake((("head",),))
        try:
            queue.sweep(tip)
        except (CoreObservationError, OSError, RuntimeError, ValueError, sqlite3.Error):
            pass  # looked at again at the next turn; the waiting claims are announced all the same
        revision = queue.revision
        if self._pieces[0] != revision:
            try:
                pieces = [encode_rosette(g.genesis, entry) for entry in queue.waiting(HELD_ROSETTES)]
            except sqlite3.Error:
                return self._pieces[1]
            # A claim over the relay's limit still rides in this node's own Gold.
            self._pieces = revision, [piece for piece in pieces if len(piece) <= MAX_ROSETTE_BYTES]
        held, now = self._pieces[1], self.clock()
        if held and self.reannounce is not None and self._announced[0] != tip and (
                self._announced[1] is None or now - self._announced[1] >= ROSETTE_REANNOUNCE):
            # A neighbour that lacked the audit's block dropped the claim: it may judge it now. Those that
            # have it skip the announcement, so the bytes still travel once.
            self._announced = tip, now
            self.reannounce((ROSETTE,))
        return held


class EarlyRosetteKind:
    """Near misses of a report whose audit no block carries yet: every node shows them, not the miner's own alone.

    Same bytes as a RosetteKind piece. Core judges a claim only once the audit is in a block; until then a node keeps
    one that opens the report it holds itself (CompactGoldRosettes.early_matches) and asks Core later, as it does for
    the claims its own miners hand over. A node that does not carry this kind drops the piece without a strike."""

    name = EARLY_ROSETTE

    def __init__(self, gateway):
        self.gateway = gateway
        self._pieces = None, []

    @property
    def queue(self):
        return self.gateway.gold_settlement.rosettes

    def verify(self, data):
        queue = self.queue
        try:
            genesis, entry = decode_rosette(data)
        except ValueError:
            return False
        if genesis != self.gateway.genesis:
            return False
        if queue.held(entry) is not None:
            return STALE  # its audit is known here already: the ordinary kind carries it
        try:
            matches = queue.early_matches(entry)
        except (ValueError, OverflowError):
            return STALE  # not one committed record: a node hands on what its own miners gave it, it did not lie
        if matches is None:
            return None  # its report travels too
        if not matches:
            return STALE  # another report of the same ticket: nobody lied
        if queue.early_known(entry):
            return True
        return True if queue.early_room() else None

    def wake_keys(self, data):
        """Judged again at each new head, and before that at the relay's own delays: its report may be on its way."""
        return {("head",)}, ()

    def deliver(self, data):
        return self.queue.receive_early(decode_rosette(data)[1])

    def pieces(self):
        g, queue = self.gateway, self.queue
        revision = queue.early_revision
        if self._pieces[0] != revision:
            try:
                pieces = [encode_rosette(g.genesis, entry) for entry in queue.early_waiting(HELD_EARLY_ROSETTES)]
            except sqlite3.Error:
                return self._pieces[1]
            self._pieces = revision, [piece for piece in pieces if len(piece) <= MAX_ROSETTE_BYTES]
        return self._pieces[1]


def register_report_kinds(relay, gateway):
    """Carry reports, audit offers and near misses on this engine's relay, when its gateway serves them."""
    kinds = []
    if getattr(gateway, "archive_free_gold", False) and getattr(gateway, "gold_settlement", None) is not None:
        reports = relay.add_kind(ReportKind(gateway))
        gateway.planned_report = reports.watch(gateway.planned_report)
        kinds.append(reports)
    if getattr(gateway, "compact_audits", None) is not None:
        kinds.append(relay.add_kind(AuditKind(gateway)))
    if getattr(getattr(gateway, "gold_settlement", None), "rosettes", None) is not None:
        kinds.append(relay.add_kind(RosetteKind(gateway, reannounce=relay.reannounce,
                                                wake=getattr(relay, "wake_for", None))))
        kinds.append(relay.add_kind(EarlyRosetteKind(gateway)))
    return kinds
