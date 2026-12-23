"""The Golds claimed in the chain and not yet audited, for the public ticket table (tab 02).

Core's work view lists only the Golds whose two audits passed. A Gold claimed in a block waits for its
audits for a while, and a node only knows the reports it received itself: on the issuer-free chain
(9 Dec 2026) the table of a node showed 3 rows for 80 Gold blocks. Every claim is in the chain (a
PGN-GOLD-CLAIM output of the block's coinbase), so every full node reads the same rows from its own
Core: the block's claimed range, then Core's own draw for that range (request, owner, interval, audited).

Read-only. A block is read once (cached by hash); a reorganisation is followed from the first block
whose hash changed. An audited Gold leaves this list on its branch (Core's work view shows it).
"""
from threading import Lock

from gold_chain_rules import ONE_HOUR
from horizon_core_rpc import CoreRpcError

CLAIM_TAGS = (b"PGN-GOLD-CLAIM-2", b"PGN-GOLD-CLAIM-1")
AUTONOMOUS_RECEIPT_TAG = b"PGN-A2-RECEIPT-1"  # autonomous_audits.RECEIPT_TAG
MAX_CLAIM_ROWS = 5000  # the pages of tab 02 count them all (planned_work_gateway); one draw read each


def _pushes(script):
    """The data pushes of a script, or None when it is not made of pushes only."""
    out, i = [], 0
    while i < len(script):
        op = script[i]
        i += 1
        if 1 <= op <= 75:
            size = op
        elif op == 76 and i + 1 <= len(script):
            size, i = script[i], i + 1
        elif op == 77 and i + 2 <= len(script):
            size, i = int.from_bytes(script[i:i + 2], "little"), i + 2
        elif op == 78 and i + 4 <= len(script):
            size, i = int.from_bytes(script[i:i + 4], "little"), i + 4
        else:
            return None
        if i + size > len(script):
            return None
        out.append(script[i:i + size])
        i += size
    return out


def _claim_payloads(block):
    """The (tag, payload) of each claim output in a block's coinbase (getblock verbosity 2)."""
    try:
        outputs = block["tx"][0]["vout"]
    except (KeyError, IndexError, TypeError):
        return
    for output in outputs:
        try:
            script = bytes.fromhex(output["scriptPubKey"]["hex"])
        except (KeyError, TypeError, ValueError):
            continue
        claim = _claim(script)
        if claim is not None:
            yield claim


def _claim(script):
    """The (tag, payload) of one claim script, or None."""
    pushes = _pushes(script[1:]) if script.startswith(b"\x6a") else None
    if not pushes or len(pushes) != 2 or pushes[0] not in CLAIM_TAGS or len(pushes[1]) < 44:
        return None
    return pushes[0], pushes[1]


def claimed_range(block):
    """The range number a Gold block claims (getblock verbosity 2), or None for a block without a claim."""
    for _, payload in _claim_payloads(block):
        # scope = request (32 bytes), range (uint64 LE), round (uint32 LE), owner ... (gold_audit_proof.claim)
        return int.from_bytes(payload[32:40], "little")
    return None


def _compact(data, i):
    """Bitcoin compact size at data[i]: (value, next index). IndexError when the data ends."""
    first = data[i]
    if first < 253:
        return first, i + 1
    width = {253: 2, 254: 4, 255: 8}[first]
    if i + 1 + width > len(data):
        raise IndexError("truncated compact size")
    return int.from_bytes(data[i + 1:i + 1 + width], "little"), i + 1 + width


def claimed_deadline(block):
    """The ticket hour E signed in a Gold claim's lease (Core BuildGoldClaimScript, PGN-GOLD-CLAIM-2), or None.

    Alex, 10 Dec 2026: every ticket has one deadline, fixed at its issue, shown by every node. The lease of an
    issuer-free claim is the owner's self reservation, whose deadline is that hour. Read exactly as Core writes
    it: scope (request, range, round, owner), report proof (count root, scientific root, index, path,
    signature), then lease (deadline, issuer, generation, signature, epoch reference). Anything else gives None."""
    for tag, data in _claim_payloads(block):
        if tag == CLAIM_TAGS[0]:
            hour = _claim_hour(data)
            return None if hour is None else hour[2]
    return None


