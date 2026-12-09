"""The Golds claimed in the chain and not yet audited, for the public ticket table (tab 02).

Core's work view lists only the Golds whose two audits passed. A Gold claimed in a block waits for its
audits for a while, and a node only knows the reports it received itself: on the issuer-free chain
(9 Dec 2026) the table of a node showed 3 rows for 80 Gold blocks. Every claim is in the chain (a
PGN-GOLD-CLAIM output of the block's coinbase), so every full node reads the same rows from its own
Core: the block's claimed range, then Core's own draw for that range (request, owner, interval, audited).

Read-only. A block is read once (cached by hash); a reorganisation is followed from the first block
whose hash changed. An audited Gold leaves this list for good (Core's work view shows it).
"""
from threading import Lock

from horizon_core_rpc import CoreRpcError

CLAIM_TAGS = (b"PGN-GOLD-CLAIM-2", b"PGN-GOLD-CLAIM-1")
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


def claimed_range(block):
    """The range number a Gold block claims (getblock verbosity 2), or None for a block without a claim."""
    try:
        outputs = block["tx"][0]["vout"]
    except (KeyError, IndexError, TypeError):
        return None
    for output in outputs:
        try:
            script = bytes.fromhex(output["scriptPubKey"]["hex"])
        except (KeyError, TypeError, ValueError):
            continue
        if not script.startswith(b"\x6a"):
            continue
        pushes = _pushes(script[1:])
        if not pushes or len(pushes) != 2 or pushes[0] not in CLAIM_TAGS or len(pushes[1]) < 44:
            continue
        # scope = request (32 bytes), range (uint64 LE), round (uint32 LE), owner ... (gold_audit_proof.claim)
        return int.from_bytes(pushes[1][32:40], "little")
    return None


class ChainGoldClaims:
    def __init__(self, call):
        self.call = call
        self._lock = Lock()
        self._blocks = []        # [(height, hash, claimed range or None)], heights 1.. in order
        self._audited = set()    # claim blocks whose Gold audits passed: final, their draw is never read again
        self._page = (None, [])  # (head hash, rows): one Core read of the draws per head

    def _follow(self, head_height):
        blocks = self._blocks
        # Keep the cached prefix that is still on the active chain (a reorg drops the rest).
        while blocks:
            height, cached, _ = blocks[-1]
            if height <= head_height and self.call("getblockhash", [height]) == cached:
                break
            blocks.pop()
        for height in range(len(blocks) + 1, head_height + 1):
            block_hash = self.call("getblockhash", [height])
            block = self.call("getblock", [block_hash, 2])
            blocks.append((height, block_hash, claimed_range(block) if type(block) is dict else None))

    def pending(self, head, exclude=()):
        """Claimed Golds still waiting for their audits at this exact head, newest first, as work rows."""
        with self._lock:
            if self._page[0] == head["head_hash"]:
                return [row for row in self._page[1] if row["draw"].get("request_id") not in exclude]
            self._follow(head["head_height"])
            rows = []
            for height, block_hash, number in reversed(self._blocks):
                if number is None or block_hash in self._audited:
                    continue  # a reorg changes the block hash, so an audited block found again is the same Gold
                try:
                    draw = self.call("getpgngoldauditdraw", [number, head["head_hash"]])
                except CoreRpcError:
                    continue  # the claim is not readable at this head (Core moved): the next page reads it
                if type(draw) is not dict or draw.get("claim_block") != block_hash:
                    continue
                if draw.get("audited") is True:
                    self._audited.add(block_hash)
                    continue
                rows.append(dict(height=height, block=block_hash, range=number, draw=draw))
                if len(rows) >= MAX_CLAIM_ROWS:
                    break
            self._page = (head["head_hash"], rows)
            return [row for row in rows if row["draw"].get("request_id") not in exclude]

    def gold_blocks(self):
        """{ticket number: (height, block hash)} of the block where each ticket's Gold was claimed, as followed by
        the last pending() call. Read from the blocks already followed: no Core call."""
        with self._lock:
            return {str(number + 1): (height, block_hash)
                    for height, block_hash, number in self._blocks if number is not None}
