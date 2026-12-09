"""Issuer-free Gold audits: this node's own view of the auditor draw.

On a genesis whose rules say DRAWN_RECENT_WORK (gold_chain_rules.py) nobody is
enrolled to audit. The two answers of a Gold come from two distinct authors of
recent Gold, never its miner, drawn on the beacon (the block after the claim).
The node reads the draw from its own Core (getpgngoldauditdraw), which computes
it with the same code as block validation, and checks the seed against the
engine mirror. Issuer geneses never reach this module.
"""

import re

from gold_chain_rules import open_audit_seed, rules_for
from horizon_core_rpc import CoreRpcError

HASH = re.compile(r"[0-9a-f]{64}")
SCRIPT = re.compile(r"(?:[0-9a-f]{2}){1,10000}")
FIELDS = {"claim_block", "request_id", "report_id", "owner", "bootstrap", "entries", "ranked"}
BEACON_FIELDS = {"beacon", "seed", "window"}


class OpenAuditDrawError(ValueError):
    pass


def _check(condition, what):
    if not condition:
        raise OpenAuditDrawError(f"Invalid open audit draw: {what}")


class OpenAuditDraw:
    def __init__(self, call, genesis):
        self.call, self.genesis = call, genesis
        self.rules = rules_for(genesis)
        self._seen = {}

    @property
    def active(self):
        return self.rules.open_audits

    def read(self, range_number, head_hash, actor=None):
        """The draw of the Gold claimed on range_number, at exactly head_hash.

        None when the range has no claim on this branch. With actor, "drawn" says
        whether that script may answer in the next block."""
        if not self.active:
            raise OpenAuditDrawError("This chain enrolls its auditors")
        _check(type(range_number) is int and range_number >= 0, "range")
        _check(type(head_hash) is str and HASH.fullmatch(head_hash) is not None, "head")
        key = (range_number, head_hash, actor)
        if key in self._seen:
            return self._seen[key]
        params = [range_number, head_hash] + ([actor] if actor is not None else [])
        try:
            draw = self.call("getpgngoldauditdraw", params)
        except CoreRpcError as error:
            if error.code == -25 and str(error) == "The range has no Gold claim on this branch":
                return None
            raise
        _check(type(draw) is dict and FIELDS <= draw.keys(), "fields")
        for name in ("claim_block", "request_id", "report_id"):
            _check(type(draw[name]) is str and HASH.fullmatch(draw[name]) is not None, name)
        _check(type(draw["owner"]) is str and SCRIPT.fullmatch(draw["owner"]) is not None, "owner")
        _check(type(draw["bootstrap"]) is bool and type(draw["entries"]) is int and draw["entries"] >= 0, "state")
        ranked = draw["ranked"]
        _check(type(ranked) is list and len(ranked) <= min(draw["entries"], self.rules.draw.limit)
               and all(type(s) is str and SCRIPT.fullmatch(s) and s != draw["owner"] for s in ranked), "ranks")
        if "beacon" in draw:
            _check(BEACON_FIELDS <= draw.keys() and HASH.fullmatch(draw["beacon"]) is not None, "beacon")
            # Core and the engine mirror must agree on the samples, or this node would answer the wrong ones.
            _check(draw["seed"] == open_audit_seed(self.genesis, draw["beacon"], draw["request_id"],
                                                   draw["report_id"]), "seed differs from the engine mirror")
            _check(type(draw["window"]) is int and self.rules.draw.start <= draw["window"] <= self.rules.draw.limit,
                   "window")
            if actor is not None:
                _check(type(draw.get("drawn")) is bool, "drawn")
        else:
            _check(not ranked and not BEACON_FIELDS & draw.keys() and "drawn" not in draw, "draw before its beacon")
        if len(self._seen) > 4096:
            self._seen.clear()
        self._seen[key] = draw
        return draw

    def may_answer(self, range_number, head_hash, actor):
        """True when actor may sign an answer for this Gold in the next block."""
        draw = self.read(range_number, head_hash, actor)
        # The miner answers its own Gold only under the solo bootstrap, as this node's Core says (draw["solo"]).
        return (draw is not None and (actor != draw["owner"] or draw.get("solo") is True)
                and draw.get("drawn") is True)

    def seed(self, range_number, head_hash):
        """The sample seed once the beacon exists, else None."""
        draw = self.read(range_number, head_hash)
        return None if draw is None else draw.get("seed")


def draw_for(gateway):
    """One draw reader per gateway, None on issuer chains."""
    draw = getattr(gateway, "open_audit_draw", None)
    if draw is None and rules_for(gateway.genesis).open_audits:
        draw = gateway.open_audit_draw = OpenAuditDraw(gateway._call, gateway.genesis)
    return draw
