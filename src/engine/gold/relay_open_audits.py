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
import sqlite3
import threading

from early_gold_count_proof import EarlyGoldCountProof
from gold_audit_proof import GoldReport
from gold_chain_rules import rules_for
from horizon_core_rpc import CoreRpcError
from light_gateway import SCRIPT, _validate_signature
from open_gold_audits import OpenGoldAuditError, OpenGoldAuditOpening, OpenReceipts, open_audit, qualify
from relay_gold import decode_piece, encode_piece
from work_relay import STALE

OPENING, ANSWER, RECEIPT = "open-opening", "open-answer", "open-receipt"
RPC_INVALID_PARAMETER, RPC_VERIFY_ERROR = -8, -25
MAX_OPEN_AUDITS = 256        # claimed Golds followed at once (openings held)
MAX_AUTHORS = 16             # answers kept per Gold: the draw's ceiling
MAX_RECEIPT_HEX = 32768
NOT_YET = ("The early audit anchor is outside the accepted chain", "The accepted tip changed")

_OPENING_FIELDS = frozenset({"genesis", "opening"})
_ANSWER_FIELDS = frozenset({"genesis", "request", "beacon", "actor", "answers"})
_RECEIPT_FIELDS = frozenset({"genesis", "request", "range", "receipt"})


def _digest(data):
    return sha256(data).digest()


