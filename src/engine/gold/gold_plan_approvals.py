"""Relay incumbent approvals for a deterministic Gold plan on the current branch."""

from base64 import b64decode
from hashlib import sha256
import json
from struct import unpack_from
from threading import Lock

from gold_audit_dialogue import serialize
from gold_audit_proof import GOLD_MAX_BASE_BYTES
from gold_ticket_plan import GoldTicketPlan, PLAN_GRACE_BLOCKS
from horizon_gold_proof import canonical_hex, compact, push
from lease_epoch import BOUNDED_FRONTIER_DOMAIN, FRONTIER_DOMAIN, LeaseEpoch
from light_gateway import CoreObservationError, HeadChanged, InvalidScope, _hash, _validate_signature, _wire
from ticket_intent import scoped_audit_challenge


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
        self._roster_votes = {}

    def stage(self, payload):
        required = {"head_hash", "actor_script", "signature"}
        if (type(payload) is not dict or set(payload) - {"next_plan"} != required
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
        try:
            proposed = GoldTicketPlan.from_hex(payload["next_plan"]) if "next_plan" in payload else None
            successor = plan.successor(head["head_height"] + 1, actors=None if proposed is None else proposed.actors)
        except ValueError as error:
            raise InvalidScope("The current Gold plan cannot extend its range") from error
        if proposed is not None and (proposed != successor or proposed.actors == plan.actors):
            raise InvalidScope("The next roster must preserve the Gold range and schedule")
        with self._lock:
            prior = self._votes.get(index) if proposed is None else self._roster_votes.get(index)
            choice = raw if proposed is None else (successor, raw)
            known = self._parent == head["head_hash"] and prior == choice
        if not known:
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
                self._roster_votes.clear()
            votes = self._votes if proposed is None else self._roster_votes
            if votes.setdefault(index, choice) != choice and proposed is not None:
                raise InvalidScope("This incumbent already approved another roster at the same head")
        return {"schema": "PGN_LIGHT_GOLD_PLAN_APPROVAL_V1", **head, "accepted": True}

    def scripts_for(self, head, claim_payload, plan_nears_exhaustion=None):
        with self._lock:
            if self._parent != head["head_hash"]:
                return ()
            votes = self._votes.copy()
            roster_votes = self._roster_votes.copy()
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
        proposals = {}
        for index, (candidate, raw) in roster_votes.items():
            proposals.setdefault(candidate, {})[index] = raw
        for candidate, signed in proposals.items():
            if len(signed) >= quorum:
                return self._scripts(candidate, signed, quorum)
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
        return self._scripts(successor, votes, quorum)

    @staticmethod
    def _scripts(successor, votes, quorum):
        chosen = sorted(votes.items())[:quorum]
        approvals = compact(quorum) + b"".join(compact(index) + serialize(raw) for index, raw in chosen)
        if len(approvals) > MAX_APPROVAL_BYTES:
            return ()
        return (b"\x6a" + push(NEXT_PLAN_TAG) + push(successor.encode()),
                b"\x6a" + push(APPROVAL_TAG) + push(approvals))


class FirstGoldLeaseHandover:
    """Optional pre-authorized lease handover in Horizon's own Work profile."""

    def __init__(self, gateway, path):
        self.gateway = gateway
        self.path = path

    def script_for(self, head, budget):
        if budget <= 0 or self.path.is_symlink() or not self.path.is_file():
            return None
        try:
            with self.path.open("rb") as source:
                limit = 2 * GOLD_MAX_BASE_BYTES + 16_384
                data = source.read(limit + 1)
            if len(data) > limit:
                return None
            return self._verified_script(head, budget, json.loads(data))
        except HeadChanged:
            raise
        except (OSError, ValueError, TypeError, KeyError, CoreObservationError):
            return None

    def _verified_script(self, head, budget, capsule):
        g = self.gateway
        parent = head["head_hash"]
        if not isinstance(capsule, dict) or capsule.get("signed") is not True:
            return None
        epoch = LeaseEpoch.from_hex(capsule["epoch_wire"])
        if (epoch.first_range_68 is None or epoch.identity != capsule["epoch_sha256"]
                or epoch.genesis != g.genesis or epoch.checkpoint != parent
                or capsule.get("tip") != parent or capsule.get("anchor") != epoch.anchor):
            return None
        if g.gold_lease_epoch_at(head) is not None:
            return None
        scope, plan = g.gold_plan_at(head)
        if (scope["anchor"] != epoch.anchor or plan.first_range != epoch.first_range_68
                or (len(plan.actors), plan.rounds) != (epoch.logical_lanes, epoch.rounds)):
            return None
        inventory = canonical_hex(capsule["retained_inventory"])
        inventory_digest = sha256(inventory).digest()
        if (len(inventory) % 64 or inventory_digest.hex() != capsule["retained_inventory_sha256"]
                or any(ordinal % epoch.logical_lanes not in epoch.reusable_lanes for ordinal in epoch.occupied)):
            return None
        records = [inventory[start:start+64] for start in range(0, len(inventory), 64)]
        requests = {entry[:32] for entry in records}
        empty = bytes(32)
        if (len(requests) != len(epoch.occupied) or records != sorted(set(records))
                or any(entry[:32] == empty or entry[32:] == empty for entry in records)):
            return None
        signatures = capsule.get("signatures")
        if signatures is None:
            signatures = [capsule.get("signature")]
        if not isinstance(signatures, list) or len(signatures) != len(epoch.reusable_lanes):
            return None
        for signature in signatures:
            _validate_signature(signature)
        payload = (serialize(epoch.encoded) + serialize(inventory) + compact(len(signatures))
                   + b"".join(serialize(b64decode(sig, validate=True)) for sig in signatures))
        script = b"\x6a" + push(b"PGN-GOLD-LEASE-HANDOVER-1") + push(payload)
        if len(script) + 16 > budget:
            return None
        capability = g._call("help", ["getpgnscientifictemplate"])
        domain = BOUNDED_FRONTIER_DOMAIN if epoch.end_range_68 is not None else FRONTIER_DOMAIN
        version = domain.rstrip(b"\0").decode("ascii")
        if (not isinstance(capability, str) or "lease_handover" not in capability or version not in capability
                or (len(records) != len(requests) and "lease_handover_multi_proof" not in capability)):
            return None
        roster = g._call("getpgnleaseauthorities", [parent])
        if (not isinstance(roster, dict) or roster.get("genesis") != g.genesis or roster.get("head_hash") != parent
                or not isinstance(roster.get("issuers"), list) or any(actor not in roster["issuers"] for actor in epoch.issuers)):
            return None
        identity = sha256(b"PGN/GOLD/LEASE-HANDOVER-INVENTORY/1\0" +
                          bytes.fromhex(epoch.identity) + inventory_digest).hexdigest()
        for lane, signature in zip(epoch.reusable_lanes, signatures):
            actor = plan.actors[lane]
            decoded = g._call("decodescript", [actor])
            address = decoded.get("address") if isinstance(decoded, dict) else None
            if (not isinstance(address, str) or not address
                    or g._call("verifymessage", [address, signature,
                        scoped_audit_challenge(g.genesis, identity, parent, actor)]) is not True):
                return None
        g._ready_head(parent, "Gold lease handover")
        return script.hex()
