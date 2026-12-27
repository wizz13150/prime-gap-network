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

from gold_audit_proof import GoldReport, MAX_GOLD_SCRIPT_BYTES, MAX_REPORT_BATCH, RECEIPT_TAG, ReportSlice, receipt_batch
from gold_chain_rules import rules_for
from gold_publication import pushed_payload, validate_gold_candidate
from horizon_gold_proof import canonical_hex
from light_gateway import CoreObservationError, InvalidScope, SCRIPT, _hash, _validate_signature
from self_reservations import reading
from work_relay import MAX_PIECE, STALE, piece_id


BATCH, GOLD, RECEIPT, VOTE = "batch", "gold", "receipt", "vote"
PLACED = "placed-batch"
PLACED_CHUNK = "placed-chunk"
MAX_PAYLOAD = MAX_PIECE   # 48,000 bytes: one piece and its framing fit one 64 KB Work reply
HELD_LIMIT = 256          # pieces of one kind announced per sweep at most
CURRENT = "current"       # head_verdict: the block is this node's ready head
# Blocks a placed batch is announced for after its block: about a day of blocks, the final receipt's grace.
PLACED_DEPTH = 144
WHOLE_KEPT = 2 * HELD_LIMIT  # own placed batches kept built: above what the window and its orphans hold, 48 kB each

_BATCH_FIELDS = frozenset({"genesis", "head_hash", "winner", "root", "members"})
_PLACED_FIELDS = frozenset({"genesis", "block", "parent", "root", "reports"})
_CHUNK_FIELDS = _PLACED_FIELDS | {"width", "first", "frontier"}
CHUNK_REPORTS = 32        # one aligned subtree, even with 512-byte actor scripts and a depth-16 path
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
        with reading(self.batches.database, timeout=.2) as db:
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


def _check_placed(item, reports, order=None):
    """The block, parent and root hashes and the reports of a placed piece, listed in the order given."""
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
    if reports != sorted(reports, key=order) or len({report[0] for report in reports}) != len(reports):
        raise ValueError("Expected one exact placed Gold report batch")


def _batch_order(report):
    # A ReportBatch orders its leaves by request id read as a PGN identity: the bytes reversed, not the hex text.
    return bytes.fromhex(report[0])[::-1]


