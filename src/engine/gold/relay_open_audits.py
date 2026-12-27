"""The issuer-free Gold audit dialogue, carried neighbour to neighbour (plan 81, step 3, phase 6).

On a genesis whose rules say DRAWN_RECENT_WORK nobody is enrolled to challenge or to
audit (open_gold_audits.py). Every step of an audit travels through the neighbour relay
as its own kind of piece, and every node judges each piece with its own Core:

  open-opening  the miner's opening at the beacon (OpenGoldAuditOpening): both signatures,
                then Core (pgnpreviewearlyaudit without answers) checks that the anchor is
                the beacon of this claim and that the count opening matches the report.
  open-answer   one drawn author's two signed answers. The signatures must cover the
                counts the miner committed (an author who counts differently signs other
                counts: a genuine dissent, kept out of receipts, never a strike), and the
                author must be drawn at this node's head (getpgngoldauditdraw).
  open-receipt  a receipt any node assembled from an opening and two answers; Core checks
                the canonical receipt bytes on their own (pgnpreviewearlyaudit wire_receipt).

Verdicts: True valid; False forged, foreign, an author who can never be drawn, a wrong
beacon (strike); STALE settled, superseded or a dissent (no strike); None cannot judge
now (no opening yet, block not received, author not drawn yet while the window widens).

What the node does itself (OpenAuditService.step, its own thread):
  - miner: once the beacon after its claim block exists, it opens its own claimed Golds
    with a separate local key (the challenger chooses nothing on these chains);
  - auditor: when its Core says it is drawn, it recomputes the sampled centiles with the
    engine's audit worker (compact_audit_worker.answer_open_audit, the same native path
    as every audit), reading the range and target from its own Core, never the miner;
  - anyone: with an opening and two answers from distinct drawn authors, Core qualifies
    the receipt, and the node's next Gold carries it (collect, the early_gold_audits
    witness). A range whose receipt is in a block is settled everywhere at once
    (getpgngoldauditdraw "audited") and its pieces are dropped.

Issuer chains never register these kinds: their audits keep early_gold_challenges.py.
"""

from concurrent.futures import ThreadPoolExecutor
from contextlib import closing
from hashlib import sha256
import json
from pathlib import Path
import sqlite3
import threading
import time

from compact_audit_dialogue import dialogue_challenge
from early_gold_count_proof import EarlyGoldCountProof
from gold_audit_proof import GoldReport
from gold_chain_rules import rules_for
from horizon_core_rpc import CoreRpcError, CoreRpcUnavailable
from http.client import HTTPException
from light_gateway import SCRIPT, CoreObservationError, HeadChanged, InvalidScope, _validate_signature
from open_gold_audits import (OpenGoldAuditError, OpenGoldAuditOpening, OpenReceipts, member_subject, open_audit,
                              place_from_wire, place_wire, qualify, qualify_autonomous, reports_in_block,
                              ticket_subject)
from relay_gold import decode_piece, encode_piece
from self_reservations import AHEAD_WORKERS, WORKERS, SelfReservation, kept_reads, workers_active
from work_relay import STALE

OPENING, ANSWER, RECEIPT = "open-opening", "open-answer", "open-receipt"
RPC_INVALID_PARAMETER, RPC_VERIFY_ERROR = -8, -25
MAX_OPEN_AUDITS = 256        # claimed Golds followed at once (openings held)
MAX_AUTHORS = 16             # answers kept per Gold: the draw's ceiling
MAX_RECEIPT_HEX = 32768
MAX_SETTLED = 4096           # settled requests remembered by one node
MAX_DISSENT = MAX_OPEN_AUDITS * MAX_AUTHORS  # neighbours' signed dissents remembered (hostile-peer audit, M2)
MAX_MINER_JOBS = 4           # drawn audits handed to the light miner per request
MAX_MINER_REPORTS = 8        # retained reports the light miner asks about per request
REANNOUNCE_SECONDS = 60      # the held audit pieces are announced again at least this often
MAX_DISSENTS = 4096          # differing counts remembered by one node (the oldest forgotten)
MAX_DRAWS_PER_HEAD = 4096    # draws read from Core and kept for one head
HEADERS_KEPT = 4096          # block headers kept: a hash fixes its height, parent and time
# A Gold audited at the head, or its range claimed by another Gold there, is settled only once this many blocks
# cover what was seen: until then a reorganisation may bring back a branch where the audit is still open, and its
# opening, answers and receipt are needed again (10 Dec 2026: two Golds stayed unaudited after a short fork).
SETTLE_DEPTH = 16
# Core answers that depend on this node's branch, not on the piece: judged again later, never a strike. After a
# partition the neighbours' pieces arrive before the reorganisation that makes them valid here (essai-5, 10 Dec
# 2026: two Golds mined during a partition were never audited, their openings refused for good at reconnection).
NOT_YET = ("The early audit anchor is outside the accepted chain", "The accepted tip changed",
           "The range has no Gold claim on this branch", "The report's block is not on this branch")
READ_UNAVAILABLE = (CoreRpcUnavailable, OSError, HTTPException, CoreObservationError)
OFF_BRANCH = "The early audit anchor is outside the accepted chain"
MAX_ASIDE_BEACONS = 4        # branches remembered per audit set aside by a reorganisation
WORK_FIELDS = ("start", "end", "target_numerator", "target_denominator")
ROUTE_SCHEMA = "PGN_LIGHT_OPEN_AUDIT_V1"
ROUTE_FIELDS = {"work": {"actor", "head_hash", "reports", "signature"},
                "open": {"actor", "head_hash", "opening", "signature"},
                "answer": {"actor", "head_hash", "request", "answers", "signature"}}
# Voie B (lot 144): a card of one identity names itself in its signed work request. A drawn audit handed to one card
# is not handed to a sibling card for this long, so two cards never compute one audit (Fable audit, finding 4). Past
# it, a card that never answered gives the audit back to its siblings, as a lease that runs out (SQS visibility).
CARD_HANDOUT_SECONDS = 300
CHALLENGER_LABEL = "pgn-open-audit-challenger"
_REPORT_FIELDS = {"chain", "request", "range", "round", "owner", "count_root", "scientific_root", "ticket"}


def report_wire(report):
    return dict(chain=report.chain, request=report.request, range=report.range_number, round=report.round_index,
                owner=report.owner, count_root=report.count_root, scientific_root=report.scientific_root,
                ticket=report.assigned_ticket)


def report_from_wire(wire, genesis):
    if type(wire) is not dict or wire.keys() != _REPORT_FIELDS:
        raise InvalidScope("Expected an exact Gold report")
    try:
        report = GoldReport(wire["chain"], wire["request"], wire["range"], wire["round"], wire["owner"],
                            wire["count_root"], wire["scientific_root"], wire["ticket"])
    except (TypeError, ValueError, KeyError) as error:
        raise InvalidScope("Malformed Gold report") from error
    if report.chain != genesis or report.assigned_ticket is None:
        raise InvalidScope("A Gold report of another chain or without its reservation")
    return report


def _work_of(draw, request):
    """The range and target an auditor computes, read from its own Core; the request only names the jobs."""
    return dict(ticket=request, **{key: draw[key] for key in WORK_FIELDS})


def open_audit_route(gateway, action, payload):
    """POST /v1/open-audit-<action> (work, open, answer): the light miner's side of the open audit dialogue.
    Each request is signed by the miner's Work identity over the dialogue challenge at the ready head."""
    service = getattr(gateway, "open_audits", None)
    if service is None or not service.handoff:
        raise InvalidScope("Open audits are not handed to a light miner on this node")
    card = payload.get("worker", 0) if type(payload) is dict and action == "work" else 0
    if (type(payload) is not dict or payload.keys() - {"worker"} != ROUTE_FIELDS[action]
            or ("worker" in payload and (action != "work" or type(card) is not int or not 0 < card < WORKERS
                                         or not workers_active(gateway.genesis, int(time.time()))))):
        raise InvalidScope("Expected an exact open audit request")
    full, card = card >= AHEAD_WORKERS, card % AHEAD_WORKERS  # its second number: it only follows its own reports
    actor = payload["actor"]
    if type(actor) is not str or SCRIPT.fullmatch(actor) is None:
        raise InvalidScope("Expected a canonical actor script")
    # A computed answer names its own draw: it stays valid when a block comes while it travels. Refused then and sent
    # again (bench zero-doublon64, 21 Dec 2026: 5 of 487), it is now read at the head of this node, and told so
    # under the head its miner signed.
    computed = (action == "answer" and getattr(service, "autonomous", None) is not None
                and type(payload["answers"]) is dict and payload["answers"].keys() == {"autonomous"})
    try:
        head = gateway._ready_head(payload["head_hash"], "open audit " + action)
    except HeadChanged:
        if not computed or not service.autonomous.recent_head(payload["head_hash"]):
            raise
        head = dict(gateway._ready_head(None, "open audit " + action), head_hash=payload["head_hash"])
    _validate_signature(payload["signature"])
    body = {key: value for key, value in payload.items() if key not in ("head_hash", "signature")}
    if not service._verify(actor, payload["signature"],
                           dialogue_challenge(gateway.genesis, head["head_hash"], actor, "open-" + action, body)):
        raise InvalidScope("The open audit request is not signed by its actor")
    if action == "work":
        result = service.miner_work(actor, payload["reports"], worker=card)
        if getattr(service, "autonomous", None) is not None:
            from compact_audit_dialogue import AUDIT_SLOTS_PER_TICKET
            # A historical job already contains both slots. Preserve the old
            # wire response when there are no autonomous reports to process.
            capacity = 0 if full else AUDIT_SLOTS_PER_TICKET - (2 if result["answer"] else 0)
            reading = service.autonomous.reading(head["head_hash"])  # before the offers: read meanwhile, asked once more
            offers = service.autonomous.offers(actor, head["head_hash"], capacity, card)
            if reading and not offers:
                result["reading"] = True  # an older miner does not look at it
            if offers:
                result["answer"] = result["answer"][:1]
                result["autonomous"] = offers
    elif action == "open":
        result = service.miner_open(actor, payload["opening"])
    elif computed:
        service._require_served(actor)
        result = service.autonomous.receive_now(actor, payload["request"], payload["answers"]["autonomous"])
    elif (getattr(service, "autonomous", None) is not None and type(payload["answers"]) is dict
          and payload["answers"].keys() in ({"taken"}, {"taken", "since"})):
        service._require_served(actor)
        result = service.autonomous.note_taken(actor, head["head_hash"], payload["signature"], payload["request"],
                                               payload["answers"]["taken"], payload["answers"].get("since"))
    else:
        result = service.miner_answers(actor, payload["request"], payload["answers"])
    return {"schema": ROUTE_SCHEMA, **head, **result}


class WalletChallenger:
    """The node's challenger key: an address of its own Core wallet under a fixed label, created on first use.
    Nothing to configure and no file: the wallet keeps it, and the same key comes back at every start."""

    def __init__(self, wallet):
        self._wallet = wallet
        address = None
        try:
            found = wallet.call("getaddressesbylabel", [CHALLENGER_LABEL], wallet=True)
            if type(found) is dict and found:
                address = sorted(found)[0]
        except CoreRpcError as error:
            if error.code != -11:  # RPC_WALLET_INVALID_LABEL_NAME: no address carries the label yet
                raise
        if address is None:
            address = wallet.call("getnewaddress", [CHALLENGER_LABEL, "bech32"], wallet=True)
        info = wallet.call("getaddressinfo", [address], wallet=True)
        if type(info) is not dict or info.get("ismine") is not True or type(info.get("scriptPubKey")) is not str:
            raise CoreObservationError("The open audit challenger key is not held by this wallet")
        self.address, self.script = address, info["scriptPubKey"]

    def sign(self, script, message):
        if script != self.script:
            raise InvalidScope("This key signs only as the open audit challenger")
        return self._wallet.call("signmessage", [self.address, message], wallet=True)


def production_open_audit_options(wallet, identity):
    """gateway.open_audit_options of a full node on an issuer-free chain: its challenger key from its own Core
    wallet, the Work identity its light miner mines with, and the light miner computes the answers."""
    return dict(challenger=WalletChallenger(wallet), identity=identity, handoff=True)

_OPENING_FIELDS = frozenset({"genesis", "opening"})
_ANSWER_FIELDS = frozenset({"genesis", "request", "beacon", "actor", "answers"})
_RECEIPT_FIELDS = frozenset({"genesis", "request", "range", "receipt"})


def _store_busy(error):
    return (getattr(error, "sqlite_errorcode", 0) & 255) in (sqlite3.SQLITE_BUSY, sqlite3.SQLITE_LOCKED)


def _digest(data):
    return sha256(data).digest()


OWN_PENDING_FRESH = 120  # seconds a local observation can supply a count


