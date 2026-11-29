"""Relay incumbent approvals for a deterministic Gold plan on the current branch."""

from base64 import b64decode
from struct import unpack_from
from threading import Lock

from gold_audit_dialogue import serialize
from gold_ticket_plan import PLAN_GRACE_BLOCKS
from horizon_gold_proof import compact, push
from light_gateway import CoreObservationError, InvalidScope, _hash, _validate_signature, _wire


NEXT_PLAN_TAG = b"PGN-GOLD-NEXT-LANES-1"
APPROVAL_TAG = b"PGN-GOLD-LANE-APPROVALS-1"
MAX_APPROVAL_BYTES = 131_072


class GoldPlanApprovals:
    def __init__(self, gateway, local_signer=None):
        self.gateway = gateway
        self.local_signer = local_signer
        self._lock = Lock()
        self._parent = None
        self._votes = {}

    def stage(self, payload):
        if (type(payload) is not dict or set(payload) != {"head_hash", "actor_script", "signature"}
                or not _hash(payload["head_hash"])):
            raise InvalidScope("Expected a scoped Gold plan approval")
        g = self.gateway
        head = g._ready_head(payload["head_hash"], "Gold plan approval")
        anchor, plan = g.gold_plan_at(head)
        actor, signature = payload["actor_script"], payload["signature"]
        if actor not in plan.actors:
            raise InvalidScope("Gold plan approval needs an incumbent signer")
        _validate_signature(signature)
        if anchor["anchor_height"] and head["head_height"] - anchor["anchor_height"] < PLAN_GRACE_BLOCKS:
            raise InvalidScope("The previous Gold plan still has its grace period")
        index = plan.actors.index(actor)
        raw = b64decode(signature, validate=True)
        with self._lock:
            known = self._parent == head["head_hash"] and self._votes.get(index) == raw
        if not known:
            try:
                successor = plan.successor(head["head_height"] + 1)
            except ValueError as error:
                raise InvalidScope("The current Gold plan cannot extend its range") from error
            _, challenge = successor.approval(g.genesis, anchor["anchor"], head["head_hash"], actor)
            decoded = g._call("decodescript", [actor])
            address = decoded.get("address") if isinstance(decoded, dict) else None
            _wire(isinstance(address, str) and bool(address), "Gold plan incumbent address")
            if g._call("verifymessage", [address, signature, challenge]) is not True:
                raise InvalidScope("Signature does not authorize this Gold successor")
        with self._lock:
            g._ready_head(head["head_hash"], "Gold plan approval")
            if self._parent != head["head_hash"]:
                self._parent = head["head_hash"]
                self._votes.clear()
            self._votes.setdefault(index, raw)
        return {"schema": "PGN_LIGHT_GOLD_PLAN_APPROVAL_V1", **head, "accepted": True}

    def scripts_for(self, head, claim_payload, plan_nears_exhaustion=None):
        with self._lock:
            if self._parent != head["head_hash"]:
                return ()
            votes = self._votes.copy()
        if len(claim_payload) < 44:
            return ()
        anchor, plan = self.gateway.gold_plan_at(head)
        round_index, = unpack_from("<I", claim_payload, 40)
        if anchor["anchor_height"] and head["head_height"] - anchor["anchor_height"] < PLAN_GRACE_BLOCKS:
            return ()
        # Any lane can carry the successor once a signed report from a lane
        # on this plan has entered its last quarter.
        first_late_round = plan.rounds * 3 // 4
        if round_index >= self.gateway.gold_ticket_round_limit_at(head) or (
            round_index < first_late_round
            and (plan_nears_exhaustion is None
                 or not plan_nears_exhaustion(anchor["anchor"], first_late_round, plan.rounds))
        ):
            return ()
        quorum = len(plan.actors) * 2 // 3 + 1
        if len(votes) + 1 < quorum:
            return ()
        successor = plan.successor(head["head_height"] + 1)
        if len(votes) < quorum:
            signer = self.local_signer
            if signer is None or signer.script not in plan.actors:
                return ()
            index = plan.actors.index(signer.script)
            if index in votes:
                return ()
            parent = head["head_hash"]
            _, challenge = successor.approval(self.gateway.genesis, anchor["anchor"], parent, signer.script)
            try:
                signature = signer.sign(signer.script, challenge)
            except CoreObservationError:
                return ()
            self.stage({"head_hash": parent, "actor_script": signer.script, "signature": signature})
            votes[index] = b64decode(signature, validate=True)
        chosen = sorted(votes.items())[:quorum]
        approvals = compact(quorum) + b"".join(compact(index) + serialize(raw) for index, raw in chosen)
        if len(approvals) > MAX_APPROVAL_BYTES:
            return ()
        return (b"\x6a" + push(NEXT_PLAN_TAG) + push(successor.encode()),
                b"\x6a" + push(APPROVAL_TAG) + push(approvals))