def _claim_hour(data):
    """(range, owner script hex, E) of one claim payload that carries a lease, or None."""
    try:
        i = 44                                   # request 32, range 8, round 4
        size, i = _compact(data, i)
        owner = data[i:i + size]
        i += size + 32 + 32 + 4                  # count root, scientific root, report index
        count, i = _compact(data, i); i += 32 * count  # report path
        size, i = _compact(data, i); i += size   # owner signature
        if i + 8 > len(data):
            return None
        deadline = int.from_bytes(data[i:i + 8], "little")
        i += 8
        size, i = _compact(data, i); i += size   # issuer script
        i += 16                                  # generation
        size, i = _compact(data, i); i += size   # signature
    except (IndexError, KeyError):
        return None
    # Then the optional epoch reference (identity 32, ordinal 8): a self reservation always carries it.
    if len(data) not in (i, i + 40) or not 0 < deadline < 1 << 63:
        return None
    return int.from_bytes(data[32:40], "little"), owner.hex(), deadline


def receipt_hours(block):
    """{(range, owner script hex): E} of every ticket whose audits a block settles (getblock verbosity 2).

    Alex, 16 Dec 2026: the issue time of a ticket never changes. It is signed in the ticket's lease, and the receipt
    of its two audits ends with that lease: every node reads the same hour from the same block. Read exactly as Core
    writes it (EncodeCompactEarlyReceipt). A receipt that does not read to its last byte gives nothing.
    A receipt of audits made without the miner (PGN-A2-RECEIPT-1) repeats the whole claim, lease included."""
    try:
        payload = bytes.fromhex(block["tx"][0]["vin"][0]["txinwitness"][1])
        receipts = [payload]
        if payload.startswith(b"PGN-EARLY-BATCH-1"):
            count, i = _compact(payload, 17)
            receipts = []
            for _ in range(min(count, 2500)):
                size, i = _compact(payload, i)
                receipts.append(payload[i:i + size])
                i += size
    except (KeyError, IndexError, TypeError, ValueError):
        return {}
    hours = {}
    for data in receipts:
        if data.startswith(AUTONOMOUS_RECEIPT_TAG):
            try:
                size, i = _compact(data, len(AUTONOMOUS_RECEIPT_TAG))
            except (IndexError, KeyError):
                continue
            claim = _claim(data[i:i + size])
            hour = _claim_hour(claim[1]) if claim and claim[0] == CLAIM_TAGS[0] else None
            if hour and hour[2] > ONE_HOUR:
                hours[hour[:2]] = hour[2]
            continue
        if data[:17] not in (b"PGN-EARLY-COUNT-1", b"PGN-EARLY-COUNT-2"):
            continue
        try:
            number = int.from_bytes(data[49:57], "little")   # after the tag and the request
            size, i = _compact(data, 61)                     # after the round
            owner = data[i:i + size]
            i += size + 32                                   # scientific root
            if data[16:17] == b"2":                          # its place in the block's report batch
                count, i = _compact(data, i + 4)
                i += 32 * count
            size, i = _compact(data, i); i += size + 32      # owner signature, audit anchor
            size, i = _compact(data, i); i += size + 32      # challenger script, nonce
            size, i = _compact(data, i); i += size + 96      # pledge, count commitment and opening
            for _ in range(8):
                _, i = _compact(data, i)                     # sampled counts
            for _ in range(2):
                selector, i = data[i], i + 1                 # auditor, answer
                if selector == 3:
                    size, i = _compact(data, i); i += size
                size, i = _compact(data, i); i += size
            if i + 8 > len(data):
                continue                                     # no lease: a chain with an issuer
            deadline = int.from_bytes(data[i:i + 8], "little")
            size, i = _compact(data, i + 8)
            lease_owner = data[i:i + size]
            i += size + 16                                   # generation
            size, i = _compact(data, i); i += size
            if (i + 40 == len(data) and lease_owner == owner and int.from_bytes(data[i + 32:], "little") == number
                    and ONE_HOUR < deadline < 1 << 63):
                hours[number, owner.hex()] = deadline
        except IndexError:
            continue
    return hours