class OpenAuditService:
    """The open audits this node follows, opens, answers and settles.

    gateway: genesis, _head(), rpc (Core), work_signer (script, sign(actor, challenge), verify(actor, signature,
    challenge)). challenger: a local key other than the Work identity (.script, .sign(actor, challenge)), or None
    when this node never opens. answer(audit, work): the engine's audit worker for this node's identity
    (compact_audit_worker.answer_open_audit), or None when it never answers. sign(script, message): signs for
    the owner of a Gold this node mined (default: the Work identity). identity: the Work identity the chain
    draws (the light miner's script; default the gateway's work_signer). handoff: True when the light miner
    computes and signs (miner_work / miner_open / miner_answers, over the owned HTTP routes) instead of
    `answer` here. A door (gateway.light_door, a full node that serves Light Miners) hands the same three
    routes to any miner whose request is signed by its own key: each check below is made for that actor."""

    def __init__(self, gateway, *, challenger=None, answer=None, sign=None, count_helper=None, database=None,
                 identity=None, handoff=False, autonomous_curve=None, autonomous_admits=None):
        self.gateway, self.challenger, self.answer = gateway, challenger, answer
        self.rpc = getattr(gateway, "rpc", None) or gateway.work_signer.rpc
        self._sign_owner = sign or gateway.work_signer.sign
        self.count_helper, self.database = count_helper, database
        self.identity, self.handoff = identity, handoff
        self.autonomous = None
        if autonomous_curve is None and rules_for(gateway.genesis).autonomous_audits_from:
            import witness_curve as autonomous_curve
            if autonomous_admits is None:
                # These reports are read from blocks the local Core has already validated, admission included.
                autonomous_admits = lambda parent, height, report, lease: True  # noqa: E731
        if autonomous_curve is not None:
            if not callable(autonomous_admits):
                raise ValueError("Missing canonical placement check")
            from autonomous_rounds import AutonomousRounds
            store = getattr(getattr(gateway, "gold_settlement", None), "database", None) or database
            self.autonomous = AutonomousRounds(self, autonomous_curve, autonomous_admits, None if store in (
                None, ":memory:") else Path(str(store) + ".autonomous-reports"))
        if challenger is not None and challenger.script == (identity or gateway.work_signer.script):
            raise ValueError("The challenger key must differ from the Work identity")
        # Keyed by what an audit settles (OpenGoldAuditOpening.subject): a Gold's request, or the owned leaf of a
        # ticket without a Gold on a chain that audits every report.
        self.openings = {}       # subject -> (OpenGoldAuditOpening, piece bytes)
        self._place_retry = {}  # insertion order, subject only, never a stored opening
        self.answers = {}        # subject -> {actor: (answers, piece bytes)}
        self.receipt_pieces = {}  # subject -> piece bytes
        self.own = {}            # request -> (GoldReport, EarlyGoldCountProof): claimed here, not opened yet
        # Requests whose receipt is in a block on this node's branch: insertion-ordered, the oldest forgotten
        # past MAX_SETTLED (a later piece for one of them is judged by Core again: audited, so STALE).
        self.settled = {}
        self.dissent = {}        # (request, actor) -> counts that differ from the miner's commitment
        self.gone = {}           # subject -> (height, hash) of the first observation
        self._ancestors = (None, {})  # one bounded cache for the current ready head
        self._audited_draws = {}      # subject -> actual observation at this head
        # Called at each new head and at least every REANNOUNCE_SECONDS (add_open_audit_kinds: the relay announces
        # the held audit pieces again). A neighbour that dropped one, because it was on another branch or had not
        # read the report's block yet (ALEX, 17 Dec 2026: it started after WIZZ answered the audits of five tickets
        # and showed them orange until the next block), gets it within a minute.
        self.on_new_head = None
        self._last_head = None
        self._last_reannounce = time.monotonic()
        # Horizon waits for our miner's openings before closing. A work request is just one page:
        # the next page (even after a new block) cannot clear an unseen subject or refresh its age.
        self._own_seen = None
        self._own_pending = {}
        self._own_incomplete = False
        # Own Golds opened here, kept in memory until settled: when a reorganisation moves the beacon, the audit is
        # opened again at the new one (banc 20, 10 Dec 2026: a miner kept carrying a receipt of the lost branch).
        self.opened_own = {}     # request -> (GoldReport, EarlyGoldCountProof)
        self.anchors = {}        # subject -> (receipt hex, its challenge anchor read from Core)
        self.opened_beacons = {}  # request -> beacon an own Gold was last opened at (also on disk)
        # Audits set aside by a reorganisation, per beacon: restored with their answers if that branch comes back
        # (A, then B, then A again: answers signed again at A would be the same bytes, never relayed twice).
        self.aside = {}          # subject -> {beacon: (opening, piece bytes, answers)}
        # audit_twice, held_idle: two miners computed one audit, a search held an audit an hour for nothing
        self.stats = dict.fromkeys(("opened", "answered", "qualified", "settled", "dissent", "errors", "rebased",
                                    "audit_twice", "held_idle"), 0)
        self._draws = (None, {})
        self._display_members = {}  # read-only projection of local, verified, still-unsettled reports
        self._display_places = {}  # subject -> (verified opening, height), bounded by held openings
        self._lock = threading.RLock()
        self._busy = set()
        self._answer_after = {}  # actor -> (first offered subject, first page, end of sorted tail)
        self._card_handout = {}  # (request, actor) -> (card, until): an audit handed to one card of an identity
        self._worker = ThreadPoolExecutor(max_workers=1, thread_name_prefix="gold-open-audit-answer")
        self._stop = threading.Event()
        self._thread = None
        self._answer_store = getattr(getattr(gateway, "gold_settlement", None), "database", None) or database
        self._opening_inbox = (Path(str(self._answer_store) + ".pending-openings")
                               if self._answer_store and str(self._answer_store) != ":memory:" else None)
        self._inbox_pending = self._opening_inbox is not None and self._opening_inbox.is_file()
        self._opening_retry = set()
        self._opening_retry_head = None
        self._transient_retry_head = None
        self._retry_returning = ()
        self._branch_cursor = ("", "", "")
        self._retry_branch_cursor = None
        self._replay_busy = False
        self._idle_replay = set()  # Disk-only openings restored but not yet handed out.
        self._replay_pending = self._answer_store is not None
        self._replay_wait_head = None
        self._headers = {}  # block hash -> (height, parent, time)
        self._branch = None, frozenset()  # a head and the anchors Core placed on its branch
        self._load()

    # ------------------------------------------------------------------ helpers
    @property
    def genesis(self):
        return self.gateway.genesis

    @property
    def me(self):
        return self.identity or self.gateway.work_signer.script

    def _sign(self, script, message):
        if self.challenger is not None and script == self.challenger.script:
            return self.challenger.sign(script, message)
        return self._sign_owner(script, message)

    def _header(self, block):
        """(height, parent, time) of a block. Its hash fixes them: read from Core once."""
        held = self._headers.get(block)
        if held is None:
            header = self.rpc.call("getblockheader", [block])
            held = header["height"], header.get("previousblockhash"), header.get("time")
            if len(self._headers) >= HEADERS_KEPT:
                self._headers = {}
            self._headers[block] = held
        return held

    def _header_height(self, block):
        try:
            return self._header(block)[0]
        except Exception:
            return None

    def _on_branch(self, block, height):
        """Whether Core's chain holds this block at this height; a yes is kept while the head stays the same."""
        head, held = self._head(), self._branch
        if head is not None and held[0] == head and block in held[1]:
            return True
        found = self.rpc.call("getblockhash", [height]) == block
        if found and head is not None and self._head() == head:
            held = self._branch
            self._branch = head, (held[1] if held[0] == head else frozenset()) | {block}
        return found

    def _prior_anchor_allowed(self, claim_block, claim_height, anchor_block):
        """Core PriorAnchorAllowed for a report's block and the block its audit was drawn on; falsy when Core cannot
        tell."""
        rules = rules_for(self.genesis)
        if not rules.prior_anchor_timed(claim_height):
            return rules.prior_anchor_allowed(claim_height, self._header_height(anchor_block))
        try:
            height, parent, _ = self._header(claim_block)
            anchor_height, _, anchor_time = self._header(anchor_block)
            return height == claim_height and rules.prior_anchor_allowed(
                claim_height, anchor_height, self._header(parent)[2], anchor_time)
        except Exception:
            return None

    def _verify(self, actor, signature, message):
        """True; False for a signature that does not hold; None when this node's Core cannot tell now. A relayed take
        is then judged again later: a Core slow or cut for a moment never refuses a neighbour's valid piece nor
        strikes it (Astra, 20 Dec 2026, bench zero-doublon33: Core calls up to 3 s)."""
        try:
            return self.gateway.work_signer.verify(actor, signature, message) is True
        except (CoreObservationError, CoreRpcUnavailable, OSError, HTTPException):
            return None
        except Exception:
            return False

    def _head(self):
        head = self.gateway._head()
        return head["head_hash"] if head.get("ready") else None

    def _height(self):
        """Height of the ready head. An unknown depth cannot settle a report."""
        try:
            head = self.gateway._head()
        except READ_UNAVAILABLE:
            return None
        height = head.get("head_height") if head.get("ready") else None
        return height if type(height) is int else None

    def _retirement_draw(self, subject):
        """Caller holds the lock. Never infer a decision from another range's draw."""
        held = self.openings.get(subject)
        if held is not None:
            opening = held[0]
            number, member, request = opening.report.range_number, opening.member, opening.report.request
        elif subject in self.receipt_pieces:
            item = json.loads(self.receipt_pieces[subject])
            number, member, request = item["range"], item.get("member"), item["request"]
        else:
            return self._audited_draws.get(subject)
        key = (number, None, None if member is None else tuple(sorted(member.items())))
        draw = self._draws[1].get(key)
        if draw and (draw.get("audited") is True or (draw.get("request_id") and draw["request_id"] != request)):
            return draw
        return None

    def _gone(self, request, height):
        """Return a retirement proof, or False. Recheck it under the mutation
        lock: another branch may obtain an acknowledgement after this read."""
        from horizon_core_rpc import CoreRpcUnavailable
        from http.client import HTTPException
        if type(height) is not int or height < 0:
            return False
        with self._lock:
            first = self.gone.get(request)
            if first is not None and 0 < height - first[0] < SETTLE_DEPTH:
                return False
            drawn = self._draws[0]
            observed = self._retirement_draw(request)
            if observed is None or drawn is None or first == (height, drawn):
                return False
        try:
            head = self.gateway._head()
            if (not head.get("ready") or head.get("head_height") != height
                    or head.get("head_hash") != drawn):
                return False
            with self._lock:
                if self._draws[0] != drawn or self._retirement_draw(request) is not observed:
                    return False
            return self._gone_at(request, (height, drawn), observed)
        except (CoreRpcError, CoreRpcUnavailable, CoreObservationError, OSError, HTTPException):
            return False

    def _gone_at(self, request, height, observed):
        """This request is audited at the head, or the head's claim of its range is another Gold. True once
        SETTLE_DEPTH blocks cover the first time it was seen so: only then is it settled for good."""
        if height is None:
            return False
        with self._lock:
            if self._draws[0] != height[1] or self._retirement_draw(request) is not observed:
                return False
            first = self.gone.setdefault(request, height)
            while len(self.gone) > MAX_SETTLED:
                del self.gone[next(iter(self.gone))]
        number, tip = height
        level, block = first
        if first == height:
            return False
        if number - level >= SETTLE_DEPTH:
            with self._lock:
                if self._ancestors[0] != tip:
                    self._ancestors = (tip, {})
                ancestor = self._ancestors[1].get(level)
            if ancestor is None:
                ancestor = self.rpc.call("getblockhash", [level])
                if (type(ancestor) is not str or len(ancestor) != 64
                        or any(c not in "0123456789abcdef" for c in ancestor) or self._head() != tip):
                    return False
                with self._lock:
                    if self._ancestors[0] == tip and len(self._ancestors[1]) < MAX_SETTLED:
                        self._ancestors[1][level] = ancestor
            if ancestor == block:
                with self._lock:
                    proof = (first, tip, observed)
                    return proof if self._still_gone(request, proof) else False
        # A rollback or a different ancestor starts a fresh observation.
        with self._lock:
            if (self.gone.get(request) == first and self._draws[0] == tip
                    and self._retirement_draw(request) is observed):
                self.gone[request] = height
        return False

    def _still_gone(self, request, proof):
        # Caller holds the lock. A new observation, even at the same
        # height and hash after _back(), starts a different depth check.
        first, tip, observed = proof
        return (self.gone.get(request) is first and self._draws[0] == tip
                and self._retirement_draw(request) is observed)

    def _settle_if_gone(self, request, height):
        proof = self._gone(request, height)
        if not proof:
            return False
        with self._lock:
            if not self._still_gone(request, proof):
                return False
            self._settle(request)
            return True

    def _back(self, request):
        """Open again on this branch (a reorganisation): the next time it is gone counts from zero."""
        with self._lock:
            self.gone.pop(request, None)
            self.settled.pop(request, None)

    def answer_progress(self, request):
        """Read-only, for tab 02: whether this node holds the opening of a claimed Gold, and how many audit
        answers each author gave (answers travel to every node). Changes nothing in the audit."""
        with self._lock:
            answers = self.answers.get(request, {})
            return request in self.openings, [(actor, len(given)) for actor, (given, _) in answers.items()]

    def draw(self, range_number, actor=None, member=None):
        """getpgngoldauditdraw at the ready head, read once per head; None when the head is not ready.
        member: a ticket without a Gold (OpenGoldAuditOpening.member), on a chain that audits every report."""
        try:
            head = self._head()
        except READ_UNAVAILABLE:
            return None
        if head is None:
            return None
        return self._draw_at(head, range_number, actor, member)

    def _draw_at(self, head, range_number, actor, member):
        """Use one parent for the cache key and for Core's accepted-tip check."""
        key = (range_number, actor, None if member is None else tuple(sorted(member.items())))
        with self._lock:
            if self._draws[0] != head:
                self._display_members.clear()
                self._draws = (head, {})
                self._audited_draws.clear()
            cached = self._draws[1].get(key)
        if cached is not None:
            return cached
        params = [range_number, head] + ([actor] if actor is not None or member is not None else [])
        if member is not None:
            params.append(member)
        try:
            result = self.rpc.call("getpgngoldauditdraw", params)
        except READ_UNAVAILABLE:
            # One unreadable draw must not hide other tickets or enter the cache.
            return None
        return self._store_draw(head, key, actor, member, result)

    def _draws_ahead(self, head, wanted):
        """Read the draws of this tip the cache lacks in one Core call (getpgngoldauditdraws): wanted is
        [(range_number, member)]. A Core without that call, or a call that fails, leaves them to _draw_at, one by
        one, as before. Bench 52, 21 Dec 2026: about twenty calls one after another at each block, each one reading
        the chain's history again under cs_main, took 12 to 14 s under load."""
        if self.__dict__.get("draws_call") is not True or not wanted:
            return
        keys = []
        with self._lock:
            if self._draws[0] != head:  # a new tip: its cache starts here, as in _draw_at
                self._display_members.clear()
                self._draws = (head, {})
                self._audited_draws.clear()
            cache = self._draws[1]
            for range_number, member in wanted:
                key = (range_number, None, None if member is None else tuple(sorted(member.items())))
                if key not in cache and (range_number, member, key) not in keys:
                    keys.append((range_number, member, key))
        for start in range(0, len(keys), 256):
            part = keys[start:start + 256]
            try:
                results = self.rpc.call("getpgngoldauditdraws", [head, [
                    dict(range=n, **({} if member is None else {"report": member})) for n, member, _ in part]])
            except READ_UNAVAILABLE:
                return
            except CoreRpcError:
                return
            if type(results) is not list or len(results) != len(part):
                return
            for (_, member, key), result in zip(part, results):
                if type(result) is dict and "error" not in result:
                    self._store_draw(head, key, None, member, result)

    def probe_draws_call(self):
        """Does this node's Core answer getpgngoldauditdraws? Asked once when the node starts serving, on a tip no
        Core holds: a Core that knows the call refuses the tip, an older one does not know the method (-32601) and
        is asked one draw at a time, as before."""
        try:
            self.rpc.call("getpgngoldauditdraws", ["00" * 32, []])
        except CoreRpcError as error:
            self.draws_call = error.code != -32601
        except Exception:
            self.draws_call = False
        else:
            self.draws_call = True
        return self.draws_call

    def _store_draw(self, head, key, actor, member, result):
        if (type(result) is not dict or type(result.get("audited")) is not bool
                or any(type(result.get(field)) is not str or not result[field]
                       for field in ("request_id", "owner", "report_id"))):
            return None  # incomplete observations are neither decisions nor cache entries
        with self._lock:
            if self._draws[0] == head:
                if len(self._draws[1]) >= MAX_DRAWS_PER_HEAD:
                    self._display_members.clear()
                    self._draws[1].clear()
                    self._audited_draws.clear()
                self._draws[1][key] = result
                if actor is None and result.get("audited") is True:
                    if member is None and type(result.get("request_id")) is str:
                        self._audited_draws[result["request_id"]] = result
                    elif (member is not None and result.get("request_id") == member.get("request_id")
                          and result.get("owner") == member.get("owner")
                          and result.get("report_id") == member.get("report_id")):
                        self._audited_draws[member_subject(member)] = result
        return result

    def _universal(self, draw):
        """Both local activation and the explicit Core verdict are required.
        Old openings retain their original format and still need Core preview.
        """
        if not draw or draw.get("universal") is not True:
            return False
        height = self._height()
        return height is not None and rules_for(self.genesis).universal_auditors_active(height + 1)

    def _single_signer(self, draw):
        return bool(draw and (draw.get("solo") is True or self._universal(draw)))

    def draw_of(self, opening, actor=None):
        """The draw of what an opening audits: its Gold, or its ticket without a Gold."""
        draw = self.draw(opening.report.range_number, actor, opening.member)
        # Bind every eligibility decision (job and submission) to this precise
        # opening. Keep unfiltered observations for branch/settlement handling.
        if actor is not None and draw is not None and (
                draw.get("beacon") != opening.beacon or draw.get("audited") is not False
                or draw.get("request_id") != opening.report.request
                or draw.get("report_id") != opening.report_id or draw.get("owner") != opening.report.owner
                or (actor == opening.report.owner and not self._single_signer(draw))):
            return dict(draw, drawn=False)
        return draw

    def foreign_beacon(self, beacon):
        """A signed opening whose Gold is not this branch's claim of its range. Its beacon unknown here, or
        known off the best chain: an honest neighbour on another branch, which may become this node's branch
        (None: judged again later, no strike, never refused for good). Its beacon on this node's best chain: the
        claim block below it is shared by every branch holding that beacon, so no honest node could have
        accepted it (False, a strike)."""
        try:
            header = self.rpc.call("getblockheader", [beacon])
        except CoreRpcError:
            return None  # not a block this node knows: maybe a branch it has not seen yet
        if type(header) is not dict or type(header.get("confirmations")) is not int:
            return None
        return False if header["confirmations"] > 0 else None

    @staticmethod
    def _core_verdict(error):
        """A Core refusal at this head: None when this node may simply lag, else False (strike)."""
        if isinstance(error, CoreRpcError) and error.code in (RPC_INVALID_PARAMETER, RPC_VERIFY_ERROR):
            return None if str(error) in NOT_YET else False
        return None

    # ------------------------------------------------------------------ persistence (own Golds only)
    def _db(self):
        db = sqlite3.connect(self.database, timeout=2)
        db.execute("""CREATE TABLE IF NOT EXISTS open_gold_own (genesis TEXT NOT NULL, request TEXT NOT NULL,
                      report TEXT NOT NULL, counts TEXT NOT NULL, proof TEXT NOT NULL, PRIMARY KEY(genesis,request))""")
        # An own Gold opened here keeps its row until settled, with the beacon of its opening: after a restart and a
        # reorganisation that moved the beacon, it is opened again (auditor note on 043e2a3, 10 Dec 2026).
        db.execute("""CREATE TABLE IF NOT EXISTS open_gold_opened (genesis TEXT NOT NULL, request TEXT NOT NULL,
                      beacon TEXT NOT NULL, PRIMARY KEY(genesis,request))""")
        return db

    def _load(self):
        if self.database is None or self.count_helper is None:
            return
        with closing(self._db()) as db:
            rows = db.execute("SELECT report,counts,proof FROM open_gold_own WHERE genesis=?", (self.genesis,)).fetchall()
            opened = dict(db.execute("SELECT request,beacon FROM open_gold_opened WHERE genesis=?", (self.genesis,)))
        for report, counts, proof in rows:
            try:
                item = json.loads(report)
                report = GoldReport(item["chain"], item["request"], item["range"], item["round"], item["owner"],
                                    item["count_root"], item["scientific_root"], item["ticket"])
                held = (report, EarlyGoldCountProof.create(self.count_helper, json.loads(counts),
                                                           retained=json.loads(proof)))
                if report.request in opened:
                    # Opened before the restart: its opening comes back from the neighbours; opened again only
                    # if the beacon moved meanwhile (step).
                    self.opened_own[report.request] = held
                    self.opened_beacons[report.request] = opened[report.request]
                else:
                    self.own[report.request] = held
            except (KeyError, TypeError, ValueError, OSError):
                self.stats["errors"] += 1

    def _forget_own(self, request):
        """Settled: its rows go."""
        self.own.pop(request, None)
        if self.database is not None:
            with closing(self._db()) as db, db:
                db.execute("DELETE FROM open_gold_own WHERE genesis=? AND request=?", (self.genesis, request))
                db.execute("DELETE FROM open_gold_opened WHERE genesis=? AND request=?", (self.genesis, request))

    def _mark_opened(self, request, beacon):
        """Opened at beacon: kept in memory and on disk until settled, never opened twice at one beacon."""
        self.own.pop(request, None)
        self.opened_beacons[request] = beacon
        if self.database is not None:
            with closing(self._db()) as db, db:
                db.execute("INSERT OR REPLACE INTO open_gold_opened VALUES (?,?,?)", (self.genesis, request, beacon))

    # ------------------------------------------------------------------ miner side
    def own_gold(self, report, proof, counts=None):
        """A Gold this node claimed: it opens its audit once the beacon exists (step)."""
        if not rules_for(report.chain).open_audits or report.chain != self.genesis:
            raise OpenGoldAuditError("This chain enrolls its challengers and auditors")
        if proof.count_root != report.count_root:
            raise OpenGoldAuditError("The count proof belongs to another report")
        with self._lock:
            self.own[report.request] = (report, proof)
        if self.database is not None and counts is not None:
            wire = dict(chain=report.chain, request=report.request, range=report.range_number,
                        round=report.round_index, owner=report.owner, count_root=report.count_root,
                        scientific_root=report.scientific_root, ticket=report.assigned_ticket)
            with closing(self._db()) as db, db:
                db.execute("INSERT OR REPLACE INTO open_gold_own VALUES (?,?,?,?,?)",
                           (self.genesis, report.request, json.dumps(wire, sort_keys=True),
                            json.dumps([str(int(c)) for c in counts]), json.dumps(proof.pending_state())))

    def _open_own(self):
        if self.challenger is None:
            return
        for request, (report, proof) in list(self.own.items()):
            if request in self.openings:
                self.own.pop(request, None)
                continue
            draw = self.draw(report.range_number)
            if draw is None or draw.get("request_id") != report.request:
                continue
            if draw.get("audited"):
                retirement = self._gone(request, self._height())
                with self._lock:
                    if retirement and self._still_gone(request, retirement):
                        self._forget_own(request)
                continue
            self._back(request)
            if draw.get("autonomous") is True or "beacon" not in draw:
                continue  # No owner opening for a deposited report or before the beacon.
            opening = open_audit(report, draw["beacon"], self.challenger.script, self._sign, proof)
            if opening.seed != draw.get("seed"):
                raise OpenGoldAuditError("The engine's audit seed differs from Core's")
            data = OpeningKind.encode(self.genesis, opening)
            with self._lock:
                try:
                    self._save_opening(opening, data)
                except CoreObservationError:
                    continue  # Keep the owner's retained proof available for a later step.
                self.openings[request] = (opening, data)
                self.opened_own[request] = (report, proof)
                while len(self.opened_own) > MAX_OPEN_AUDITS:
                    del self.opened_own[next(iter(self.opened_own))]
            self.stats["opened"] += 1
            self._mark_opened(request, opening.beacon)

    def _orphan_beacon(self, opening, head):
        """A missing draw is not evidence that a branch was lost."""
        if head is None:
            return False
        try:
            header = self.rpc.call("getblockheader", [opening.beacon])
            return (type(header) is dict and header.get("hash") == opening.beacon
                    and type(header.get("confirmations")) is int and header["confirmations"] < 0
                    and self._head() == head)
        except (CoreRpcError, *READ_UNAVAILABLE):
            return False

    def _park_branch(self, opening, data):
        """A different beacon was observed. Move only the unchanged public proof.
        Keep all its answer bytes in the original outbox until depth-confirmed settlement."""
        if self._answer_store is None:
            return False
        key = self.genesis, opening.subject, opening.beacon
        try:
            with self._lock, closing(sqlite3.connect(self._answer_store, timeout=0)) as db, db:
                db.execute("""CREATE TABLE IF NOT EXISTS open_audit_branches (
                    genesis TEXT NOT NULL, subject TEXT NOT NULL, beacon TEXT NOT NULL,
                    lane TEXT NOT NULL, member TEXT NOT NULL, opening BLOB NOT NULL,
                    PRIMARY KEY(genesis,subject,beacon))""")
                db.execute("""CREATE INDEX IF NOT EXISTS open_audit_branch_draw
                              ON open_audit_branches(genesis,subject,lane,member)""")
                copied = db.execute("""INSERT OR IGNORE INTO open_audit_branches
                    SELECT genesis,subject,beacon,?,?,opening FROM open_audit_openings
                    WHERE genesis=? AND subject=? AND beacon=? AND opening=?""",
                    (str(opening.report.range_number), json.dumps(opening.member, sort_keys=True), *key, data))
                if copied.rowcount:
                    db.execute("""DELETE FROM open_audit_openings
                                  WHERE genesis=? AND subject=? AND beacon=? AND opening=?""", (*key, data))
                    return True
        except sqlite3.Error:
            self.stats["errors"] += 1
            self._replay_pending = True
        return False

    def _returning_draws(self, head):
        """At most one indexed page of branch identities per head. Read no archived
        proof or reply until Core names that particular beacon again."""
        if self._answer_store is None:
            return []
        try:
            with closing(sqlite3.connect(self._answer_store, timeout=0)) as db:
                if not db.execute("SELECT 1 FROM sqlite_master WHERE name='open_audit_branches'").fetchone():
                    return []
                page = db.execute("""SELECT DISTINCT subject,lane,member FROM open_audit_branches
                    WHERE genesis=? AND (subject,lane,member) > (?,?,?)
                    ORDER BY subject,lane,member LIMIT ?""",
                    (self.genesis, *self._branch_cursor, MAX_OPEN_AUDITS + 1)).fetchall()
                self._branch_cursor = page[-2] if len(page) > MAX_OPEN_AUDITS else ("", "", "")
                matches = []
                for subject, lane, encoded in page[:MAX_OPEN_AUDITS]:
                    try:
                        draw = self.draw(int(lane), None, json.loads(encoded))
                        if not draw or self._draws[0] != head:
                            continue
                        if draw.get("audited"):
                            if subject in self._audited_draws:
                                self._settle_if_gone(subject, self._height())
                            continue
                        beacon = draw.get("beacon")
                        if beacon and db.execute("""SELECT 1 FROM open_audit_branches
                                WHERE genesis=? AND subject=? AND beacon=?""",
                                (self.genesis, subject, beacon)).fetchone():
                            matches.append((subject, beacon))
                    except (CoreRpcError, *READ_UNAVAILABLE, KeyError, ValueError, TypeError):
                        continue
                return matches
        except sqlite3.Error as error:
            if _store_busy(error):
                self._replay_busy = True
            self.stats["errors"] += 1
            return []

    def _queue_opening(self, key, data, *, from_peer=False):
        """A simultaneous writer must not make an owner stay online.

        Only a locked primary can use this bounded inbox. Never acknowledge
        bytes on the strength of the in-memory place retry alone.
        """
        with closing(sqlite3.connect(self._answer_store, timeout=0)) as source, \
                closing(sqlite3.connect(self._opening_inbox, timeout=0)) as db, db:
            db.execute("BEGIN IMMEDIATE")
            db.execute("""CREATE TABLE IF NOT EXISTS pending (
                genesis TEXT NOT NULL, subject TEXT NOT NULL, beacon TEXT NOT NULL,
                opening BLOB NOT NULL, PRIMARY KEY(genesis,subject,beacon))""")
            unreadable = False
            try:
                tables = {r[0] for r in source.execute("SELECT name FROM sqlite_master WHERE type='table'")}
                for table in ("open_audit_openings", "open_audit_branches"):
                    if table in tables:
                        prior = source.execute(f"SELECT opening FROM {table} WHERE genesis=? AND subject=? AND beacon=?",
                                               key).fetchone()
                        if prior is not None:
                            if prior[0] == data:
                                return
                            raise CoreObservationError("Another audit opening is awaiting revalidation")
            except sqlite3.Error as error:
                if not from_peer or not _store_busy(error):
                    raise
                # A peer has no retrying client. An exclusive commit can
                # block even the lookup on the primary. Keep this verified
                # opening in the bounded inbox until the normal tie-break.
                unreadable = True
            db.execute("""INSERT OR IGNORE INTO pending
                       SELECT ?,?,?,? WHERE (SELECT COUNT(*) FROM pending WHERE genesis=?) < ?""",
                       (*key, data, self.genesis, MAX_OPEN_AUDITS))
            if db.execute("SELECT opening FROM pending WHERE genesis=? AND subject=? AND beacon=?",
                          key).fetchone() != (data,):
                raise CoreObservationError("The audit opening inbox could not accept this proof")
        self._inbox_pending = True
        if unreadable:
            # A local miner must still pass the primary lookup before ack.
            self._opening_retry.add((key[1], key[2]))

    def _drain_openings(self):
        # A crash between the two commits only replays identical signed bytes.
        # The regular journal replay verifies the draw, branch and signatures.
        with self._lock:
            try:
                with closing(sqlite3.connect(self._opening_inbox, timeout=0)) as db, db:
                    db.execute("BEGIN IMMEDIATE")
                    if not db.execute("SELECT 1 FROM sqlite_master WHERE name='pending'").fetchone():
                        self._inbox_pending = False
                        return
                    rows = db.execute("SELECT subject,beacon,opening FROM pending WHERE genesis=?",
                                      (self.genesis,)).fetchall()
                    for subject, beacon, data in rows:
                        key = self.genesis, subject, beacon
                        try:
                            opening = OpeningKind(self)._opening(data)
                            if (opening.subject, opening.beacon) != (subject, beacon):
                                raise ValueError("Mismatched pending opening")
                            self._save_opening(opening, data, draining=True)
                        except (ValueError, KeyError, TypeError, RecursionError):
                            self.stats["errors"] += 1
                            continue
                        except CoreObservationError:
                            return  # Keep the uncommitted proof for the next turn, even at this head.
                        self._replay_pending, self._replay_wait_head = True, None
                        db.execute("DELETE FROM pending WHERE genesis=? AND subject=? AND beacon=? AND opening=?",
                                   (*key, data))
                    more = db.execute("SELECT 1 FROM pending WHERE genesis=?", (self.genesis,)).fetchone()
                self._inbox_pending = bool(more)
            except sqlite3.Error:
                self.stats["errors"] += 1

    def _save_opening(self, opening, data, *, draining=False, from_peer=False):
        """Keep public signed bytes before acknowledgement, even without any answer.
        Callers serialize with the same lock as branch changes and retirement."""
        if self._answer_store is None:
            return
        key = self.genesis, opening.subject, opening.beacon
        try:
            with closing(sqlite3.connect(self._answer_store, timeout=0)) as db, db:
                db.execute("""CREATE TABLE IF NOT EXISTS open_audit_openings (
                    genesis TEXT NOT NULL, subject TEXT NOT NULL, beacon TEXT NOT NULL, opening BLOB NOT NULL,
                    PRIMARY KEY(genesis,subject,beacon))""")
                # A reader can lose its lock race just before a successful
                # write. Recheck the exact key inside this write transaction.
                db.execute("BEGIN IMMEDIATE")
                archived = db.execute("SELECT 1 FROM sqlite_master WHERE name='open_audit_branches'").fetchone()
                query = "SELECT opening FROM open_audit_openings WHERE genesis=? AND subject=? AND beacon=?"
                if archived:
                    query += " UNION ALL SELECT opening FROM open_audit_branches WHERE genesis=? AND subject=? AND beacon=?"
                previous = db.execute(query, key * 2 if archived else key).fetchone()
                if previous is not None and type(previous[0]) is bytes:
                    if previous[0] == data:
                        return
                    if _digest(previous[0]) < _digest(data):
                        if draining:
                            return  # A preferred nonce already reached the main journal.
                        # Only replay can authorise the saved bytes for this head.
                        self._replay_pending = True
                        raise CoreObservationError("Another audit opening is awaiting revalidation")
                if archived:
                    changed = db.execute("""UPDATE open_audit_branches SET opening=?
                                            WHERE genesis=? AND subject=? AND beacon=?""", (data, *key))
                    if changed.rowcount:
                        return
                # Bound the active journal to the existing active and aside budgets. A full
                # journal never evicts an unsettled entry to acknowledge a new one.
                kept = db.execute("""INSERT OR REPLACE INTO open_audit_openings
                    SELECT ?,?,?,? WHERE EXISTS (SELECT 1 FROM open_audit_openings
                    WHERE genesis=? AND subject=? AND beacon=?) OR
                    (SELECT COUNT(*) FROM open_audit_openings WHERE genesis=?) < ?""",
                    (*key, data, *key, self.genesis, MAX_OPEN_AUDITS * (1 + MAX_ASIDE_BEACONS)))
                if not kept.rowcount:
                    raise CoreObservationError("The audit opening journal is full")
        except sqlite3.Error as error:
            if not draining and self._opening_inbox is not None and _store_busy(error):
                try:
                    return self._queue_opening(key, data, from_peer=from_peer)
                except sqlite3.Error as inbox_error:
                    raise CoreObservationError("Could not save the pending opening, please retry") from inbox_error
            self.stats["errors"] += 1
            raise CoreObservationError("Could not save the audit opening, please retry") from error

    def _retry_openings(self):
        # A relay delivery has no client to retry. Keep using the verified
        # opening in memory even while another SQLite writer holds the database.
        with self._lock:
            for subject, beacon in tuple(self._opening_retry):
                held = self.openings.get(subject)
                if held is None or held[0].beacon != beacon:
                    held = self.aside.get(subject, {}).get(beacon)
                if held is not None:
                    try:
                        self._save_opening(held[0], held[1])
                    except CoreObservationError:
                        continue
                self._opening_retry.discard((subject, beacon))

    # ------------------------------------------------------------------ auditor side
    # A reply acknowledged to a miner must outlive the relay process.
    # Retain exactly the signed wire pair. It is not a receipt and cannot
    # stand in for the current Core draw or the two answer checks.
    def _save_answer(self, opening, actor, data):
        if self._answer_store is None:
            return  # stateless, in-process users without a settlement database
        try:
            with closing(sqlite3.connect(self._answer_store, timeout=.2)) as db, db:
                db.execute("""CREATE TABLE IF NOT EXISTS open_audit_outbox (
                    genesis TEXT NOT NULL, subject TEXT NOT NULL, beacon TEXT NOT NULL,
                    actor TEXT NOT NULL, opening BLOB NOT NULL, answer BLOB NOT NULL,
                    PRIMARY KEY(genesis,subject,beacon,actor))""")
                db.execute("""INSERT OR REPLACE INTO open_audit_outbox VALUES(?,?,?,?,?,?)""",
                           (self.genesis, opening.subject, opening.beacon, actor,
                            OpeningKind.encode(self.genesis, opening), data))
        except sqlite3.Error as error:
            self.stats["errors"] += 1
            raise CoreObservationError("Could not save the audit answer, please retry") from error

    def _recover_answers(self, current=None, *, head=None, returning=()):
        """Replay a verified opening on handoff, or restore it without any neighbour on step()."""
        if self._answer_store is None:
            return
        try:
            # A targeted retry skips the zero-timeout branch lookup. Remain nonblocking.
            timeout = 0 if head is not None and self._retry_returning else .2
            with closing(sqlite3.connect(self._answer_store, timeout=timeout)) as db:
                tables = {r[0] for r in db.execute("""SELECT name FROM sqlite_master WHERE type='table'
                          AND name IN ('open_audit_openings','open_audit_outbox','open_audit_branches')""")}
                rows = []
                where, args = " WHERE genesis=?", (self.genesis,)
                if current is not None:
                    where += " AND subject=? AND beacon=?"
                    args += (current.subject, current.beacon)
                archived = "open_audit_branches" in tables
                previous = self.openings.get(current.subject) if current is not None else None
                pending = previous is None or previous[0].beacon != current.beacon
                if 'open_audit_openings' in tables and pending:
                    sql = "SELECT subject,beacon,NULL,opening,NULL FROM open_audit_openings"
                    rows.extend(db.execute(sql + where, args))
                if "open_audit_outbox" in tables:
                    answers = "SELECT subject,beacon,actor,opening,answer FROM open_audit_outbox AS r"
                    visible = ""
                    if archived and current is None:
                        visible = """ AND NOT EXISTS (SELECT 1 FROM open_audit_branches AS b
                            WHERE b.genesis=r.genesis AND b.subject=r.subject AND b.beacon=r.beacon)"""
                    rows.extend(db.execute(answers + where + visible, args))
                if archived and pending:
                    for key in (returning if current is None else [(current.subject, current.beacon)]):
                        exact = " WHERE genesis=? AND subject=? AND beacon=?"
                        params = (self.genesis, *key)
                        rows.extend(db.execute("SELECT subject,beacon,NULL,opening,NULL FROM open_audit_branches"
                                               + exact, params))
                        if current is None and "open_audit_outbox" in tables:
                            rows.extend(db.execute(answers + exact, params))
                if rows:
                    # Reserve the first slots for previously answered draws.
                    # Replay their preferred opening before checking saved replies
                    # against it. A reply can include an older, valid nonce.
                    replies_by_draw = {}
                    for subject, beacon, actor, _, _ in rows:
                        if actor is not None:
                            key = subject, beacon
                            replies_by_draw[key] = replies_by_draw.get(key, 0) + 1
                    rows.sort(key=lambda row: (-replies_by_draw.get(row[:2], 0), row[2] is not None))
        except sqlite3.Error as error:
            if head is not None and _store_busy(error):
                self._replay_busy = True
            elif head is not None:
                self._retry_returning = ()
            self._replay_pending = True
            self._replay_wait_head = head
            self.stats["errors"] += 1
            return
        openings, replies = OpeningKind(self), AnswerKind(self)
        remaining = retry = False
        returning_keys = set(returning)
        interrupted = set()
        for subject, beacon, actor, opening_data, answer_data in rows:
            try:
                if subject in self.settled:
                    continue
                if not isinstance(opening_data, bytes):
                    raise ValueError("Invalid saved opening bytes")
                opening = openings._opening(opening_data)
                if (subject, beacon) != (opening.subject, opening.beacon):
                    raise ValueError("Mismatched saved opening")
                if actor is not None:
                    if not isinstance(answer_data, bytes):
                        raise ValueError("Invalid saved answer bytes")
                    item = replies._item(answer_data)
                    if (subject, beacon, actor) != (item["request"], item["beacon"], item["actor"]):
                        raise ValueError("Mismatched saved answer")
                # Another valid nonce may have won the opening tie-break.
                # Verify the signed answer against the actual retained opening,
                # never force an old nonce (or beacon) back into the draw.
                held = self.openings.get(subject)
                if (held is None or held[0].beacon != beacon
                        or (held[0].beacon == beacon and _digest(opening_data) < _digest(held[1]))):
                    answered = (subject, beacon) in replies_by_draw
                    verdict = openings.verify(opening_data, replay_answer=answered)
                    if verdict is not True:
                        if actor is None and verdict is not False:
                            draw = self.draw_of(opening)
                            moved = (draw and draw.get("beacon") and draw["beacon"] != beacon
                                     and not draw.get("audited"))
                            if moved or (not draw and self._orphan_beacon(opening, head)):
                                if self._park_branch(opening, opening_data):
                                    continue
                        # Only a positive settlement plus the normal depth
                        # proof permits deletion. STALE alone may mean capacity.
                        if not (verdict is STALE and subject not in self.openings
                                and subject in self._audited_draws
                                and self._settle_if_gone(subject, self._height())):
                            remaining = True
                            if verdict is None and subject not in self._audited_draws:
                                # A different known beacon cannot change at this head.
                                # A transient absence or an unavailable preview can.
                                draw = self.draw_of(opening)
                                if draw and draw.get("beacon") == beacon:
                                    retry = True
                                    if (subject, beacon) in returning_keys:
                                        interrupted.add((subject, beacon))
                        continue
                    openings.deliver(opening_data, recovering=True, replay_answer=answered)
                    held = self.openings.get(subject)
                if held is None or held[0].beacon != beacon:
                    remaining = True
                    continue
                if actor is None:
                    continue  # An opening alone never grants an answer or a receipt.
                valid = replies.verify(answer_data)
                if valid is not True:
                    remaining = True
                    retry |= valid is None
                    if valid is None and (subject, beacon) in returning_keys:
                        interrupted.add((subject, beacon))
                    continue
                with self._lock:
                    if self.openings.get(subject) is held:
                        replies.deliver(answer_data)
                    else:
                        remaining = retry = True
                        if (subject, beacon) in returning_keys:
                            interrupted.add((subject, beacon))
            except (ValueError, KeyError, TypeError, RecursionError):
                self.stats["errors"] += 1
                remaining = True
            except (CoreRpcError, *READ_UNAVAILABLE):
                self.stats["errors"] += 1
                remaining = retry = True
                if (subject, beacon) in returning_keys:
                    interrupted.add((subject, beacon))
        if current is None:
            self._retry_returning = ()
            self._replay_pending = remaining
            # Only one immediate retry per head for an interrupted preview.
            # An unchanged draw or a persistently unavailable store must wait.
            self._replay_wait_head = head
            if retry and self._transient_retry_head != head:
                self._transient_retry_head = head
                self._replay_wait_head = None
                # Archived draws are invisible to the ordinary replay query. Keep only
                # interrupted identities from this page for the one same-head retry.
                self._retry_returning = tuple(key for key in returning if key in interrupted)

    def _park_idle_replay(self):
        # A returning branch can make an answered draw eligible after all
        # places filled. Only park a durable, untouched opening. Its row is
        # still in the replay list, after all answered draws. Caller holds the lock.
        for key in reversed(self.openings):
            if (key in self._idle_replay and key not in self._busy and key not in self.answers
                    and key not in self.receipt_pieces and key not in self.gone
                    and key not in self.own and key not in self.opened_own):
                self._idle_replay.discard(key)
                self._display_places.pop(key, None)
                self._place_retry.pop(key, None)
                del self.openings[key]
                return True
        return False

    def _retire_answers(self, subject):
        if self._answer_store is None:
            return
        try:
            with closing(sqlite3.connect(self._answer_store, timeout=.2)) as db, db:
                if db.execute("SELECT 1 FROM sqlite_master WHERE name='open_audit_branches'").fetchone():
                    db.execute("DELETE FROM open_audit_branches WHERE genesis=? AND subject=?", (self.genesis, subject))
                if db.execute("SELECT 1 FROM sqlite_master WHERE name='open_audit_openings'").fetchone():
                    db.execute("DELETE FROM open_audit_openings WHERE genesis=? AND subject=?", (self.genesis, subject))
                if db.execute("SELECT 1 FROM sqlite_master WHERE name='open_audit_outbox'").fetchone():
                    db.execute("DELETE FROM open_audit_outbox WHERE genesis=? AND subject=?", (self.genesis, subject))
        except sqlite3.Error:
            # No stale row may be trusted after a restart. Replay checks the draw.
            self.stats["errors"] += 1

    def _record_answers(self, opening, answers, actor=None):
        """A drawn identity answered through this node (itself, its light miner, or a Light Miner a door
        serves): kept and relayed, or a dissent. Returns True when kept, False for a dissent."""
        actor = self.me if actor is None else actor
        request = opening.subject
        committed = opening.sampled_counts()
        counts = tuple(int(c) for answer in answers for c in answer["counts"])
        if counts != committed:
            # This author counted differently: it says so in its log and never signs a receipt for it.
            with self._lock:  # verify() walks the table from the relay's thread
                self.dissent[(request, actor)] = counts
                while len(self.dissent) > MAX_DISSENTS:
                    del self.dissent[next(iter(self.dissent))]
                self.stats["dissent"] += 1
            return False
        data = AnswerKind.encode(self.genesis, opening, actor, answers)
        with self._lock:
            self._save_answer(opening, actor, data)
            self.answers.setdefault(request, {})[actor] = (answers, data)
        self.stats["answered"] += 1
        return True

    def _answer_one(self, opening, work):
        request = opening.subject
        try:
            answers = self.answer(opening.audit, work)
            with self._lock:
                if self.openings.get(request, (None,))[0] == opening:
                    self._record_answers(opening, answers)
        except Exception:
            self.stats["errors"] += 1
        finally:
            with self._lock:
                self._busy.discard(request)

    def _answer_drawn(self, opening, draw):
        request = opening.subject
        own = self.me == opening.report.owner and not self._single_signer(draw)
        if (self.answer is None or self.handoff or own or self.me == opening.challenger
                or self.me in self.answers.get(request, {}) or request in self._busy
                or (request, self.me) in self.dissent):
            return
        if not (self.draw_of(opening, self.me) or {}).get("drawn"):
            return
        if not all(key in draw for key in ("start", "end", "target_numerator", "target_denominator")):
            return
        # The range and the target come from this node's own Core; the ticket id only names the native jobs.
        work = dict(ticket=opening.report.request, start=draw["start"], end=draw["end"],
                    target_numerator=draw["target_numerator"], target_denominator=draw["target_denominator"],
                    solo=self._single_signer(draw))
        with self._lock:
            if self.openings.get(request, (None,))[0] is not opening:
                return
            self._idle_replay.discard(request)
            self._busy.add(request)
        self._worker.submit(self._answer_one, opening, work)

    def jobs_from_block(self, block, curve, admits, historical):
        """One local block snapshot. A2 needs no work exchange with its author.

        The caller supplies the branch assignment check and the old path.
        Nothing is retired on a missing draw, a missing beacon or a moving tip.
        """
        rules = rules_for(self.genesis)
        if type(block["height"]) is not int or block["height"] < 0:
            raise OpenGoldAuditError("Invalid placing height")
        if not rules.autonomous_audits_active(block["height"]):
            return historical()
        from autonomous_audits import AuditJob

        head = self.gateway._head()
        if not head.get("ready") or head["head_height"] <= block["height"]:
            return ()
        tip = head["head_hash"]
        jobs = []
        for placed in reports_in_block(rules, block, self.genesis, curve, self._verify, admits, historical):
            draw = self._draw_at(tip, placed.deposit.report.range_number, None, placed.member)
            if draw and not draw["audited"] and draw.get("beacon"):
                jobs.append(AuditJob.from_draw(rules, placed, head["head_height"], draw))
        return tuple(jobs) if self._head() == tip else ()

    def qualify_placed(self, job, curve, answers):
        """Verify both answers and enter the ordinary branch-aware receipt queue."""
        r = job.draw.report
        head = self._head()
        if (head is None or self.genesis != r.chain or
                not rules_for(self.genesis).autonomous_audits_active(job.placed.height)):
            return None
        draw = self._draw_at(head, r.range_number, None, job.placed.member)
        from autonomous_audits import AuditJob
        if getattr(job, "prior", False):
            # Audited before its block on the tip its auditors read (Alex, 16 Dec 2026): that draw stays the
            # audit's; Core judges the receipt on that anchor (PriorAnchorAllowed).
            if (not draw or draw["audited"] or draw.get("claim_block") != job.placed.block or
                    draw.get("report_id") != r.identity[::-1].hex() or
                    not self._prior_anchor_allowed(job.placed.block, job.placed.height, job.draw.beacon)):
                return None
            current = job
        else:
            if (not draw or draw["audited"] or draw.get("beacon") != job.draw.beacon or
                    draw.get("claim_block") != job.placed.block or draw.get("report_id") != r.identity[::-1].hex()):
                return None
            current = AuditJob.from_draw(rules_for(self.genesis), job.placed, self._height(), draw)
        encoded = qualify_autonomous(current, curve, answers, self._verify, self.rpc.call)
        if self._head() != head:
            return None
        subject = job.placed.subject
        piece = ReceiptKind.encode(self.genesis, r.request, r.range_number, encoded, job.placed.member)
        with self._lock:
            # A reorg can change the beacon while retaining this subject.
            # Only a receipt already checked for this same beacon is redundant.
            if subject in self.receipt_pieces and self.anchors.get(subject, (None, None))[1] == job.draw.beacon:
                return None
            self._back(subject)
            self.anchors[subject] = (encoded, job.draw.beacon)
            self.receipt_pieces[subject] = piece
            self.stats["qualified"] += 1
        return encoded

    def _qualify(self, opening, draw=None):
        request = opening.subject
        if request in self.receipt_pieces:
            return
        solo = self._single_signer(draw)
        answers = [answer for answers, _ in self.answers.get(request, {}).values() for answer in answers]
        if len({answer["actor"] for answer in answers}) < (1 if solo else 2):
            return
        try:
            receipt = qualify(self.rpc.call, opening, answers, solo)
        except (OpenGoldAuditError, CoreRpcError, *READ_UNAVAILABLE):
            return  # not two drawn authors at this head yet: the window widens with each block
        with self._lock:
            if self.openings.get(request, (None,))[0] != opening:
                return
            self.anchors[request] = (receipt, opening.beacon)
            self.receipt_pieces[request] = ReceiptKind.encode(self.genesis, opening.report.request,
                                                              opening.report.range_number, receipt, opening.member)
        self.stats["qualified"] += 1

    # ------------------------------------------------------------------ light miner (owned HTTP routes)
    def _require_served(self, actor):
        """The miners this node hands open audits to: its own Work identity, and on a door any Light Miner.
        Returns True for a miner other than the node's own. The caller (open_audit_route) already checked
        that the request is signed by this actor; nothing else is taken on trust from it: its reports must
        be its own, its opening is checked by Core, its answers are signed and it must be drawn."""
        if actor == self.me:
            return False
        if getattr(self.gateway, "light_door", None) is None:
            raise InvalidScope("Open audits are handed to this node's own Work identity only")
        if self.challenger is not None and actor == self.challenger.script:
            raise InvalidScope("The challenger key never mines and never answers")
        return True

    @staticmethod
    def _may_be_drawn(draw, actor):
        """Read from the draw Core already gave for this range, without a Core call per stranger: the
        authors it ranked, or everyone but the miner while the chain has too few authors (bootstrap)."""
        return draw.get("bootstrap") is True or actor in (draw.get("ranked") or ())

    def _show_own_member(self, report, found, member, draw):
        """Tab 02 may show an inclusion before its beacon. Bind the report to this owner's exact leaf.

        report_place already read the root for this block. Only use that cached observation here,
        never add a Core read or change the audit dialogue for a display failure.
        """
        try:
            if (draw.get("audited") is not False or draw.get("owner") != report.owner
                    or draw.get("request_id") != report.request or draw.get("report_id") != member["report_id"]):
                return
            batches = self.gateway.gold_settlement.batches
            root = getattr(batches, "_block_roots", {}).get(found["block"])
            if not root or report.batch_root(found["position"], found["path"], owned=True) != root:
                return
            key = (report.range_number, None, tuple(sorted(member.items())))
            with self._lock:
                if self._draws[1].get(key) is draw:
                    self._display_members[report.request] = (report.range_number, report.owner, member["report_id"],
                                                             found["block"], found["height"], draw)
        except (AttributeError, KeyError, TypeError, ValueError, OverflowError):
            return

    def own_openings_pending(self, fresh=OWN_PENDING_FRESH):
        """Only a confirmed zero authorizes an immediate close. A long round can leave
        an older, unresolved subject on a later page. Such a subject makes a zero
        unknown, without renewing a positive count or Horizon's wait for the miner."""
        with self._lock:
            now = time.monotonic()
            if self._own_seen is None or now - self._own_seen > fresh:
                return None
            count, stale = 0, self._own_incomplete
            for subject, seen in self._own_pending.items():
                if subject in self.openings:
                    continue
                if now - seen <= fresh:
                    count += 1
                else:
                    stale = True
            return None if stale and not count else count

    def own_members_for_display(self, head_hash):
        with self._lock:
            if head_hash != self._draws[0]:
                return {}
            return dict(self._display_members)

    def relayed_members_for_display(self, head_hash):
        """A draw alone never proves inclusion. Join the verified path and the
        current, owner-specific draw without making a new RPC from the page."""
        with self._lock:
            if head_hash != self._draws[0]:
                return {}
            matched = []
            for subject, (opening, height) in self._display_places.items():
                held = self.openings.get(subject)
                if held is None or held[0] != opening:
                    continue
                report, member = opening.report, opening.member
                key = (report.range_number, None, tuple(sorted(member.items())))
                draw = self._draws[1].get(key)
                if (draw is None or draw.get("audited") is not False or draw.get("beacon") != opening.beacon
                        or draw.get("request_id") != report.request or draw.get("owner") != report.owner
                        or draw.get("report_id") != member["report_id"]):
                    continue
                matched.append((report, member, height, draw))

        # Decode outside the audit lock. pgnpreviewearlyaudit verified this
        # opening's lease. A raw miner_work report alone does not bind an hour.
        rows = {}
        for report, member, height, draw in matched:
            deadline = None
            if rules_for(self.genesis).self_reservation:
                try:
                    deadline = SelfReservation.from_lease(self.genesis, report.request, report.range_number,
                                                          report.owner, report.assigned_ticket).deadline
                except (TypeError, ValueError, IndexError):
                    pass
            row = (report.range_number, report.owner, member["report_id"], member["block"], height, draw)
            rows[report.request, report.owner] = row, deadline
        return rows

    def miner_work(self, actor, reports, *, worker=0):
        """What the light miner does next: the drawn audits it should answer (opening and work read from this
        node's Core) and, among the reports it still holds, its claimed Golds whose beacon exists (to open)."""
        served = self._require_served(actor)
        if type(reports) is not list or len(reports) > MAX_MINER_REPORTS:
            raise InvalidScope("Expected at most %d retained reports" % MAX_MINER_REPORTS)
        answer, to_open, settled, audited = [], [], [], []
        pending, resolved = set(), set()
        height = self._height()
        try:
            # The worker may consume just the FIRST job. Keep unanswered jobs eligible,
            # but a failed handoff must not hide every later one. One cursor per actor.
            with self._lock:
                items = list(self.openings.items())
                after, _, _ = self._answer_after.get(actor, (None, (), None))
            start = next((i + 1 for i, (subject, _) in enumerate(items) if subject == after), 0)
            for offset in range(len(items)):
                request, (opening, _) = items[(start + offset) % len(items)]
                if len(answer) >= MAX_MINER_JOBS:
                    break
                if (actor == opening.challenger or actor in self.answers.get(request, {})
                        or (request, actor) in self.dissent or request in self.settled):
                    continue
                with self._lock:
                    card, until = self._card_handout.get((request, actor), (worker, 0.0))
                if card != worker and time.monotonic() < until:
                    continue  # handed to a sibling card of this identity a moment ago
                try:
                    draw = self.draw_of(opening)
                except CoreRpcError:
                    continue  # a ticket whose block left this branch
                if (draw is None or draw.get("audited") or draw.get("request_id") != opening.report.request
                        or not all(key in draw for key in WORK_FIELDS)):
                    continue
                own = actor == opening.report.owner
                # The same post-beacon Core draw governs local and served miners.
                if own and not self._single_signer(draw):
                    continue
                if served and not (self._may_be_drawn(draw, actor) or self._universal(draw)):
                    continue
                try:
                    if not (self.draw_of(opening, actor) or {}).get("drawn"):
                        continue
                except CoreRpcError:
                    continue
                work = _work_of(draw, opening.report.request)
                if own:
                    work["solo"] = True  # compact_audit_worker answers its own Gold only when told so
                with self._lock:
                    if self.openings.get(request, (None,))[0] is not opening:
                        continue
                    # A sibling can claim the same draw while Core checks our eligibility.
                    now = time.monotonic()
                    card, until = self._card_handout.get((request, actor), (worker, 0.0))
                    if card != worker and now < until:
                        continue
                    self._idle_replay.discard(request)
                    self._card_handout[request, actor] = worker, now + CARD_HANDOUT_SECONDS
                    while len(self._card_handout) > 4 * MAX_OPEN_AUDITS:
                        self._card_handout.pop(next(iter(self._card_handout)))
                if not answer:
                    first = request
                answer.append(dict(opening=opening.to_wire(), work=work))
            page, cohort = {}, {}
            for wire in reports:
                report = report_from_wire(wire, self.genesis)
                if report.owner != actor:
                    raise InvalidScope("A retained report belongs to another miner")
                report_id = report.identity[::-1].hex()
                # A reissue may retain the same counts with a new lease.
                key = (report_id, report.range_number, report.round_index, _digest(bytes.fromhex(report.assigned_ticket)))
                page[key] = report.request
                try:
                    draw = self.draw(report.range_number)
                except CoreRpcError:
                    draw = None  # its range has no Gold claim on this branch
                subject, place = report.request, None
                if (draw is None or draw.get("request_id") != report.request or draw.get("report_id") != report_id
                        or draw.get("owner") != report.owner):
                    # Not the Gold claimed on its range: on a chain that audits every report, a ticket of a batch.
                    found = self._report_place(report, height, cohort)
                    if found is None:
                        continue
                    place = (found["block"], found["position"], tuple(found["path"]))
                    subject = ticket_subject(report.request, report.owner)
                    member = dict(block=found["block"], request_id=report.request, report_id=report_id,
                                  owner=report.owner)
                    try:
                        draw = self.draw(report.range_number, None, member)
                    except CoreRpcError:
                        continue  # its block is not on this branch any more, or Core does not audit it
                    if (draw is None or draw.get("request_id") != report.request
                            or draw.get("owner") != report.owner or draw.get("report_id") != report_id):
                        continue
                if draw.get("audited") is True:
                    resolved.add(subject)
                    # Core takes these rosettes from now on: a Gold's, and a ticket's where the rule is active.
                    if place is None or rules_for(self.genesis).ticket_rosettes_active(height + 1):
                        audited.append(report.request)
                    if self._gone(subject, height):
                        settled.append(report.request)
                    continue
                if not served and place is not None:
                    self._show_own_member(report, found, member, draw)
                self._back(subject)
                if draw.get("autonomous") is True:
                    resolved.add(subject)
                    continue  # Keep settlement tracking but never ask the owner to open it.
                if subject not in self.openings:
                    pending.add(subject)
                if subject not in self.openings and "beacon" in draw:
                    to_open.append(dict(request=report.request, beacon=draw["beacon"],
                                        **({} if place is None else {"place": place_wire(place)})))
        except CoreRpcError as error:
            raise CoreObservationError("Open audit draw unavailable") from error
        if answer:
            # M5 uses only the first reply's jobs. Advancing once per page
            # would stride over the same jobs forever (e.g. 7 pages / 7 jobs).
            # M5's first page rotates. Its remaining pages are distinct
            # proofs in increasing request order (_active, _open_audit_reports).
            # A new first page repeats an earlier proof or wraps that order.
            # Remember at most one page and one position per actor. This
            # affects only the next order, never draw eligibility or counts.
            with self._lock:
                last, initial, through = self._answer_after.pop(actor, (None, (), None))
                if (page and initial and initial.isdisjoint(page)
                        and (through is None or min(page.values()) > through)):
                    self._answer_after[actor] = last, initial, max(page.values())
                else:
                    self._answer_after[actor] = first, frozenset(page), None
                if len(self._answer_after) > MAX_OPEN_AUDITS:
                    self._answer_after.pop(next(iter(self._answer_after)))
        if not served:
            with self._lock:
                now = time.monotonic()
                self._own_seen = now
                # The worker sends [] only for an empty inventory. Any nonempty
                # page may be followed by the report that went stale between rounds.
                if not reports:
                    self._own_incomplete = False
                self._own_pending = {subject: seen for subject, seen in self._own_pending.items()
                                     if (reports or now - seen <= OWN_PENDING_FRESH)
                                     and subject not in resolved and subject not in self.openings
                                     and subject not in pending}
                self._own_pending.update(dict.fromkeys(pending, now))
                # Bound retained draw identities even if a series of forks leaves
                # unreachable subjects. Dropping evidence cannot authorize a close.
                while len(self._own_pending) > MAX_DRAWS_PER_HEAD:
                    self._own_pending.pop(next(iter(self._own_pending)))
                    self._own_incomplete = True
        return dict(challenger=self.challenger.script if self.challenger is not None else None,
                    answer=answer, open=to_open, settled=settled,
                    # Golds whose audit a block of this branch carries: Core takes their rosettes from now on.
                    audited=audited)

    def _defer_place(self, subject, observed_head=None):
        # Caller holds the lock. A branch mismatch needs a different tip, not repeated I/O.
        self._place_retry[subject] = observed_head
        if len(self._place_retry) > MAX_OPEN_AUDITS:
            self._place_retry.pop(next(iter(self._place_retry)))

    def _remember_place(self, opening, *, retry_only=False):
        """Keep the original proof. Retry transient failures and wait for a new tip on branch mismatch."""
        if opening.place is None:
            return
        batches = getattr(getattr(self.gateway, "gold_settlement", None), "batches", None)
        if batches is None:
            return
        subject = opening.subject
        with self._lock:
            held = self.openings.get(subject)
            if held is None or held[0] != opening or (retry_only and subject not in self._place_retry):
                return
            self._place_retry.pop(subject, None)
        observed_head = None
        try:
            height = self._height()
            if height is not None:
                before = self._head()
                found = batches.opening_place(opening.report, opening.place, height)
                if found is not None:
                    with self._lock:
                        current = self.openings.get(subject)
                        if current is not None and current[0] == opening and isinstance(found, dict):
                            self._display_places[subject] = opening, found.get("height")
                    return
                observed_head = before
        except (CoreRpcError, *READ_UNAVAILABLE):
            pass
        with self._lock:
            held = self.openings.get(subject)
            if held is not None and held[0] == opening:
                self._defer_place(subject, observed_head)

    def _retry_one_place(self, head):
        # No worker, timer or extra storage. Stale subjects are discarded.
        with self._lock:
            subject = next((key for key, last in self._place_retry.items() if last != head), None)
            if subject is None:
                return
            held = self.openings.get(subject)
            if held is None:
                self._place_retry.pop(subject, None)
                return
        self._remember_place(held[0], retry_only=True)

    def _report_place(self, report, height, cohort=None):
        """Where a block of this branch carries this ticket in its report batch (chains that audit every report)."""
        if not rules_for(self.genesis).report_audits_from or height is None:
            return None
        batches = getattr(getattr(self.gateway, "gold_settlement", None), "batches", None)
        if batches is None:
            return None
        try:
            found = batches.report_place(report.request, report.owner, height, report)
            if found is None:
                # A peer may have verified the opening without ever staging the whole batch.
                # Only consult the subject already accepted by this service. Do no I/O under this lock.
                with self._lock:
                    held = self.openings.get(ticket_subject(report.request, report.owner))
                if held is not None and held[0].place is not None:
                    opening = held[0]
                    if opening.report.owned_leaf == report.owned_leaf:
                        found = batches.opening_place(report, opening.place, height)
            if found is None:
                recover = getattr(self.gateway.gold_settlement, "retained_place", None)
                if recover is not None:
                    found = recover(report, height, {} if cohort is None else cohort)
        except (CoreRpcError, *READ_UNAVAILABLE):
            return None
        if found is None or not rules_for(self.genesis).reports_audited(found["height"]):
            return None
        return found

    def miner_open(self, actor, wire):
        """The light miner's opening of its own claimed Gold: it chose the nonce, signed the acknowledgement and
        opened its counts; this node adds its challenger's pledge, has Core check it, then relays it."""
        self._require_served(actor)
        if self.challenger is None:
            raise InvalidScope("This node holds no challenger key")
        exact = {"report", "beacon", "nonce", "acknowledgement", "opening"}
        if type(wire) is not dict or wire.keys() not in (exact, exact | {"place"}):
            raise InvalidScope("Expected an exact open audit opening")
        report = report_from_wire(wire["report"], self.genesis)
        if report.owner != actor:
            raise InvalidScope("Only the miner opens its own Gold")
        challenger = self.challenger.script
        try:
            place = place_from_wire(wire.get("place"))
            draft = OpenGoldAuditOpening(report, wire["beacon"], challenger, wire["nonce"], "-",
                                         wire["acknowledgement"], wire["opening"], place)
            pledge = self.challenger.sign(challenger, draft.scope.pledge(draft.seal))
            opening = OpenGoldAuditOpening(report, wire["beacon"], challenger, wire["nonce"], pledge,
                                           wire["acknowledgement"], wire["opening"], place)
        except (OpenGoldAuditError, TypeError, ValueError) as error:
            raise InvalidScope("Malformed open audit opening") from error
        if not opening.verify(self._verify):
            raise InvalidScope("The acknowledgement is not the miner's for this opening")
        request = opening.subject
        try:
            draw = self.draw_of(opening)
            if draw is None:
                raise CoreObservationError("Core is not ready for an open audit")
            if draw.get("request_id") != report.request or draw.get("audited"):
                raise InvalidScope("The opening differs from this branch's claim and beacon")
            if draw.get("beacon") != opening.beacon:
                # The branch moved since the miner read its work: it opens again at the new beacon next turn.
                raise CoreObservationError("The beacon of this Gold moved; the opening waits for the next turn")
            checked = self.rpc.call("pgnpreviewearlyaudit", [opening.beacon, opening.claim, opening.challenger,
                                                             opening.nonce, opening.pledge, opening.opening])
        except CoreRpcError as error:
            if error.code in (RPC_INVALID_PARAMETER, RPC_VERIFY_ERROR) and str(error) not in NOT_YET:
                if self._beacon_moved(opening):
                    raise CoreObservationError("The branch moved while Core checked the opening") from error
                raise InvalidScope("Core refused the opening: %s" % error) from error
            raise CoreObservationError("Core could not check the opening") from error
        if type(checked) is not dict or checked.get("counts_opening_verified") is not True:
            raise InvalidScope("Core did not verify the count opening")
        data = OpeningKind.encode(self.genesis, opening)
        if self._answer_store is not None and request not in self.openings:
            self._recover_answers(opening)
        with self._lock:
            held = self.openings.get(request)
            if held is None:
                self._save_opening(opening, data)
                self.openings[request] = (opening, data)
                self.stats["opened"] += 1
            elif (request, held[0].beacon) in self._opening_retry:
                self._save_opening(held[0], held[1])
                self._opening_retry.discard((request, held[0].beacon))
        if held is None or held[1] == data:
            self._remember_place(opening, retry_only=held is not None)
        if held is None and self._replay_pending:
            self._recover_answers(opening)
        return dict(request=request, opened=held is None)

    def _beacon_moved(self, opening):
        """After a refusal: True when this Gold's draw no longer has that beacon (the tip moved between the two
        reads), so the refusal is a race with a reorganisation, not a fault of the opening."""
        try:
            draw = self.draw_of(opening)
        except (CoreRpcError, CoreObservationError):
            return True
        return draw is None or draw.get("beacon") != opening.beacon

    def miner_answers(self, actor, request, answers):
        """The light miner's two signed answers (computed on its GPU by compact_audit_worker.answer_open_audit)."""
        self._require_served(actor)
        held = self.openings.get(request) if type(request) is str else None
        if held is None:
            raise InvalidScope("No opening is held for this Gold")
        opening = held[0]
        if actor == opening.challenger:
            raise InvalidScope("The challenger never answers")
        if actor == opening.report.owner:
            # The actor still needs both signatures and a fresh Core draw below.
            try:
                solo = self._single_signer(self.draw_of(opening))
            except CoreRpcError as error:
                raise CoreObservationError("Open audit draw unavailable") from error
            if not solo:
                raise InvalidScope("The miner answers its own Gold only under the solo bootstrap")
        if (type(answers) is not list or len(answers) != 2
                or any(type(a) is not dict or a.keys() != {"slot", "counts", "signature"} for a in answers)
                or [a["slot"] for a in answers] != [0, 1]
                or any(type(a["counts"]) is not list or len(a["counts"]) != 4
                       or any(type(c) is not int or not 0 <= c < 1 << 64 for c in a["counts"]) for a in answers)):
            raise InvalidScope("Expected two slots of four counts")
        audit = opening.audit
        for answer in answers:
            _validate_signature(answer["signature"])
            if not self._verify(actor, answer["signature"],
                                audit.answer_challenge(answer["slot"], actor, tuple(map(str, answer["counts"])))):
                raise InvalidScope("An answer is not signed by its author")
        try:
            if not (self.draw_of(opening, actor) or {}).get("drawn"):
                raise InvalidScope("This author is not drawn at the current head")
        except CoreRpcError as error:
            raise CoreObservationError("Open audit draw unavailable") from error
        with self._lock:
            if self.openings.get(request, (None,))[0] != opening:
                raise CoreObservationError("The opening changed while checking the answers")
            kept = self._record_answers(opening, [dict(answer, actor=actor) for answer in answers], actor)
        return dict(request=request, accepted=kept)

    def _settle(self, request):
        with self._lock:
            self.gone.pop(request, None)
            self.settled[request] = None
            while len(self.settled) > MAX_SETTLED:
                del self.settled[next(iter(self.settled))]
            self.openings.pop(request, None)
            self._idle_replay.discard(request)
            self._display_places.pop(request, None)
            self.answers.pop(request, None)
            self.receipt_pieces.pop(request, None)
            self.anchors.pop(request, None)
            self.opened_own.pop(request, None)
            self.opened_beacons.pop(request, None)
            self.aside.pop(request, None)
            for key in [key for key in self.dissent if key[0] == request]:
                del self.dissent[key]
            # Serialize removal with the save-before-ack path. A newly
            # accepted answer after a branch change must survive retirement.
            self._retire_answers(request)
        self._forget_own(request)  # also its retained row: a restart never reloads a settled Gold
        self.stats["settled"] += 1

    def step(self):
        """One turn: open own Golds at their beacon, answer when drawn, qualify receipts, drop settled ones."""
        head = self._head()
        if head is None:
            return
        changed = head != self._last_head
        if self._inbox_pending:
            self._drain_openings()
        # A writer can interrupt the branch lookup or the subsequent answer read.
        # Keep the interrupted page until readable, even across a head change.
        # The first branch lookup opens SQLite with timeout=0. While busy,
        # skip the more expensive answer read and proceed with the other work.
        retry_store = self._retry_branch_cursor is not None
        if retry_store:
            self._branch_cursor = self._retry_branch_cursor
        page_start = self._branch_cursor
        self._replay_busy = False
        if changed:
            self._retry_returning = ()
        returning = self._retry_returning or (self._returning_draws(head) if changed or retry_store else ())
        now = time.monotonic()
        due = now - self._last_reannounce >= REANNOUNCE_SECONDS
        if changed:
            first, self._last_head = self._last_head is None, head
            due = due or not first
        if due and self.on_new_head is not None:
            self._last_reannounce = now
            try:
                self.on_new_head()
            except Exception:
                self.stats["errors"] += 1
        if not self._replay_busy and (returning or (
                self._replay_pending and (retry_store or self._replay_wait_head != head))):
            self._recover_answers(head=head, returning=returning)
        self._retry_branch_cursor = page_start if self._replay_busy else None
        if self._opening_retry and self._opening_retry_head != head:
            self._opening_retry_head = head
            self._retry_openings()
        self._open_own()
        if self.autonomous is not None:
            try:
                self.autonomous.refresh()
            except READ_UNAVAILABLE + (CoreRpcError, KeyError, TypeError, ValueError):
                self.stats["errors"] += 1
        height = self._height()
        for request, (opening, _) in list(self.openings.items()):
            try:
                draw = self.draw_of(opening)
            except CoreRpcError:
                continue
            if draw is None:
                if changed and self._orphan_beacon(opening, head):
                    with self._lock:
                        held = self.openings.get(request)
                        if held is not None and held[0] is opening:
                            self._rebase(request, None)
                continue
            if draw.get("audited") or draw.get("request_id") != opening.report.request:
                self._settle_if_gone(request, height)
                continue  # kept until then: a reorganisation may need it again
            self._back(request)
            if "beacon" in draw and draw["beacon"] != opening.beacon:
                self._rebase(request, draw["beacon"])
                continue
            self._answer_drawn(opening, draw)
            self._qualify(opening, draw)
        self._restore_aside()
        self._reopen_moved()
        self._drop_settled()
        self._retry_one_place(head)

    def _drop_settled(self):
        """Receipts whose range Core already says is audited at this head (a block carried one), or claimed by
        another Gold there: dropped once settled for good. Returns those this head must not carry."""
        height, skip = self._height(), set()
        for request, data in list(self.receipt_pieces.items()):
            try:
                item = json.loads(data)
                draw = self.draw(item["range"], None, item.get("member"))
            except (CoreRpcError, ValueError, KeyError, TypeError):
                skip.add(request)  # not readable at this head: never carried blind
                continue
            if draw is None:
                skip.add(request)
            elif draw.get("audited") or draw.get("request_id") != item["request"]:
                skip.add(request)
                self._settle_if_gone(request, height)
            else:
                self._back(request)
                anchor = self._anchor(request, item["receipt"])
                if anchor is None or "beacon" not in draw:
                    skip.add(request)  # its anchor unreadable, or no beacon yet at this head: never carried blind
                elif not self._anchor_accepted(anchor, draw):
                    skip.add(request)
                    self._drop_receipt(request)  # another branch's receipt: rebuilt here from this branch's answers
        return skip

    def _anchor_accepted(self, anchor, draw):
        """Whether Core takes a receipt on this anchor at this head: the draw's own beacon, or the tip its auditors
        read before the report's block, on this branch and within reach of that block (PriorAnchorAllowed)."""
        if anchor == draw.get("beacon"):
            return True
        height = self._header_height(anchor) if anchor else None
        try:
            on_branch = type(height) is int and self._on_branch(anchor, height)
        except Exception:
            return False
        claim_height = self._header_height(draw.get("claim_block"))
        return on_branch and bool(self._prior_anchor_allowed(draw.get("claim_block"), claim_height, anchor))

    def _anchor(self, subject, receipt):
        """The challenge anchor of a held receipt, read from Core once per receipt (None: unreadable now; "" when
        Core says its anchor is off this node's chain: another branch's receipt)."""
        held = self.anchors.get(subject)
        if held is not None and held[0] == receipt:
            return held[1]
        try:
            checked = self.rpc.call("pgnpreviewearlyaudit", [None] * 7 + [receipt])
        except CoreRpcError as error:
            return "" if OFF_BRANCH in str(error) else None
        except READ_UNAVAILABLE:
            return None
        anchor = checked.get("challenge_anchor") if type(checked) is dict else None
        if type(anchor) is not str:
            return None
        with self._lock:
            self.anchors[subject] = (receipt, anchor)
        return anchor

    def _drop_receipt(self, subject):
        with self._lock:
            self.receipt_pieces.pop(subject, None)
            self.anchors.pop(subject, None)

    def _rebase(self, subject, beacon):
        """The opening of this audit names a beacon of another branch (a reorganisation): its samples, answers and
        receipt can never be valid here. Set aside with its answers (never settled), and replaced by the one set
        aside at this branch's beacon if this branch was seen before; else the owner opens it again here (an own
        Gold of this node, or the light miner's next miner_work)."""
        with self._lock:
            held = self.openings.get(subject)
            if held is not None:
                self._set_aside(subject, held)
        self._drop_receipt(subject)
        self.stats["rebased"] += 1
        if not self._restore(subject, beacon):
            self._reopen(subject)

    def _set_aside(self, subject, held):
        """The held opening of subject (another branch's beacon) and its answers, kept per beacon."""
        with self._lock:
            if self.openings.get(subject) is held:
                del self.openings[subject]
                self._idle_replay.discard(subject)
                self._display_places.pop(subject, None)
            answers = self.answers.pop(subject, None)
            self._busy.discard(subject)
            for key in [key for key in self.dissent if key[0] == subject]:
                del self.dissent[key]
            self._park_branch(held[0], held[1])
            kept = self.aside.setdefault(subject, {})
            kept[held[0].beacon] = (held[0], held[1], answers or {})
            while len(kept) > MAX_ASIDE_BEACONS:
                del kept[next(iter(kept))]
            while len(self.aside) > MAX_OPEN_AUDITS:
                del self.aside[next(iter(self.aside))]

    def _restore(self, subject, beacon):
        with self._lock:
            if (subject in self.openings or beacon not in self.aside.get(subject, {})
                    or len(self.openings) >= MAX_OPEN_AUDITS):
                return False
            back = self.aside[subject].pop(beacon)
            self.openings[subject] = (back[0], back[1])
            if back[0].place is not None:
                self._defer_place(subject)
            if back[2]:
                self.answers[subject] = back[2]
        return True

    def _reopen(self, subject):
        with self._lock:
            own = self.opened_own.get(subject)
            if own is not None and self.challenger is not None:
                self.own[subject] = own  # _open_own opens it at this branch's beacon

    def _restore_aside(self):
        """An audit set aside, nothing held for it now, and its branch back: restored."""
        for subject, kept in list(self.aside.items()):
            if subject in self.openings or not kept:
                continue
            opening = next(iter(kept.values()))[0]
            try:
                draw = self.draw_of(opening)
            except CoreRpcError:
                continue
            if draw is not None and "beacon" in draw and draw["beacon"] in kept:
                self._restore(subject, draw["beacon"])

    def _reopen_moved(self):
        """An own Gold opened before a restart whose beacon moved meanwhile: its old opening can never come back
        valid, so it is opened again here."""
        for request, (report, _) in list(self.opened_own.items()):
            if request in self.openings or request in self.own or request not in self.opened_beacons:
                continue
            try:
                draw = self.draw(report.range_number)
            except CoreRpcError:
                continue
            if draw is not None and draw.get("audited") and self._settle_if_gone(request, self._height()):
                continue
            if (draw is not None and draw.get("request_id") == report.request and not draw.get("audited")
                    and "beacon" in draw and draw["beacon"] != self.opened_beacons[request]
                    and draw["beacon"] not in self.aside.get(request, {})):
                self._reopen(request)

    def collect(self, winner=None, max_bytes=500_000, *, expected_head=None):
        """Build a witness only from the exact pieces checked at the Gold parent.

        No Core call under the relay lock. New or replaced pieces wait for the
        next collection. Only the background step retires settled receipts.
        """
        try:
            head = self._head()
            if head is None or (expected_head is not None and head != expected_head):
                return None
            with self._lock:
                pieces = tuple(self.receipt_pieces.items())
            checked = []
            for subject, data in pieces:
                if subject == winner:
                    continue
                try:
                    item = json.loads(data)
                    draw = self._draw_at(head, item["range"], None, item.get("member"))
                    if (draw is None or draw["audited"] or draw["request_id"] != item["request"] or not draw.get("beacon")
                            or not self._anchor_accepted(self._anchor(subject, item["receipt"]), draw)):
                        continue
                    checked.append((subject, data, item["request"], item["receipt"]))
                except (CoreRpcError, ValueError, KeyError, TypeError):
                    continue
            batch = OpenReceipts()
            with self._lock:
                for subject, data, request, receipt in checked:
                    if self.receipt_pieces.get(subject) == data:
                        batch.add(request, receipt, subject)
            witness = batch.collect(winner, max_bytes)
            return witness if witness is not None and self._head() == head else None
        except READ_UNAVAILABLE:
            return None

    def _run(self):
        with kept_reads():
            while not self._stop.is_set():
                try:
                    self.step()
                except Exception:
                    self.stats["errors"] += 1
                # A new tip wakes the next turn at once (LightGateway.watch_head): course zero-doublon52 saw a block read
                # up to 1 s plus a turn after it came, and an answer of that block refused meanwhile.
                self._wake.wait(1.0)
                self._wake.clear()

    def start(self):
        self._stop.clear()
        self._wake = threading.Event()
        listeners = getattr(self.gateway, "__dict__", {}).setdefault("tip_listeners", [])
        listeners.append(self._wake.set)
        self._thread = threading.Thread(target=self._run, name="gold-open-audits", daemon=True)
        self._thread.start()

    def stop(self):
        self._stop.set()
        wake = getattr(self, "_wake", None)
        if wake is not None:
            wake.set()
            listeners = getattr(self.gateway, "__dict__", {}).get("tip_listeners", [])
            if wake.set in listeners:
                listeners.remove(wake.set)
        if self._thread is not None:
            self._thread.join(3)
        self._worker.shutdown(wait=False, cancel_futures=True)


