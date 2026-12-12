"""Gold report batches, Gold candidates, Gold audit receipts and audit payment votes, carried by the neighbour relay.

Plan 81, section 16: four more kinds for NeighbourRelay.add_kind. Each piece is
canonical JSON (sorted keys, no spaces, ASCII), so the same object gives the
same piece id on every node, and it carries this network's genesis. Each kind
is judged by the check the gateway path already runs on a received one, and a
piece judged valid goes where the gateway path puts it:

  batch    a report batch the node prepared (or received) on its head for a Gold
           winner: the exact parent, the winner, the root and every member as
           [request_id, count_root, scientific_root] in batch order. Checked by
           CompactGoldBatches.adoption, the checks prepare runs on the batch it
           builds: each member is a report staged here on that parent (so
           stage_report checked its signatures and ticket here), early audit
           keeps the winner alone, and those reports give exactly that root.
           Kept apart through CompactGoldBatches.adopt, only to judge a Gold
           claim whose commitment is that root. It never becomes this node's own
           batch (prepare builds that from its own staged reports, as before), so
           a neighbour cannot impose a partial batch on an honest Gold prepared
           here; it expires with its parent.
  gold     a Gold candidate as a miner hands it to its node: the planned-gold-work
           payload (head_hash, request_id, commitment, scientific_root,
           gold_candidate, optional claim). Checked by validate_gold_candidate,
           then by PlannedGoldSettlement.prepare itself (the gateway path: shape,
           ready parent, Core's getpgnscientificwork); kept through
           gateway.planned_gold_work, so the miner may submit it at any node that
           holds it. prepare's only write is the idempotent publication row that
           delivery makes anyway.
  receipt  one verified Gold audit receipt, the compact-receipts-stage payload.
           Checked by Core at this node's head (CompactReceiptQueue._native, the
           check stage runs); kept through gateway.stage_compact_receipts. A
           receipt is announced only while it can still matter: once per new
           head the queue retires the receipts settled on this branch or refused
           by Core (CompactReceiptQueue.settled), and only those still valid at
           the head are announced, each under the block it was first announced
           with, so the same receipt keeps the same piece id from block to block.
  vote     one Gold plan member's signed vote on the audit payment computed at a
           head (audit_payments). Checked as AuditPayments._accept checks it,
           against the payment this node computed itself; kept through
           AuditPayments.exchange.

Verdicts: True valid; False malformed, foreign chain or bad signature (the
sender gets a strike); STALE out of time (its block is no longer this node's
head, the receipt is settled, the Gold is already claimed): refused without a
strike; None cannot judge now (block not received yet, Core busy or not
ready, payment not computed yet). Core answers "stale, invalid or already
settled" in one breath for a receipt: such a receipt is STALE, never relayed
but never a strike. A Gold claim whose report batch has not reached this node
yet is None (checked again when the batch kind has brought it). A batch is
None while one of its reports has not reached this node; STALE when this node
cannot keep it without a strike being fair (a member staged here with other
roots, i.e. its owner signed two reports for one ticket; more than the winner
under early audit); False when its own roots, order and root do not agree.
"""

from collections import OrderedDict
from contextlib import closing
import json
import logging
import sqlite3
import threading

from gold_audit_proof import MAX_GOLD_SCRIPT_BYTES, MAX_REPORT_BATCH, RECEIPT_TAG, receipt_batch
from gold_publication import pushed_payload, validate_gold_candidate
from horizon_gold_proof import canonical_hex
from light_gateway import CoreObservationError, InvalidScope, SCRIPT, _hash, _validate_signature
from work_relay import MAX_PIECE, STALE


BATCH, GOLD, RECEIPT, VOTE = "batch", "gold", "receipt", "vote"
PLACED = "placed-batch"
MAX_PAYLOAD = MAX_PIECE   # 48,000 bytes: one piece and its framing fit one 64 KB Work reply
HELD_LIMIT = 256          # pieces of one kind announced per sweep at most
CURRENT = "current"       # head_verdict: the block is this node's ready head
# Blocks a placed batch is announced for after its block: about a day of blocks, the final receipt's grace.
PLACED_DEPTH = 144