class OpenAuditService:
    """The open audits this node follows, opens, answers and settles.

    gateway: genesis, _head(), rpc (Core), work_signer (script, sign(actor, challenge), verify(actor, signature,
    challenge)). challenger: a local key other than the Work identity (.script, .sign(actor, challenge)), or None
    when this node never opens. answer(audit, work): the engine's audit worker for this node's identity
    (compact_audit_worker.answer_open_audit), or None when it never answers. sign(script, message): signs for
    the owner of a Gold this node mined (default: the Work identity)."""

    def __init__(self, gateway, *, challenger=None, answer=None, sign=None, count_helper=None, database=None):
        self.gateway, self.challenger, self.answer = gateway, challenger, answer
        self.rpc = getattr(gateway, "rpc", None) or gateway.work_signer.rpc
        self._sign_owner = sign or gateway.work_signer.sign
        self.count_helper, self.database = count_helper, database
        self.receipts = OpenReceipts()
        self.openings = {}       # request -> (OpenGoldAuditOpening, piece bytes)
        self.answers = {}        # request -> {actor: (answers, piece bytes)}
        self.receipt_pieces = {}  # request -> piece bytes
        self.own = {}            # request -> (GoldReport, EarlyGoldCountProof): claimed here, not opened yet
        self.settled = set()     # requests whose receipt is in a block on this node's branch
        self.dissent = {}        # (request, actor) -> counts that differ from the miner's commitment
        self.stats = dict.fromkeys(("opened", "answered", "qualified", "settled", "dissent", "errors"), 0)
        self._draws = (None, {})
        self._lock = threading.RLock()
        self._busy = set()
        self._worker = ThreadPoolExecutor(max_workers=1, thread_name_prefix="gold-open-audit-answer")
        self._stop = threading.Event()
        self._thread = None
        self._load()

    # ------------------------------------------------------------------ helpers
    @property
    def genesis(self):
        return self.gateway.genesis

    @property
    def me(self):
        return self.gateway.work_signer.script

    def _sign(self, script, message):
        if self.challenger is not None and script == self.challenger.script:
            return self.challenger.sign(script, message)
        return self._sign_owner(script, message)

    def _verify(self, actor, signature, message):
        try:
            return self.gateway.work_signer.verify(actor, signature, message) is True
        except Exception:
            return False

    def _head(self):
        head = self.gateway._head()
        return head["head_hash"] if head.get("ready") else None

    def draw(self, range_number, actor=None):
        """getpgngoldauditdraw at the ready head, read once per head; None when the head is not ready."""
        head = self._head()
        if head is None:
            return None
        key = (range_number, actor)
        with self._lock:
            if self._draws[0] != head:
                self._draws = (head, {})
            cached = self._draws[1].get(key)
        if cached is not None:
            return cached
        params = [range_number, head] + ([actor] if actor is not None else [])
        result = self.rpc.call("getpgngoldauditdraw", params)
        if type(result) is not dict:
            raise CoreRpcError(-1, "Malformed audit draw")
        with self._lock:
            if self._draws[0] == head:
                self._draws[1][key] = result
        return result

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
        return db

    def _load(self):
        if self.database is None or self.count_helper is None:
            return
        with closing(self._db()) as db:
            rows = db.execute("SELECT report,counts,proof FROM open_gold_own WHERE genesis=?", (self.genesis,)).fetchall()
        for report, counts, proof in rows:
            try:
                item = json.loads(report)
                report = GoldReport(item["chain"], item["request"], item["range"], item["round"], item["owner"],
                                    item["count_root"], item["scientific_root"], item["ticket"])
                self.own[report.request] = (report, EarlyGoldCountProof.create(
                    self.count_helper, json.loads(counts), retained=json.loads(proof)))
            except (KeyError, TypeError, ValueError, OSError):
                self.stats["errors"] += 1

    def _forget_own(self, request):
        self.own.pop(request, None)
        if self.database is not None:
            with closing(self._db()) as db, db:
                db.execute("DELETE FROM open_gold_own WHERE genesis=? AND request=?", (self.genesis, request))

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
                self._forget_own(request)
                continue
            draw = self.draw(report.range_number)
            if draw is None or draw.get("request_id") != report.request:
                continue
            if draw.get("audited"):
                self._forget_own(request)
                continue
            if "beacon" not in draw:
                continue  # the claim block is the tip: the beacon is the next block
            opening = open_audit(report, draw["beacon"], self.challenger.script, self._sign, proof)
            if opening.seed != draw.get("seed"):
                raise OpenGoldAuditError("The engine's audit seed differs from Core's")
            data = OpeningKind.encode(self.genesis, opening)
            with self._lock:
                self.openings[request] = (opening, data)
            self.stats["opened"] += 1
            self._forget_own(request)

    # ------------------------------------------------------------------ auditor side
    def _answer_one(self, opening, work):
        request = opening.report.request
        try:
            answers = self.answer(opening.audit, work)
            committed = opening.sampled_counts()
            counts = tuple(c for answer in answers for c in answer["counts"])
            if counts != committed:
                # This node counted differently: it says so in its log and never signs a receipt for it.
                self.dissent[(request, self.me)] = counts
                self.stats["dissent"] += 1
                return
            data = AnswerKind.encode(self.genesis, opening, self.me, answers)
            with self._lock:
                self.answers.setdefault(request, {})[self.me] = (answers, data)
            self.stats["answered"] += 1
        except Exception:
            self.stats["errors"] += 1
        finally:
            with self._lock:
                self._busy.discard(request)

    def _answer_drawn(self, opening, draw):
        request = opening.report.request
        if (self.answer is None or self.me in (opening.report.owner, opening.challenger)
                or self.me in self.answers.get(request, {}) or request in self._busy
                or (request, self.me) in self.dissent):
            return
        if not self.draw(opening.report.range_number, self.me).get("drawn"):
            return
        if not all(key in draw for key in ("start", "end", "target_numerator", "target_denominator")):
            return
        # The range and the target come from this node's own Core; the ticket id only names the native jobs.
        work = dict(ticket=request, start=draw["start"], end=draw["end"],
                    target_numerator=draw["target_numerator"], target_denominator=draw["target_denominator"])
        with self._lock:
            self._busy.add(request)
        self._worker.submit(self._answer_one, opening, work)

    def _qualify(self, opening):
        request = opening.report.request
        if request in self.receipt_pieces:
            return
        answers = [answer for answers, _ in self.answers.get(request, {}).values() for answer in answers]
        if len({answer["actor"] for answer in answers}) < 2:
            return
        try:
            receipt = qualify(self.rpc.call, opening, answers)
        except (OpenGoldAuditError, CoreRpcError):
            return  # not two drawn authors at this head yet: the window widens with each block
        with self._lock:
            self.receipts.add(request, receipt)
            self.receipt_pieces[request] = ReceiptKind.encode(self.genesis, request, opening.report.range_number, receipt)
        self.stats["qualified"] += 1

    def _settle(self, request):
        with self._lock:
            self.settled.add(request)
            self.openings.pop(request, None)
            self.answers.pop(request, None)
            self.receipt_pieces.pop(request, None)
            self.receipts.settled(request)
            for key in [key for key in self.dissent if key[0] == request]:
                del self.dissent[key]
        self.own.pop(request, None)
        self.stats["settled"] += 1

    def step(self):
        """One turn: open own Golds at their beacon, answer when drawn, qualify receipts, drop settled ones."""
        if self._head() is None:
            return
        self._open_own()
        for request, (opening, _) in list(self.openings.items()):
            try:
                draw = self.draw(opening.report.range_number)
            except CoreRpcError:
                continue
            if draw is None:
                return
            if draw.get("audited") or draw.get("request_id") != request:
                self._settle(request)
                continue
            self._answer_drawn(opening, draw)
            self._qualify(opening)
        self._drop_settled()

    def _drop_settled(self):
        """Receipts whose range Core already says is audited at this head (a block carried one) are dropped."""
        for request, data in list(self.receipt_pieces.items()):
            try:
                item = json.loads(data)
                draw = self.draw(item["range"])
            except (CoreRpcError, ValueError, KeyError, TypeError):
                continue
            if draw is not None and (draw.get("audited") or draw.get("request_id") != request):
                self._settle(request)

    def collect(self, winner=None, max_bytes=500_000):
        """The early_gold_audits witness of this node's next Gold: receipts not settled on its branch.
        Checked against the head first, so a receipt that the last block carried is never carried twice."""
        self._drop_settled()
        with self._lock:
            return self.receipts.collect(winner, max_bytes)

    def _run(self):
        while not self._stop.is_set():
            try:
                self.step()
            except Exception:
                self.stats["errors"] += 1
            self._stop.wait(1.0)

    def start(self):
        self._stop.clear()
        self._thread = threading.Thread(target=self._run, name="gold-open-audits", daemon=True)
        self._thread.start()

    def stop(self):
        self._stop.set()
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

    def verify(self, data):
        service = self.service
        try:
            opening = self._opening(data)
        except (OpenGoldAuditError, ValueError, TypeError, KeyError):
            return False
        request = opening.report.request
        if request in service.settled:
            return STALE
        held = service.openings.get(request)
        if held is not None and held[1] == bytes(data):
            return True  # this node's own or kept opening: what it announces
        if len(service.openings) >= MAX_OPEN_AUDITS and held is None:
            return STALE
        # Signatures before anything else: a forged opening is a strike even when one is already held.
        if not opening.verify(service._verify):
            return False
        if held is not None and _digest(held[1]) <= _digest(bytes(data)):
            return STALE  # the miner opened twice: every node keeps the same one, the smallest
        try:
            draw = service.draw(opening.report.range_number)
            if draw is None:
                return None
            if draw.get("audited"):
                return STALE
            if draw.get("request_id") != request:
                return False
            if draw.get("beacon") != opening.beacon:
                # No beacon here yet: this node lags. Another beacon: the sender's branch (a fork), no strike.
                return STALE if draw.get("beacon") else None
            checked = service.rpc.call("pgnpreviewearlyaudit", [opening.beacon, opening.claim, opening.challenger,
                                                                opening.nonce, opening.pledge, opening.opening])
        except CoreRpcError as error:
            return service._core_verdict(error)
        except Exception:
            return None
        return True if type(checked) is dict and checked.get("counts_opening_verified") is True else False

    def deliver(self, data):
        opening = self._opening(data)
        service = self.service
        with service._lock:
            held = service.openings.get(opening.report.request)
            if held is None or _digest(bytes(data)) < _digest(held[1]):
                service.openings[opening.report.request] = (opening, bytes(data))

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
        return encode_piece({"genesis": genesis, "request": opening.report.request, "beacon": opening.beacon,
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
            return STALE  # an answer to another branch's beacon
        if actor in (opening.report.owner, opening.challenger):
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
            service.dissent[(request, actor)] = counts[0] + counts[1]
            service.stats["dissent"] += 1
            return STALE
        try:
            drawn = service.draw(opening.report.range_number, actor)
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
    def encode(genesis, request, range_number, receipt):
        return encode_piece({"genesis": genesis, "request": request, "range": range_number, "receipt": receipt})

    def _item(self, data):
        item = decode_piece(data, self.service.genesis, _RECEIPT_FIELDS)
        receipt = item["receipt"]
        if (type(item["request"]) is not str or type(item["range"]) is not int or not 0 <= item["range"] < 1 << 64
                or type(receipt) is not str or not 0 < len(receipt) <= MAX_RECEIPT_HEX
                or bytes.fromhex(receipt).hex() != receipt):
            raise ValueError("Expected one canonical receipt")
        return item

    def verify(self, data):
        service = self.service
        try:
            item = self._item(data)
        except Exception:
            return False
        request = item["request"]
        if request in service.settled:
            return STALE
        if service.receipt_pieces.get(request) == bytes(data):
            return True
        if request in service.receipt_pieces:
            return STALE  # this node holds another receipt for the same Gold: either settles it
        try:
            draw = service.draw(item["range"])
            if draw is None:
                return None
            if draw.get("request_id") != request:
                return False
            if draw.get("audited"):
                return STALE
            checked = service.rpc.call("pgnpreviewearlyaudit", [None] * 7 + [item["receipt"]])
        except CoreRpcError as error:
            return service._core_verdict(error)
        except Exception:
            return None
        return True if (type(checked) is dict and checked.get("answers_verified") is True
                        and checked.get("receipt_hex") == item["receipt"]
                        and checked.get("challenge_anchor") == draw.get("beacon")) else False

    def deliver(self, data):
        item = self._item(data)
        service = self.service
        with service._lock:
            if item["request"] not in service.receipt_pieces:
                service.receipt_pieces[item["request"]] = bytes(data)
                service.receipts.add(item["request"], item["receipt"])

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
    service.start()
    return service