class OpeningKind:
    name = OPENING

    def __init__(self, service):
        self.service = service

    @staticmethod
    def encode(genesis, opening):
        return encode_piece({"genesis": genesis, "opening": opening.to_wire()})

    def _opening(self, data):
        item = decode_piece(data, self.service.genesis, _OPENING_FIELDS)
        opening = OpenGoldAuditOpening.from_wire(item["opening"])
        if opening.report.chain != self.service.genesis or bytes(data) != self.encode(self.service.genesis, opening):
            raise OpenGoldAuditError("Opening of another chain or not canonical")
        return opening

    def verify(self, data, *, replay_answer=False):
        service = self.service
        try:
            opening = self._opening(data)
        except (OpenGoldAuditError, ValueError, TypeError, KeyError):
            return False
        request = opening.subject
        # A different branch may have lost the receipt but kept the claim.
        held = service.openings.get(request)
        if held is not None and held[1] == bytes(data):
            return True  # this node's own or kept opening: what it announces
        if (len(service.openings) >= MAX_OPEN_AUDITS and held is None
                and not (replay_answer and service._idle_replay)):
            return STALE
        # Signatures before anything else: a forged opening is a strike even when one is already held.
        if not opening.verify(service._verify):
            return False
        if held is not None and held[0].beacon == opening.beacon and _digest(held[1]) <= _digest(bytes(data)):
            return STALE  # the miner opened twice at one beacon: every node keeps the same one, the smallest
        # Another beacon than the one held: a reorganisation moved it (the owner opened again there). The draw
        # below decides: this branch's beacon is checked by Core, another one waits (auditor note, 10 Dec 2026).
        try:
            draw = service.draw_of(opening)
            if draw is None:
                return None
            if draw.get("audited"):
                # Audited on this branch, which a reorganisation may still undo: judged again later, until
                # SETTLE_DEPTH blocks cover it (then refused once, as before: no piece waits for nothing).
                return STALE if request in service.settled or service._gone(request, service._height()) else None
            if draw.get("request_id") != opening.report.request:
                return service.foreign_beacon(opening.beacon)
            if draw.get("beacon") != opening.beacon:
                # No beacon here yet: this node lags. Another beacon: the sender's branch (a fork), no strike;
                # it may become this node's branch, so it is judged again later, never refused for good.
                return None
            checked = service.rpc.call("pgnpreviewearlyaudit", [opening.beacon, opening.claim, opening.challenger,
                                                                opening.nonce, opening.pledge, opening.opening])
        except CoreRpcError as error:
            return service._core_verdict(error)
        except Exception:
            return None
        return True if type(checked) is dict and checked.get("counts_opening_verified") is True else False

    def deliver(self, data, *, recovering=False, replay_answer=False):
        opening = self._opening(data)
        service = self.service
        # A duplicate may race the first step after restart. Recover just this
        # draw before the normal nonce tie-break can replace its disk record.
        if not recovering and service._answer_store is not None:
            # Even a completed restart may have archived this draw. A duplicate
            # can beat the next head notification after a reorganisation.
            previous = service.openings.get(opening.subject)
            if previous is None or previous[0].beacon != opening.beacon:
                service._recover_answers(opening)
        with service._lock:
            if opening.subject in service.settled:
                # Retirement may have completed since verification. A fresh
                # draw on a returning branch can legitimately reopen this Gold.
                member = opening.member
                key = (opening.report.range_number, None, None if member is None else tuple(sorted(member.items())))
                draw = service._draws[1].get(key)
                if (not draw or draw.get("audited") is not False or draw.get("beacon") != opening.beacon
                        or draw.get("request_id") != opening.report.request
                        or draw.get("owner") != opening.report.owner or draw.get("report_id") != opening.report_id):
                    return
            held = service.openings.get(opening.subject)
            if held is not None and held[0].beacon != opening.beacon:
                # verify took it at this branch's beacon: the held one is another branch's, set aside
                service._set_aside(opening.subject, held)
                held = None
            if held is None or _digest(bytes(data)) < _digest(held[1]):
                if recovering and held is None and len(service.openings) >= MAX_OPEN_AUDITS:
                    if not replay_answer or not service._park_idle_replay():
                        return
                service._idle_replay.discard(opening.subject)
                if recovering and not replay_answer:
                    service._idle_replay.add(opening.subject)
                if not recovering:
                    try:
                        service._save_opening(opening, bytes(data), from_peer=True)
                    except CoreObservationError:
                        service._opening_retry.add((opening.subject, opening.beacon))
                service._back(opening.subject)
                service.openings[opening.subject] = (opening, bytes(data))
                held = None

            elif held[1] != bytes(data):
                return
        service._remember_place(opening, retry_only=held is not None)
        if not recovering and service._replay_pending and held is None:
            service._recover_answers(opening)

    def pieces(self):
        with self.service._lock:
            return [data for _, data in self.service.openings.values()]