_BATCH_FIELDS = frozenset({"genesis", "head_hash", "winner", "root", "members"})
_PLACED_FIELDS = frozenset({"genesis", "block", "parent", "root", "reports"})
_GOLD_FIELDS = frozenset({"genesis", "head_hash", "request_id", "commitment", "scientific_root", "gold_candidate"})
_RECEIPT_FIELDS = frozenset({"genesis", "head_hash", "receipt"})
_VOTE_FIELDS = frozenset({"genesis", "head_hash", "actor", "signature"})


def _canonical(item):
    return json.dumps(item, sort_keys=True, separators=(",", ":"), ensure_ascii=True).encode("ascii")


def encode_piece(item):
    """Canonical bytes of one piece; ValueError past the relay's piece size."""
    data = _canonical(item)
    if len(data) > MAX_PAYLOAD:
        raise ValueError("Piece exceeds the relay limit")
    return data


def decode_piece(data, genesis, required, optional=frozenset()):
    """The fields of a canonical piece of this network, without its genesis; ValueError otherwise."""
    try:
        data = bytes(data)
        if not 0 < len(data) <= MAX_PAYLOAD:
            raise ValueError("Piece size out of bounds")
        item = json.loads(data.decode("ascii"))
    except (UnicodeError, RecursionError, TypeError) as error:
        raise ValueError("Malformed piece") from error
    if type(item) is not dict or not required <= item.keys() <= required | optional:
        raise ValueError("Malformed piece")
    if _canonical(item) != data:
        raise ValueError("Piece is not canonical")
    if item.pop("genesis") != genesis:
        raise ValueError("Piece belongs to another network")
    return item


def head_verdict(gateway, head_hash):
    """CURRENT at this node's ready head; None when it cannot judge yet (not ready, or a block
    it has not received); STALE for a block it knows that is no longer its head."""
    head = gateway._head()
    if not head["ready"]:
        return None
    if head["head_hash"] == head_hash:
        return CURRENT
    try:
        header = gateway._call("getblockheader", [head_hash])
    except CoreObservationError:
        return None
    return STALE if type(header) is dict and header.get("hash") == head_hash else None


# CompactGoldBatches.adoption status -> relay verdict
_BATCH_VERDICTS = {"new": True, "held": True, "missing": None, "differs": STALE, "early": STALE,
                   "forged": False}


class BatchKind:
    """Report batches prepared or received at this node's head: what a Gold claim's commitment is checked against."""

    name = BATCH

    def __init__(self, gateway, *, limit=HELD_LIMIT):
        self.gateway, self.limit = gateway, limit
        self._retired = None  # the head whose older relayed batches were last dropped

    @property
    def batches(self):
        return self.gateway.gold_settlement.batches

    def encode(self, head_hash, winner, root, members):
        return encode_piece({"genesis": self.gateway.genesis, "head_hash": head_hash, "winner": winner,
                             "root": root, "members": [list(member) for member in members]})

    def _item(self, data):
        item = decode_piece(data, self.gateway.genesis, _BATCH_FIELDS)
        if (not all(_hash(item[key]) for key in ("head_hash", "winner", "root"))
                or not self.batches.exact_members(item["winner"], item["members"])):
            raise ValueError("Expected one exact Gold report batch")
        return item

    def verify(self, data):
        try:
            item = self._item(data)
        except ValueError:
            return False
        verdict = head_verdict(self.gateway, item["head_hash"])
        if verdict is not CURRENT:
            return verdict  # a batch serves a Gold on its parent only
        try:
            status = self.batches.judge_adoption((self.gateway.genesis, item["head_hash"], item["winner"]),
                                                 item["root"], item["members"])
        except CoreObservationError:
            return None
        return _BATCH_VERDICTS[status]

    def deliver(self, data):
        item = self._item(data)
        self.batches.adopt((self.gateway.genesis, item["head_hash"], item["winner"]), item["root"], item["members"])

    def pieces(self):
        head = self.gateway._head()
        if not head["ready"]:
            return []
        key = self.gateway.genesis, head["head_hash"]
        if self._retired != key[1]:
            self.batches.retire_relayed(key[1])  # relayed batches expire with their parent
            self._retired = key[1]
        with closing(sqlite3.connect(self.batches.database, timeout=.2)) as db:
            held = db.execute("""SELECT winner,root FROM compact_gold_batches WHERE genesis=? AND parent=?
                                 AND block IS NULL ORDER BY rowid DESC LIMIT ?""", (*key, self.limit)).fetchall()
            pieces = []
            for winner, root in held:
                members = db.execute("""SELECT m.request_id,r.count_root,r.scientific_root
                    FROM compact_gold_batch_members m LEFT JOIN compact_gold_reports r
                        ON r.genesis=m.genesis AND r.request_id=m.request_id AND r.parent=m.parent
                    WHERE m.genesis=? AND m.parent=? AND m.winner=? ORDER BY m.position""",
                    (*key, winner)).fetchall()
                if not members or any(None in member for member in members):
                    continue  # a member's report left the store: the batch no longer stands on its own
                try:
                    pieces.append(self.encode(key[1], winner, root, members))
                except ValueError:
                    continue  # too large for one piece: its Gold claim is judged where it was prepared
        for winner, root, members in self.batches.relayed(key[1])[:self.limit]:
            pieces.append(self.encode(key[1], winner, root, members))  # the bytes it arrived as
        return list(dict.fromkeys(pieces))