class ChainGoldClaims:
    def __init__(self, call, shown=lambda number: str(number + 1)):
        self.call = call
        self._shown = shown  # range of the chain -> the ticket number of Core's work view
        self._lock = Lock()
        self._scopes = {}  # height -> (claim block, request, report, owner) from the native draw
        self._blocks = []        # [(height, hash, claimed range or None)], heights 1.. in order
        self._audited = {}       # claim block -> height at which its receipt was observed
        self._page = (None, [])  # (head hash, rows): one Core read of the draws per head
        self._deadlines = {}     # claim block hash: the ticket hour E signed in its lease (None if unreadable)

    def _follow(self, head_height):
        blocks = self._blocks
        old_size = len(blocks)
        # Keep the cached prefix that is still on the active chain (a reorg drops the rest).
        # Do not mutate the cached branch until the entire common-prefix search
        # has succeeded. getblockhash may fail after one or more disconnected tips.
        shared = min(old_size, head_height)
        while shared:
            height, cached, _ = blocks[shared - 1]
            if height <= head_height and self.call("getblockhash", [height]) == cached:
                break
            shared -= 1
        if shared != old_size:
            while len(blocks) > shared:
                self._scopes.pop(len(blocks), None)
                self._deadlines.pop(blocks.pop()[1], None)
            # The claim can survive a fork that only removes its later audit receipt.
            # Proofs observed in the shared prefix remain usable. Re-query the others.
            self._audited = {key: seen for key, seen in self._audited.items() if seen <= len(blocks)}
            self._page = (None, [])
        for height in range(len(blocks) + 1, head_height + 1):
            block_hash = self.call("getblockhash", [height])
            block = self.call("getblock", [block_hash, 2])
            # A reorg can occur between any two RPCs, including during initial sync.
            # Do not let the new tip validate an old branch's interior block.
            if (not isinstance(block, dict) or not block.get("tx")
                    or block.get("hash") != block_hash or block.get("height") != height
                    or (blocks and block.get("previousblockhash") != blocks[-1][1])):
                raise CoreRpcError(-25, "Inconsistent chain while locating Gold claims")
            blocks.append((height, block_hash, claimed_range(block)))
            if blocks[-1][2] is not None:
                self._deadlines[block_hash] = claimed_deadline(block)

    def pending(self, head, exclude=()):
        """Claimed Golds still waiting for their audits at this exact head, newest first, as work rows."""
        with self._lock:
            if (self._page[0] == head["head_hash"] and len(self._blocks) == head["head_height"]
                    and (not self._blocks or self._blocks[-1][1] == head["head_hash"])):
                return [row for row in self._page[1] if row["draw"].get("request_id") not in exclude]
            self._follow(head["head_height"])
            if self._blocks and self._blocks[-1][1] != head["head_hash"]:
                raise CoreRpcError(-25, "Gold branch changed during lookup")
            rows = []
            complete = True
            for height, block_hash, number in reversed(self._blocks):
                if number is None or block_hash in self._audited:
                    continue
                try:
                    draw = self.call("getpgngoldauditdraw", [number, head["head_hash"]])
                except CoreRpcError:
                    complete = False  # retry even if the head does not advance
                    continue
                if type(draw) is not dict or draw.get("claim_block") != block_hash:
                    complete = False
                    continue
                self._scopes[height] = (block_hash, draw.get("request_id"), draw.get("report_id"), draw.get("owner"))
                if draw.get("audited") is True:
                    self._audited[block_hash] = head["head_height"]
                    continue
                rows.append(dict(height=height, block=block_hash, range=number, draw=draw,
                                 deadline=self._deadlines.get(block_hash)))
                if len(rows) >= MAX_CLAIM_ROWS:
                    break
            self._page = (head["head_hash"], rows) if complete else (None, [])
            return [row for row in rows if row["draw"].get("request_id") not in exclude]

    def scoped_blocks(self, tip, height):
        """Freeze only bindings proved by Core on the displayed branch. No RPC from a row."""
        with self._lock:
            if (not tip or not self._blocks or self._blocks[-1][:2] != (height, tip)
                    or self._page[0] != tip):
                return {}
            result = {}
            for h, block, number in self._blocks:
                scope = self._scopes.get(h)
                if (number is None or not scope or scope[0] != block
                        or not all(isinstance(value, str) and value for value in scope[1:])):
                    continue
                key = (self._shown(number), *scope[1:])
                # A draw ambiguous even within this branch must not override the native commitment.
                result[key] = None if key in result else (h, block)
            return result

    def signed_hours(self):
        """{(request, owner): E} for every Gold claim already followed, read from the claim block itself: every node
        reads the same hour from the same chain (Alex, 14 Dec 2026: Expires empty on 3 rows of WIZZ, never on ALEX)."""
        with self._lock:
            hours = {}
            for height, block, number in self._blocks:
                scope, deadline = self._scopes.get(height), self._deadlines.get(block)
                if number is None or not scope or scope[0] != block or type(deadline) is not int or deadline <= ONE_HOUR:
                    continue
                hours[(scope[1], scope[3])] = deadline
            return hours

    def gold_blocks(self):
        """{ticket number: (height, block hash)} of the block where each ticket's Gold was claimed, as followed by
        the last pending() call. Read from the blocks already followed: no Core call."""
        with self._lock:
            return {self._shown(number): (height, block_hash)
                    for height, block_hash, number in self._blocks if number is not None}