class AnswerKind:
    name = ANSWER

    def __init__(self, service):
        self.service = service

    @staticmethod
    def encode(genesis, opening, actor, answers):
        ordered = sorted(answers, key=lambda answer: answer["slot"])
        return encode_piece({"genesis": genesis, "request": opening.subject, "beacon": opening.beacon,
                             "actor": actor, "answers": [{"counts": [int(c) for c in a["counts"]],
                                                          "signature": a["signature"]} for a in ordered]})

    def _item(self, data):
        item = decode_piece(data, self.service.genesis, _ANSWER_FIELDS)
        answers = item["answers"]
        if (type(item["request"]) is not str or type(item["beacon"]) is not str
                or type(item["actor"]) is not str or SCRIPT.fullmatch(item["actor"]) is None
                or type(answers) is not list or len(answers) != 2):
            raise ValueError("Expected one author's two answers")
        for answer in answers:
            if (type(answer) is not dict or answer.keys() != {"counts", "signature"}
                    or type(answer["counts"]) is not list or len(answer["counts"]) != 4
                    or any(type(c) is not int or not 0 <= c < 1 << 64 for c in answer["counts"])):
                raise ValueError("Expected four counts and one signature per slot")
            _validate_signature(answer["signature"])
        return item

    def verify(self, data):
        service = self.service
        try:
            item = self._item(data)
        except Exception:
            return False
        request, actor = item["request"], item["actor"]
        if request in service.settled:
            return STALE
        held = service.openings.get(request)
        if held is None:
            return None  # its opening has not reached this node yet
        opening = held[0]
        if item["beacon"] != opening.beacon:
            return None  # an answer at another beacon: this node may not have seen the reorganisation yet
        if actor == opening.challenger:
            return False
        if actor == opening.report.owner:
            # Authorisation comes from the current Core draw, never the sender.
            try:
                solo = service.draw_of(opening)
            except CoreRpcError as error:
                return service._core_verdict(error)
            if solo is None:
                return None
            if not service._single_signer(solo):
                return False
        kept = service.answers.get(request, {})
        if actor in kept and kept[actor][1] == bytes(data):
            return True
        # Signatures first: a forged variant of a kept answer is a strike, never a free retry.
        audit = opening.audit
        counts = [tuple(answer["counts"]) for answer in item["answers"]]
        for slot, answer in enumerate(item["answers"]):
            if not service._verify(actor, answer["signature"],
                                   audit.answer_challenge(slot, actor, tuple(map(str, counts[slot])))):
                return False
        if actor in kept or len(kept) >= MAX_AUTHORS:
            return STALE  # the author's other signed copy, or enough authors already
        committed = opening.sampled_counts()
        if counts[0] + counts[1] != committed:
            # A signed dissent: the author counted otherwise. It cannot enter a receipt (Core checks the
            # committed counts) and contesting is not coded (option C): kept aside, never relayed, no strike.
            # Any key may sign one, before the draw is checked: bounded per Gold and in total, and
            # never at the cost of this node's own dissent, which stops it answering twice.
            with service._lock:
                if sum(1 for key in service.dissent if key[0] == request) < MAX_AUTHORS:
                    service.dissent[(request, actor)] = counts[0] + counts[1]
                    service.stats["dissent"] += 1
                    excess = len(service.dissent) - MAX_DISSENT
                    for key in [key for key in service.dissent if key[1] != service.me][:max(0, excess)]:
                        del service.dissent[key]
            return STALE
        try:
            drawn = service.draw_of(opening, actor)
        except CoreRpcError as error:
            return service._core_verdict(error)
        if drawn is None:
            return None
        if drawn.get("audited"):
            return STALE
        if drawn.get("drawn") is True:
            return True
        if not drawn.get("bootstrap") and actor in drawn.get("ranked", []):
            return None  # drawn once the window widens to its rank
        return False

    def deliver(self, data):
        item = self._item(data)
        service = self.service
        answers = [dict(slot=slot, actor=item["actor"], counts=answer["counts"], signature=answer["signature"])
                   for slot, answer in enumerate(item["answers"])]
        with service._lock:
            held = service.openings.get(item["request"])
            if held is None or held[0].beacon != item["beacon"]:
                return  # the opening was replaced between verify and deliver
            kept = service.answers.setdefault(item["request"], {})
            if item["actor"] not in kept and len(kept) < MAX_AUTHORS:
                kept[item["actor"]] = (answers, bytes(data))

    def pieces(self):
        with self.service._lock:
            return [data for kept in self.service.answers.values() for _, data in kept.values()]