class PlacedBatchKind:
    """The report batch of a block this branch accepted, with its reports: where a block of another miner carries
    each ticket, so its own node can find it (compact_gold_report_places) and its miner can open its audit.

    BatchKind travels only while its parent is the head, between the Gold and its block, and needs every member
    already staged: most often neither holds, so a node never learned the place of its tickets in another miner's
    block and their audits were never opened (Robert's 19 tickets in WIZZ's blocks, 12 Dec 2026). This piece is
    judged against the block itself: every node rebuilds the batch from the listed reports and checks its root
    against the root the block's coinbase commits. It is announced for PLACED_DEPTH blocks after its block, by
    the node that built it and by every node that received it."""

    name = PLACED

    def __init__(self, gateway, *, limit=HELD_LIMIT, depth=PLACED_DEPTH):
        self.gateway, self.limit, self.depth = gateway, limit, depth
        self._too_large = set()  # own blocks whose batch does not fit one piece, already logged

    @property
    def batches(self):
        return self.gateway.gold_settlement.batches

    def encode(self, block, parent, root, reports):
        return encode_piece({"genesis": self.gateway.genesis, "block": block, "parent": parent, "root": root,
                             "reports": sorted(list(report) for report in reports)})

    def _item(self, data):
        item = decode_piece(data, self.gateway.genesis, _PLACED_FIELDS)
        reports = item["reports"]
        if (not all(_hash(item[key]) for key in ("block", "parent", "root"))
                or type(reports) is not list or not 0 < len(reports) <= MAX_REPORT_BATCH):
            raise ValueError("Expected one exact placed Gold report batch")
        # [request_id, actor_script, count_root, scientific_root]: exactly what a leaf of an owned batch commits
        # (GoldReport.owned_leaf), so nothing in the piece escapes the root check.
        for report in reports:
            if (type(report) is not list or len(report) != 4 or not _hash(report[0])
                    or type(report[1]) is not str or not SCRIPT.fullmatch(report[1])
                    or not _hash(report[2]) or not _hash(report[3])):
                raise ValueError("Expected one exact placed Gold report batch")
        if reports != sorted(reports) or len({report[0] for report in reports}) != len(reports):
            raise ValueError("Expected one exact placed Gold report batch")
        # The REPORT_FIELDS shape report_batch and _keep_places read; range and round are not in the leaf.
        item["rows"] = [(request, "0", 0, actor, count, science, None) for request, actor, count, science in reports]
        try:
            item["batch"] = self.batches.report_batch(self.gateway.genesis, item["rows"], True)
        except (TypeError, ValueError) as error:
            raise ValueError("Expected one exact placed Gold report batch") from error
        if item["batch"].root != item["root"]:
            raise ValueError("The listed reports do not give this root")
        return item

    def _header(self, block):
        """The block's header on this branch, None when this node cannot judge it yet."""
        try:
            header = self.gateway._call("getblockheader", [block])
        except CoreObservationError:
            return None
        return header if type(header) is dict and header.get("hash") == block else None

    def verify(self, data):
        try:
            item = self._item(data)
        except ValueError:
            return False
        head = self.gateway._head()
        if not head["ready"]:
            return None
        header = self._header(item["block"])
        if header is None:
            return None
        if not header.get("confirmations", 0) > 0:
            return STALE  # its block is on another branch here
        if header.get("previousblockhash") != item["parent"]:
            return False
        if type(header.get("height")) is not int or header["height"] < head["head_height"] - self.depth:
            return STALE
        try:
            if not self.batches.owned(item["parent"]):
                return STALE  # a chain that does not audit every report keeps no places
            return True if self.batches.block_report_root(item["block"]) == item["root"] else False
        except (CoreObservationError, KeyError, TypeError, IndexError):
            return None

    def deliver(self, data):
        item = self._item(data)
        header = self._header(item["block"])
        if header is None or type(header.get("height")) is not int:
            raise CoreObservationError("The placed batch's block is not known here")
        self.batches.keep_placed(item["block"], item["parent"], header["height"], item["batch"], item["rows"],
                                 data)

    def pieces(self):
        head = self.gateway._head()
        if not head["ready"]:
            return []
        floor = head["head_height"] - self.depth
        pieces = []
        for block, parent, root, reports in self.batches.placed_own(floor, self.limit):
            try:
                pieces.append(self.encode(block, parent, root, reports))
            except ValueError:
                # Too large for one piece (about 180 reports): the tickets of this block stay without a place on
                # the other nodes, so their audits do not open there. Said once per block, not at every sweep.
                if block not in self._too_large:
                    self._too_large.add(block)
                    logging.getLogger(__name__).warning(
                        "Block %s carries %d reports, too many for one placed-batch piece: other nodes will not "
                        "learn where these tickets are", block, len(reports))
        pieces.extend(self.batches.placed_relayed(floor, self.limit))  # the bytes they arrived as
        return list(dict.fromkeys(pieces))[:self.limit]


