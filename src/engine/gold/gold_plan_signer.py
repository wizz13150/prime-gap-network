"""Approve only the deterministic continuation of a locally authorized Gold plan."""

from time import monotonic

from gold_ticket_plan import GoldTicketPlan, PLAN_GRACE_BLOCKS
from ticket_intent import _id, _script


class GoldPlanSigner:
    def __init__(self, client, actor, sign, authority):
        if (type(authority) is not dict or set(authority) - {"next_actors"} != {"first_range", "policy_sha256"}
                or type(authority["first_range"]) is not int or not 0 <= authority["first_range"] < 2**64):
            raise ValueError("Invalid local Gold plan authority")
        _id(authority["policy_sha256"])
        self.client, self.actor, self.sign = client, actor, sign
        self.first_range, self.policy = authority["first_range"], authority["policy_sha256"]
        self.next_actors = authority.get("next_actors")
        if self.next_actors is not None:
            if (type(self.next_actors) is not list or not self.next_actors
                    or any(type(script) is not str for script in self.next_actors)
                    or self.next_actors != sorted(set(self.next_actors))):
                raise ValueError("Invalid approved Gold roster")
            for script in self.next_actors:
                _script(script)
        self._parent = None
        self._signature = None
        self._successor = None
        self._next_attempt = 0.0

    def submit(self, status):
        if not status.get("ready") or status.get("gold_plan_renewal") is not True:
            return 0
        anchor = status["ticket_plan"]
        if anchor["anchor_height"] and status["head_height"] - anchor["anchor_height"] < PLAN_GRACE_BLOCKS:
            return 0
        head = status["head_hash"]
        now = monotonic()
        if self._parent != head:
            self._parent, self._signature, self._successor, self._next_attempt = head, None, None, 0.0
        if now < self._next_attempt:
            return 0
        self._next_attempt = now + 30.0
        if self._signature is None:
            scope = self.client.gold_plan_for_approval(head)
            if (scope["anchor"] != anchor["anchor"] or scope["anchor_height"] != anchor["anchor_height"]
                    or scope["head_height"] != status["head_height"]):
                return 0
            plan = GoldTicketPlan.from_hex(scope["plan"])
            if (plan.authority_hash() != self.policy or self.actor not in plan.actors
                    or plan.rounds != status["ticket_plan_rounds"]):
                return 0
            distance = plan.first_range - self.first_range
            if distance < 0 or distance % (plan.rounds * len(plan.actors)):
                return 0
            successor = plan.successor(status["head_height"] + 1, actors=self.next_actors)
            if successor.actors == plan.actors and successor.authority_hash() != self.policy:
                return 0
            if successor.actors != plan.actors:
                self._successor = successor
            _, challenge = successor.approval(self.client.genesis, scope["anchor"], head, self.actor)
            self._signature = self.sign(challenge)
        if self._successor is None:
            return self.client.stage_gold_plan_approval(head, self.actor, self._signature)
        return self.client.stage_gold_plan_approval(head, self.actor, self._signature, next_plan=self._successor)