class ReceiptKind:
    name = RECEIPT

    def __init__(self, service):
        self.service = service

    @staticmethod
    def encode(genesis, request, range_number, receipt, member=None):
        piece = {"genesis": genesis, "request": request, "range": range_number, "receipt": receipt}
        if member is not None:
            piece["member"] = member  # a ticket without a Gold: the draw's report param
        return encode_piece(piece)

    def _item(self, data):
        item = decode_piece(data, self.service.genesis, _RECEIPT_FIELDS, frozenset({"member"}))
        receipt = item["receipt"]
        if (type(item["request"]) is not str or type(item["range"]) is not int or not 0 <= item["range"] < 1 << 64
                or type(receipt) is not str or not 0 < len(receipt) <= MAX_RECEIPT_HEX
                or bytes.fromhex(receipt).hex() != receipt):
            raise ValueError("Expected one canonical receipt")
        member = item.get("member")
        if member is not None and (type(member) is not dict or member.get("request_id") != item["request"]):
            raise ValueError("Expected one canonical receipt")
        item["subject"] = item["request"] if member is None else member_subject(member)
        return item

    def verify(self, data):
        service = self.service
        try:
            item = self._item(data)
        except Exception:
            return False
        request = item["subject"]
        if service.receipt_pieces.get(request) == bytes(data):
            return True
        if request in service.receipt_pieces:
            return STALE  # this node holds another receipt for the same Gold: either settles it
        try:
            draw = service.draw(item["range"], None, item.get("member"))
            if draw is None:
                return None
            other_branch = draw.get("request_id") != item["request"]
            if draw.get("audited") and not other_branch:
                # Carried on this branch, which a reorganisation may still undo: judged again later until
                # SETTLE_DEPTH blocks cover it, then refused once as before.
                return STALE if request in service.settled or service._gone(request, service._height()) else None
            checked = service.rpc.call("pgnpreviewearlyaudit", [None] * 7 + [item["receipt"]])
        except CoreRpcError as error:
            return service._core_verdict(error)
        except Exception:
            return None
        if other_branch:
            # Another branch's claim of this range: judged by its anchor, like an opening.
            if type(checked) is not dict or checked.get("receipt_hex") != item["receipt"]:
                return False
            if checked.get("request_id") not in (None, item["request"]):
                return False
            return service.foreign_beacon(checked.get("challenge_anchor"))
        if draw.get("autonomous") is True:
            if (not isinstance(checked, dict) or checked.get("autonomous_opening_verified") is not True
                    or checked.get("request_id") != item["request"]
                    or checked.get("report_id") != draw.get("report_id")):
                return False
        if (type(checked) is not dict or checked.get("answers_verified") is not True
                or checked.get("receipt_hex") != item["receipt"]):
            return False
        anchor = checked.get("challenge_anchor")
        if anchor == draw.get("beacon"):
            return True
        if draw.get("autonomous") is not True or type(anchor) is not str:
            return False
        # Audited before its block (PriorAnchorAllowed): as collect() judges it. Each such receipt was a strike
        # against the neighbour that sent it, and eight in an hour silenced it (17 Dec 2026).
        return True if service._anchor_accepted(anchor, draw) else service.foreign_beacon(anchor)

    def deliver(self, data):
        item = self._item(data)
        service = self.service
        with service._lock:
            if item["subject"] not in service.receipt_pieces:
                service._back(item["subject"])
                service.receipt_pieces[item["subject"]] = bytes(data)

    def pieces(self):
        with self.service._lock:
            return list(self.service.receipt_pieces.values())