class GoldKind:
    """Gold candidates prepared at this node's head (planned-gold-work payloads)."""

    name = GOLD

    def __init__(self, gateway, *, limit=HELD_LIMIT):
        self.gateway, self.limit = gateway, limit
        self._held = OrderedDict()   # piece -> its parent, oldest first
        self._lock = threading.Lock()

    def encode(self, payload):
        if type(payload) is not dict or not _GOLD_FIELDS - {"genesis"} <= payload.keys() <= (
                _GOLD_FIELDS | {"claim"}) - {"genesis"}:
            raise ValueError("Expected a planned Gold candidate")
        return encode_piece({**payload, "genesis": self.gateway.genesis})

    def _payload(self, data):
        return decode_piece(data, self.gateway.genesis, _GOLD_FIELDS, frozenset({"claim"}))

    def verify(self, data):
        try:
            payload = self._payload(data)
            validate_gold_candidate(payload["gold_candidate"])
        except ValueError:
            return False
        if not _hash(payload["head_hash"]):
            return False
        verdict = head_verdict(self.gateway, payload["head_hash"])
        if verdict is not CURRENT:
            return verdict
        settlement = self.gateway.gold_settlement
        try:
            result = settlement.prepare(payload)
        except InvalidScope:
            if "claim" in payload and not self._has_batch(settlement, payload):
                return None  # its report batch has not reached this node yet (batch kind)
            return False
        except CoreObservationError:
            return None  # includes HeadChanged; Core's refusals are not told apart from its faults
        work = result.get("work") if type(result) is dict else None
        if type(work) is dict and "claimed_gold_block" in work:
            return STALE  # already claimed on the active chain
        return True

    def _has_batch(self, settlement, payload):
        try:
            settlement.batches.require((self.gateway.genesis, payload["head_hash"], payload["request_id"]),
                                       payload["commitment"], relayed=True)
            return True
        except (InvalidScope, CoreObservationError):
            return False

    def deliver(self, data):
        payload = self._payload(data)
        self.gateway.planned_gold_work(payload)
        self.hold(payload)

    def hold(self, payload):
        """Remember a Gold candidate this node prepared, to announce it while its parent is the head."""
        try:
            data = self.encode(payload)
        except ValueError:
            return
        with self._lock:
            self._held[data] = payload["head_hash"]
            self._held.move_to_end(data)
            while len(self._held) > self.limit:
                self._held.popitem(last=False)

    def observing(self, operation):
        """Wrap the gateway's planned_gold_work: each candidate it accepts is also announced."""
        def planned_gold_work(payload):
            result = operation(payload)
            if type(payload) is dict and "gold_candidate" in payload:
                self.hold(payload)
            return result
        planned_gold_work.relay_observed = operation
        return planned_gold_work

    def pieces(self):
        head = self.gateway._head()["head_hash"]
        with self._lock:
            for data in [data for data, parent in self._held.items() if parent != head]:
                del self._held[data]  # its parent passed: the miner prepares it again on the new head
            return list(self._held)