class _CandidateRelay:
    """Derive public placed pieces when a complete candidate becomes the tip.
    Shared by both wire formats on the existing relay driver. Never adopt a
    winning batch or retain an extra archive. A later branch can win again.
    """

    def __init__(self):
        self.tip = None
        self.suspended = False
        self.history = []
        self.live = OrderedDict()  # height -> (block, kind, public pieces)
        self.bytes = 0
        self.ready = {}
        self.sent = OrderedDict()
        self.detached = set()
        self.whole = OrderedDict()  # (block, winner, root) -> the piece of an own batch, fixed once in a block

    def _drop(self, kind, height):
        _, name, pieces = self.live.pop(height)
        self.bytes -= sum(map(len, pieces))
        self.ready.pop(name, None)
        if hasattr(kind._transport, "withdraw_publications"):
            kind._transport.withdraw_publications(piece_id(name, data) for data in pieces)

    def _retain(self, kind, at, block, parent):
        # Both endpoints of the transfer can hold the exact same public
        # packet in WorkRelay. A stale local publisher is not enough to stop
        # the transport's automatic inventory replay to a new neighbour.
        active = {at: block, at - 1: parent}

        def ancestor(height):
            current = kind.gateway._call("getblockhash", [height])
            if not _hash(current):
                raise CoreObservationError("Uncertain placed report ancestry")
            return current

        moved = self.tip != (at - 1, parent)
        if moved and (self.live or self.sent) and self.tip and at - kind.depth <= self.tip[0] < at - 1:
            active[self.tip[0]] = ancestor(self.tip[0])
            moved = active[self.tip[0]] != self.tip[1]

        def orphan(h, old):
            if h < at - kind.depth or h > at:
                return True
            if h not in active:
                if not moved:
                    return False
                active[h] = ancestor(h)
            return active[h] != old

        # Complete every observation before changing any membership. A
        # transient read in the middle must still allow full withdrawal.
        retired = [h for h, (old, _, _) in self.live.items() if orphan(h, old)]
        removed = [i for i, (height, old) in list(self.sent.items()) if orphan(height, old)]
        for h in retired:
            self._drop(kind, h)
        if moved:
            self.detached.clear()
        for identity in removed:
            height, _ = self.sent.pop(identity)
            if height >= at - kind.depth:
                self.detached.add(identity)
        if removed:
            kind._transport.withdraw_publications(removed)

    def checked(self, kind, data, height, block):
        transport = kind._transport
        if transport is not None and hasattr(transport, "withdraw_publications"):
            identity = piece_id(kind.name, data)
            self.detached.discard(identity)
            self.sent[identity] = height, block
            if len(self.sent) > transport.max_pieces:
                self.sent.popitem(last=False)

    @staticmethod
    def _recover(kind, block, parent):
        batches = kind.batches
        if not batches.public_candidates(block, parent):
            return None
        root = batches.block_report_root(block)
        if not _hash(root):
            return None
        # A batch candidate has three 64-byte digests per member before framing.
        cap = MAX_PAYLOAD // 192
        rows = batches.public_candidates(block, parent, root, cap + 1)
        if not rows or len(rows) > cap or any(None in row for row in rows):
            return None
        whole = PlacedBatchKind(kind.gateway)
        try:
            piece = whole.encode(block, parent, root, rows)
        except ValueError:
            chunks = PlacedChunkKind(kind.gateway)
            pieces = chunks.encode_chunks(block, parent, root, rows)
            for data in pieces:
                chunks._item(data)
            return PLACED_CHUNK, pieces
        whole._item(piece)  # reconstruct the exact root with every owned leaf
        return PLACED, [piece]

    def _remember(self, kind, at, block, parent):
        if at in self.live:
            return
        try:
            result = self._recover(kind, block, parent)
        except (TypeError, ValueError, IndexError, KeyError):
            return  # incomplete or changed members never suffice
        if result is None:
            return
        if kind.gateway._call("getblockhash", [at]) != block:
            raise CoreObservationError("Report batch branch changed")
        name, pieces = result
        self.ready.pop(name, None)
        self.live[at] = (block, name, pieces)
        self.bytes += sum(map(len, pieces))
        while self.bytes > (kind.depth + 1) * MAX_PAYLOAD:
            self._drop(kind, min(self.live))

    def resume_one(self, kind, height):
        """One stored parent, or one header along the active branch, per sweep.
        Both wire formats share the resulting packets. History never claims a lot.
        """
        if not self.history:
            return
        from light_gateway import BlockUnknown
        entry = self.history.pop()
        g = kind.gateway
        floor = height - kind.depth
        try:
            if isinstance(entry, tuple):
                at, block = entry  # dense history: follow the previous header
            else:
                parent = g._call("getblockheader", [entry])
                if (parent["hash"] != entry or type(parent["height"]) is not int
                        or type(parent["confirmations"]) is not int):
                    raise CoreObservationError("Uncertain candidate parent")
                at = parent["height"] + 1
                if parent["confirmations"] <= 0 or not floor <= at < height or at in self.live:
                    return
                block = g._call("getblockhash", [at])
            if not floor <= at < height or not rules_for(g.genesis).reports_audited(at):
                return
            if not _hash(block):
                raise CoreObservationError("Uncertain candidate height")
            header = g._call("getblockheader", [block])
            if (header["hash"] != block or type(header["height"]) is not int or header["height"] != at
                    or type(header["confirmations"]) is not int or not _hash(header["previousblockhash"])):
                raise CoreObservationError("Uncertain candidate block")
            previous = header["previousblockhash"]
            if header["confirmations"] <= 0 or (isinstance(entry, str) and previous != entry):
                return
            if isinstance(entry, tuple) and at > floor:
                self.history.append((at - 1, previous))
            entry = previous  # an unreadable body must not block older headers
            self._remember(kind, at, block, previous)
        except BlockUnknown:
            return
        except (CoreObservationError, sqlite3.Error, KeyError, TypeError, ValueError):
            self.history.insert(0, entry)  # let the other parents through first

    def observe(self, kind, head):
        at, block = head["head_height"], head["head_hash"]
        if not self.suspended and self.tip == (at, block):
            return
        if not rules_for(kind.gateway.genesis).reports_audited(at):
            self._clear(kind)
            return
        try:
            header = kind._header(block)
            if (not header or type(header.get("height")) is not int or header["height"] != at
                    or type(header.get("confirmations")) is not int or header["confirmations"] <= 0
                    or not _hash(header.get("previousblockhash"))):
                raise CoreObservationError("Cannot establish report batch parent")
            parent = header["previousblockhash"]
            self._retain(kind, at, block, parent)
            self._remember(kind, at, block, parent)
            if self.tip not in ((at, block), (at - 1, parent)):
                # A canonical old tip also needs a replay when we skipped heights.
                try:
                    parents = kind.batches.candidate_parents(parent, kind.depth)
                except sqlite3.Error:
                    # Only the optional history index is busy. Keep the verified tip.
                    parents = None
                self.history = parents if parents is not None else [(at - 1, parent)]
            self.tip = (at, block)
            self.suspended = False
        except (CoreObservationError, sqlite3.Error, KeyError, TypeError, ValueError):
            self.suspend(kind)

    def suspend(self, kind):
        """Hide uncertain inventory while retaining bounded evidence for the next branch check."""
        if not self.suspended:
            self.suspended = True
            if hasattr(kind._transport, "withdraw_publications"):
                ids = set(self.sent)
                for _, name, pieces in self.live.values():
                    ids.update(piece_id(name, data) for data in pieces)
                kind._transport.withdraw_publications(ids)

    def _clear(self, kind):
        for h in list(self.live):
            self._drop(kind, h)
        if self.sent:
            kind._transport.withdraw_publications(self.sent)
            self.sent.clear()
        self.detached.clear()
        self.tip = None
        self.suspended = False
        self.history.clear()

    def pieces(self, name):
        if name not in self.ready:
            self.ready[name] = tuple(data for _, k, pieces in self.live.values() if k == name for data in pieces)
        return self.ready[name]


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
        self._retry = OrderedDict()
        self._retry_bytes = 0
        self._retry_cap = PLACED_DEPTH + 1 if self.name == PLACED else MAX_REPORT_BATCH // CHUNK_REPORTS
        self._reannounce = self._last_head = self._transport = None
        self._overflow = OrderedDict()
        self._prefer_overflow = False
        self._own_cursor = (0, 0)
        self._received_cursor = 0
        self._candidates = _CandidateRelay()
        self._candidate_cursor = 0
        self._prefer_received = False
        self._too_large = OrderedDict()

    @property
    def batches(self):
        return self.gateway.gold_settlement.batches

    def encode(self, block, parent, root, reports):
        return encode_piece({"genesis": self.gateway.genesis, "block": block, "parent": parent, "root": root,
                             "reports": sorted(list(report) for report in reports)})

    def _item(self, data):
        item = decode_piece(data, self.gateway.genesis, _PLACED_FIELDS)
        reports = item["reports"]
        _check_placed(item, reports)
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
        if self._candidates.suspended:
            return None  # transport retries after the driver revalidates the branch
        head = self.gateway._head()
        if not head["ready"]:
            return None
        header = self._header(item["block"])
        if header is None:
            return None
        if header.get("previousblockhash") != item["parent"]:
            return False
        if type(header.get("height")) is not int:
            return None
        if header["height"] < head["head_height"] - self.depth:
            return STALE
        if not header.get("confirmations", 0) > 0:
            return None  # within the window this branch can return. STALE would poison the seen cache.
        try:
            if not self.batches.owned(item["parent"]):
                return STALE  # a chain that does not audit every report keeps no places
            if self.batches.block_report_root(item["block"]) != item["root"]:
                return False
            if rules_for(self.gateway.genesis).reports_audited(header["height"]):
                self._candidates.checked(self, data, header["height"], item["block"])
            return True
        except (CoreObservationError, KeyError, TypeError, IndexError):
            return None

    def _persist(self, data):
        item = self._item(data)
        header = self._header(item["block"])
        if header is None or type(header.get("height")) is not int:
            raise CoreObservationError("The placed batch's block is not known here")
        if not header.get("confirmations", 0) > 0 or header.get("previousblockhash") != item["parent"]:
            raise CoreObservationError("The placed batch's block moved before delivery")
        self.batches.keep_placed(item["block"], item["parent"], header["height"], item["batch"], item["rows"],
                                 data, first=item.get("first"))

    def deliver(self, data):
        # WorkRelay already has these bytes and de-duplicates the next INV. An RPC or SQLite outage
        # at this precise point must not leave the owner waiting for a restart. One driver, no thread.
        try:
            self._persist(data)
        except CoreObservationError:
            data = bytes(data)
            if data not in self._retry:
                self._retry[data] = len(data)
                self._retry_bytes += len(data)
            # One full 65,536-member batch with typical scripts fits in 24 MiB. Share
            # immutable byte objects with the transport store, keeping a hard byte cap.
            while len(self._retry) > self._retry_cap or self._retry_bytes > (24 << 20):
                old, size = self._retry.popitem(last=False)
                self._retry_bytes -= size
                # A data frame can have several accepted chunks before the first write fails.
                # Preserve their ids in a second bounded ring, borrowing the transport's bytes.
                self._overflow[piece_id(self.name, old).hex()] = None
                if len(self._overflow) > 4096:
                    self._overflow.popitem(last=False)
                    logging.getLogger(__name__).warning("Placed retry id overflow, oldest id evicted")
            raise
        self._retry_bytes -= self._retry.pop(bytes(data), 0)

    def _retry_one(self):
        if not self._retry and not self._overflow:
            return
        key = None
        if self._overflow and (self._prefer_overflow or not self._retry):
            key = next(iter(self._overflow))
            self._overflow.move_to_end(key)
            held = self._transport.get(key) if self._transport else None
            if held is None:
                self._overflow.pop(key)
                logging.getLogger(__name__).warning("Placed retry piece left the transport before storage")
                return
            data = held[1]
        else:
            data = next(iter(self._retry))
            self._retry.move_to_end(data)
        self._prefer_overflow = not self._prefer_overflow
        try:
            verdict = self.verify(data)  # repeat canonicality, depth, chain rules and root checks
            if verdict is None:
                return
            if verdict is True:
                self._persist(data)
        except CoreObservationError:
            return
        if key is not None:
            self._overflow.pop(key)
        self._retry_bytes -= self._retry.pop(data, 0)

    def _own(self, floor):
        last, resume = self._own_cursor
        for rowid, block, parent, winner, root, count in self.batches.own_placements(
                floor, last - bool(resume), HELD_LIMIT):
            self._own_cursor = (rowid, 0)
            if not count or count > MAX_REPORT_BATCH:
                continue
            # At least 3 * 64 hex digits per report, before owner and framing. Avoid loading
            # a large batch even to decide if it fits. Small batches retain their exact wire bytes.
            if count <= MAX_PAYLOAD // 192:
                key = block, winner, root
                whole = self._candidates.whole.get(key)
                if whole is None:
                    rows = self.batches.placement_rows(parent, winner, 0, count, root)
                    try:
                        if not rows:
                            raise ValueError("Incomplete batch, check slices independently")
                        built = self.encode(block, parent, root, [r[1:5] for r in rows])
                        PlacedBatchKind._item(self, built)  # its reports give this root: judged once, before it is kept
                    except ValueError:
                        pass
                    else:
                        self._candidates.whole[key] = whole = built
                        while len(self._candidates.whole) > WHOLE_KEPT:
                            self._candidates.whole.popitem(last=False)
                if whole is not None:
                    if self.name == PLACED:
                        yield whole
                    continue
            if self.name == PLACED:
                if block not in self._too_large:
                    self._too_large[block] = None
                    if len(self._too_large) > PLACED_DEPTH + 1:
                        self._too_large.popitem(last=False)
                    logging.getLogger(__name__).warning(
                        "Block %s carries %d reports, using placed-chunk for upgraded peers", block, count)
                continue
            start = resume if rowid == last else 0
            for first in range(start, count, CHUNK_REPORTS):
                end = min(first + CHUNK_REPORTS, count)
                self._own_cursor = (rowid, end if end < count else 0)
                rows = self.batches.placement_rows(parent, winner, first, end, root)
                if not rows:
                    continue
                # The only outside subtrees are the left siblings on the first path and
                # the right siblings on the last path, in depth-first left-to-right order.
                left, right = json.loads(rows[0][5]), json.loads(rows[-1][5])
                frontier = [left[i] for i in reversed(range(len(left))) if first & (1 << i)]
                frontier.extend(v for i, v in enumerate(right) if not (end - 1) & (1 << i))
                yield self._chunk(block, parent, root, count, first, [r[1:5] for r in rows], frontier)

    def _received(self, floor):
        for rowid, piece in self.batches.placement_page(
                floor, self._received_cursor, self.limit, self.name == PLACED_CHUNK):
            self._received_cursor = rowid
            yield piece

    def pieces(self):
        try:
            head = self.gateway._head()
        except CoreObservationError:
            self._candidates.suspend(self)
            return []
        if not head["ready"]:
            self._candidates.suspend(self)
            return []
        self._candidates.observe(self, head)
        if self._candidates.suspended:
            return []
        if self.name == PLACED:
            self._candidates.resume_one(self, head["head_height"])
        self._retry_one()
        if self._reannounce and self._last_head != head["head_hash"]:
            if self._last_head is not None:
                # The neighbour may have dropped the pending piece while it was on another branch.
                self._reannounce((self.name,))
            self._last_head = head["head_hash"]
        floor = head["head_height"] - self.depth
        own, received = self._own(floor), self._received(floor)
        out = {}
        promoted = self._candidates.pieces(self.name)
        if promoted and self.limit > 0:
            # One rotating slot; preserve both ordinary publishers even with limit=1.
            stride = 2 if self.limit == 1 else 1
            if self._candidate_cursor % stride == 0:
                out[promoted[(self._candidate_cursor // stride) % len(promoted)]] = None
            self._candidate_cursor += 1
        # Independent cursors. Alternate even with a cap of one, then let the other side fill.
        while len(out) < self.limit:
            first, second = (received, own) if self._prefer_received else (own, received)
            data = next(first, None)
            if data is None:
                data = next(second, None)
                if data is None:
                    break
            self._prefer_received = not self._prefer_received
            if self._candidates.detached and piece_id(self.name, data) in self._candidates.detached:
                continue
            out[data] = None
        return list(out)


class PlacedChunkKind(PlacedBatchKind):
    """Independently verified slices. The root commits tree width, not an exact leaf count.
    A full slice can occur once per aligned position. A shorter one must prove all remaining
    leaves are padding. Old nodes answer STALE for this new kind without striking the sender."""

    name = PLACED_CHUNK

    def _chunk(self, block, parent, root, count, first, reports, frontier):
        return encode_piece({"genesis": self.gateway.genesis, "block": block, "parent": parent,
                             "root": root, "width": 1 << (count - 1).bit_length(), "first": first,
                             "reports": reports, "frontier": frontier})

    def encode_chunks(self, block, parent, root, reports):
        """Reference encoder for a complete in-memory batch. Production reads only each slice's two paths."""
        rows = [(request, "0", 0, actor, count, science, None) for request, actor, count, science in reports]
        batch = self.batches.report_batch(self.gateway.genesis, rows, True)
        if batch.root != root:
            raise ValueError("The listed reports do not give this root")
        ordered = sorted(reports, key=_batch_order)
        return [self._chunk(block, parent, root, len(ordered), first, ordered[first:first + CHUNK_REPORTS],
                            batch.frontier(first, min(first + CHUNK_REPORTS, len(ordered))))
                for first in range(0, len(ordered), CHUNK_REPORTS)]

    def _item(self, data):
        item = decode_piece(data, self.gateway.genesis, _CHUNK_FIELDS)
        reports, first, width = item["reports"], item["first"], item["width"]
        _check_placed(item, reports, _batch_order)
        if (type(width) is not int or not 1 <= width <= MAX_REPORT_BATCH or width & (width - 1)
                or type(first) is not int or first < 0 or first % CHUNK_REPORTS or len(reports) > CHUNK_REPORTS
                or first + len(reports) > width):
            raise ValueError("Expected one aligned placed report slice")
        total = width if len(reports) == CHUNK_REPORTS else first + len(reports)
        if 1 << (total - 1).bit_length() != width:
            raise ValueError("Wrong final slice width")
        item["rows"] = [(request, "0", 0, actor, count, science, None) for request, actor, count, science in reports]
        leaves = [GoldReport(self.gateway.genesis, request, 0, 0, actor, count, science).owned_leaf
                  for request, actor, count, science in reports]
        item["batch"] = ReportSlice([report[0] for report in reports], leaves, first, total, item["frontier"])
        if item["batch"].root != item["root"]:
            raise ValueError("The listed reports do not give this root")
        return item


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
        with reading(self.gateway.gold_settlement.database, timeout=.2) as db:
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
            candidates = _CandidateRelay()
            for kind in (PlacedBatchKind(gateway), PlacedChunkKind(gateway)):
                kind._candidates = candidates
                kind._reannounce = getattr(relay, "reannounce", None)
                kind._transport = getattr(relay, "relay", None)
                relay.add_kind(kind)
            names += [BATCH, PLACED, PLACED_CHUNK]
        gold = relay.add_kind(GoldKind(gateway))
        gateway.planned_gold_work = gold.observing(gateway.planned_gold_work)
        relay.add_kind(ReceiptKind(gateway))
        names += [GOLD, RECEIPT]
    if payments is not None:
        relay.add_kind(VoteKind(gateway, payments))
        names.append(VOTE)
    return names