def add_open_audit_kinds(relay, gateway, **options):
    """Register the open audit dialogue on an issuer-free chain; returns the service (also gateway.open_audits)
    or None on every other chain. options (or gateway.open_audit_options): see OpenAuditService (challenger,
    answer, sign, count_helper, database). Without a challenger key this node never opens; without the audit
    worker it never answers; it still judges, relays, qualifies and carries every receipt."""
    if not rules_for(gateway.genesis).open_audits or getattr(gateway, "work_signer", None) is None:
        return None
    options = {**getattr(gateway, "open_audit_options", {}), **options}
    service = OpenAuditService(gateway, **options)
    gateway.open_audits = service
    if relay is not None:
        for kind in (OpeningKind(service), AnswerKind(service), ReceiptKind(service)):
            relay.add_kind(kind)
        names = (OPENING, ANSWER, RECEIPT)
        if service.autonomous is not None:
            from autonomous_rounds import (ComputingKind, DepositAnswerKind, GrantKind, PriorAnswerKind, SearchTakenKind,
                                           TakenKind)
            names += tuple(relay.add_kind(kind(service.autonomous)).name
                           for kind in (DepositAnswerKind, PriorAnswerKind, TakenKind, SearchTakenKind, GrantKind,
                                        ComputingKind))
            service.autonomous.announce = relay.publish_soon
            service.autonomous.wake = getattr(relay, "wake_for", None)  # takes woken once their report shows here
            if getattr(relay, "relay", None) is not None:
                service.autonomous.neighbours = lambda: relay.relay.snapshot()["peers"]
        if callable(getattr(relay, "reannounce", None)):
            service.on_new_head = lambda: relay.reannounce(names)
    service.start()
    return service