class ReceiptKind:
    """Verified Gold audit receipts waiting for a Gold to settle them."""

    name = RECEIPT

    def __init__(self, gateway, *, limit=HELD_LIMIT):
        self.gateway, self.limit = gateway, limit
        self._anchors = {}      # request_id -> the block its piece names, kept while the receipt is stored
        self._refreshed = None  # the head at which the queue last retired settled or refused receipts
        self._lock = threading.Lock()

    def encode(self, head_hash, receipt):
        return encode_piece({"genesis": self.gateway.genesis, "head_hash": head_hash, "receipt": receipt})

    def _item(self, data):
        item = decode_piece(data, self.gateway.genesis, _RECEIPT_FIELDS)
        receipt = item["receipt"]
        # The shape CompactReceiptQueue.stage requires, and the envelope Gold submission requires of receipts.
        if (not _hash(item["head_hash"]) or type(receipt) is not str
                or not 0 < len(receipt) <= 2 * MAX_GOLD_SCRIPT_BYTES):
            raise ValueError("Expected a bounded, branch-scoped Gold receipt")
        pushed_payload(canonical_hex(receipt), RECEIPT_TAG)
        return item

    def verify(self, data):
        try:
            item = self._item(data)
        except ValueError:
            return False
        # A receipt outlives the block it was staged at until a Gold settles it:
        # once its block is known here, Core judges it at this node's own head.
        if head_verdict(self.gateway, item["head_hash"]) is None:
            return None
        head = self.gateway._head()
        if not head["ready"]:
            return None
        try:
            entries = self.gateway.gold_settlement.receipts._native(head["head_hash"], "script", item["receipt"])
        except InvalidScope:
            return STALE  # Core: "stale, invalid or already settled"
        except CoreObservationError:
            return None
        return True if entries else STALE

    def deliver(self, data):
        item = self._item(data)
        head = self.gateway._head()
        result = self.gateway.stage_compact_receipts({"head_hash": head["head_hash"], "receipt": item["receipt"]})
        staged = result.get("staged") if type(result) is dict else None
        with self._lock:
            for request in staged if type(staged) is list else ():
                # Announced again under the sender's block: the same piece, never a second copy.
                self._anchors.setdefault(request, item["head_hash"])

    def _refresh(self, head_hash):
        """Once per new head: the queue's own retirement of receipts settled on this branch or refused by Core."""
        if self._refreshed == head_hash:
            return
        try:
            self.gateway.gold_settlement.receipts.settled(head_hash)
        except Exception:
            return  # Core busy or the head moved: only receipts already checked at this head are announced
        self._refreshed = head_hash

    def pieces(self):
        head = self.gateway._head()
        if not head["ready"]:
            return []
        current = head["head_hash"]
        self._refresh(current)
        with closing(sqlite3.connect(self.gateway.gold_settlement.database, timeout=.2)) as db:
            rows = db.execute("""SELECT request_id,entry,checked_head FROM compact_gold_receipts WHERE genesis=?
                                 ORDER BY rowid DESC LIMIT ?""", (self.gateway.genesis, self.limit)).fetchall()
        pieces = []
        with self._lock:
            stored = {request for request, _, _ in rows}
            for request in [request for request in self._anchors if request not in stored]:
                del self._anchors[request]  # settled, refused or past the limit: no longer announced
            for request, entry, checked in rows:
                if checked != current:
                    continue  # not known valid at this head: it may be settled or expired
                anchor = self._anchors.setdefault(request, current)
                try:
                    pieces.append(self.encode(anchor, receipt_batch([bytes(entry)])))
                except ValueError:
                    continue  # too large for one piece: it still travels with the Gold that settles it
        return pieces


class VoteKind:
    """Signed votes on the audit payment computed at this node's head."""

    name = VOTE

    def __init__(self, gateway, payments):
        self.gateway, self.payments = gateway, payments

    def encode(self, head_hash, actor, signature):
        return encode_piece({"genesis": self.gateway.genesis, "head_hash": head_hash,
                             "actor": actor, "signature": signature})

    def _item(self, data):
        item = decode_piece(data, self.gateway.genesis, _VOTE_FIELDS)
        if (not _hash(item["head_hash"]) or type(item["actor"]) is not str
                or SCRIPT.fullmatch(item["actor"]) is None):
            raise ValueError("Expected one vote at one exact head")
        _validate_signature(item["signature"])
        return item

    def verify(self, data):
        try:
            item = self._item(data)
        except ValueError:
            return False
        current = self.payments.round
        if current is None or current.head["head_hash"] != item["head_hash"]:
            verdict = head_verdict(self.gateway, item["head_hash"])
            return STALE if verdict == STALE else None  # at this head, the payment is not computed yet
        if not current.actors or current.proposal is None:
            return STALE  # no vote is taken at this head (nothing due, or a later page)
        actor, signature = item["actor"], item["signature"]
        if actor not in current.actors:
            return False
        # The challenge covers the payment computed here, never one supplied by the neighbour.
        return True if self.payments.signer.verify(actor, signature, current.challenge(actor)) else False

    def deliver(self, data):
        item = self._item(data)
        reply = self.payments.exchange({"head_hash": item["head_hash"],
                                        "votes": {item["actor"]: item["signature"]}})
        if reply["votes"].get(item["actor"]) != item["signature"]:
            raise ValueError("The vote was not kept")

    def pieces(self):
        current = self.payments.round
        if current is None or not current.actors or current.proposal is None:
            return []
        head = current.head["head_hash"]
        return [self.encode(head, actor, signature) for actor, signature in list(current.votes.items())]


def add_gold_kinds(relay, gateway, payments=None):
    """Carry report batches, Gold candidates and receipts (block-only Gold gateway) and votes (when
    this node computes audit payments). Returns the names registered."""
    names = []
    settlement = getattr(gateway, "gold_settlement", None)
    if (settlement is not None and getattr(gateway, "archive_free_gold", False)
            and getattr(settlement, "receipts", None) is not None):
        if getattr(settlement, "batches", None) is not None:
            relay.add_kind(BatchKind(gateway))  # before gold: a claim's batch is announced first
            relay.add_kind(PlacedBatchKind(gateway))
            names += [BATCH, PLACED]
        gold = relay.add_kind(GoldKind(gateway))
        gateway.planned_gold_work = gold.observing(gateway.planned_gold_work)
        relay.add_kind(ReceiptKind(gateway))
        names += [GOLD, RECEIPT]
    if payments is not None:
        relay.add_kind(VoteKind(gateway, payments))
        names.append(VOTE)
    return names
