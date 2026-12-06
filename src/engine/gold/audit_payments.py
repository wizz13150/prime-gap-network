"""Pay due audits from any full node.

At each Gold head the node computes the payment from its own Core. A node whose key belongs to the Gold plan signs that
payment. Every node gathers the votes, so whichever one publishes the next Gold can include the payment.
"""

from functools import partial
from itertools import islice
import json
import logging
from pathlib import Path
from random import uniform
import sys
from time import monotonic

from audit_payment_coordinator import active_actors, native_proposal, prepare_at_head
from light_gateway import CoreObservationError, HeadChanged, InvalidScope, _hash, _validate_signature
from light_work_client import LightWorkClient
from native_work_transport import call_work_peer
from ticket_intent import scoped_audit_challenge


ROUTE = "/v1/audit-payment-votes"
SCHEMA = "PGN_AUDIT_PAYMENT_VOTES_V1"
POLL_SECONDS = 5
MAX_RETRY_SECONDS = 60
MAX_SHARED_VOTES = 16  # Keeps a request under the gateway's 4 KiB limit.
MAX_NATIVE_PEERS = 8


def entry_gateways(genesis):
    """Read the entry points installed beside this engine, already used by its miner."""
    path = Path(sys.executable).absolute().with_name("gateway.json")
    try:
        entry = json.loads(path.read_bytes())
        if entry["genesis"] != genesis:
            return None
        trust = path.with_name("gateway-ca.pem")
        return LightWorkClient(entry["origin"], genesis, entry["pin"], timeout=5,
                               fallbacks=[(item["origin"], item["pin"]) for item in entry.get("fallbacks", ())],
                               ca_file=trust if trust.is_file() else None)
    except FileNotFoundError:
        return None
    except (OSError, ValueError, KeyError, TypeError) as error:
        logging.warning("Audit payments cannot use the installed entry points: %s", error)
        return None


class PaymentRound:
    """The payment this node computed for one exact Gold parent."""

    def __init__(self, head, proposal, actors):
        self.head, self.proposal, self.actors = head, proposal, actors
        self.votes = {}
        self.attempts = 0
        self.next_share = 0.0
        self.staged = proposal is None

    @property
    def complete(self):
        return len(self.votes) >= len(self.actors) * 2 // 3 + 1 if self.actors else True

    def challenge(self, actor):
        return scoped_audit_challenge(self.proposal.genesis, self.proposal.approval_work, self.proposal.parent, actor)


class AuditPayments:
    def __init__(self, gateway, peers=None):
        self.gateway = gateway
        self.signer = gateway.work_signer
        self.path = Path(gateway.gold_settlement.database).with_name("certified-audit-payment.json")
        self.peers = self._network_peers if peers is None else peers
        self.entry = entry_gateways(gateway.genesis) if peers is None else None
        self.round = None

    def run(self, stop):
        problem = None
        while not stop.wait(POLL_SECONDS):
            try:
                self.refresh()
                problem = None
            except Exception as error:  # A payment problem must never stop tickets, audits or Golds.
                if str(error) != problem:
                    problem = str(error)
                    logging.warning("Audit payment will retry: %s", problem)

    def refresh(self):
        head = self.gateway._head()
        if not head["ready"]:
            return
        current = self.round
        if current is None or current.head["head_hash"] != head["head_hash"]:
            current = self.round = self._open(head)
        if current.staged:
            return
        if current.actors and not (current.complete and current.attempts) and monotonic() >= current.next_share:
            self._share(current)
        if current.complete:
            current.staged = prepare_at_head(self.gateway._call, head["head_hash"], lambda *_: dict(current.votes),
                                             self.signer.verify, self.path)

    def _open(self, head):
        proposal = native_proposal(self.gateway._call, head["head_hash"])
        if proposal is None or proposal.page:
            # Later pages of an approved payment need no new vote.
            return PaymentRound(head, proposal, ())
        if proposal.genesis != self.gateway.genesis:
            raise CoreObservationError("The audit payment belongs to a different network")
        current = PaymentRound(head, proposal, active_actors(self.gateway._call, head["head_hash"]))
        own = self.signer.script
        if own in current.actors:
            try:
                current.votes[own] = self.signer.sign(own, current.challenge(own))
            except CoreObservationError as error:
                logging.warning("This node could not sign the audit payment: %s", error)
        return current

    def exchange(self, payload):
        """Trade votes with a node at the same head."""
        if (type(payload) is not dict or set(payload) != {"head_hash", "votes"} or not _hash(payload["head_hash"])
                or type(payload["votes"]) is not dict or len(payload["votes"]) > MAX_SHARED_VOTES):
            raise InvalidScope("Expected audit payment votes at one exact head")
        current = self.round
        if current is None or current.head["head_hash"] != payload["head_hash"]:
            raise HeadChanged("This node has not computed the audit payment at that head")
        self._accept(current, payload["votes"])
        return {"schema": SCHEMA, **current.head, "votes": dict(current.votes)}

    def _accept(self, current, votes):
        for actor, signature in votes.items():
            if actor not in current.actors or actor in current.votes:
                continue
            _validate_signature(signature)
            # The challenge covers the payment computed here, never an amount supplied by the other node.
            if self.signer.verify(actor, signature, current.challenge(actor)):
                current.votes[actor] = signature
            else:
                logging.warning("Ignored an audit payment vote that differs from this node's own audits")

    def _share(self, current):
        current.attempts += 1
        delay = min(MAX_RETRY_SECONDS, POLL_SECONDS * 2 ** min(current.attempts, 8))
        current.next_share = monotonic() + delay * uniform(1, 1.5)
        for peer in self.peers():
            payload = {"head_hash": current.head["head_hash"],
                       "votes": dict(islice(current.votes.items(), MAX_SHARED_VOTES))}
            try:
                reply = peer(payload)
                if reply["head_hash"] == payload["head_hash"]:
                    self._accept(current, reply["votes"])
            except (OSError, RuntimeError, ValueError, KeyError, AttributeError, TypeError):
                continue  # An absent, older or faulty node cannot delay the others.

    def _network_peers(self):
        rpc = self.signer.rpc
        if self.gateway.supports_native_work():
            for peer in rpc.call("getpgnworkpeers", [])[:MAX_NATIVE_PEERS]:
                yield partial(self._ask_native, rpc, peer)
        if self.entry is not None:
            for endpoint in self.entry._gateways:
                yield partial(self.entry._exchange_at, endpoint, "POST", ROUTE, SCHEMA)

    @staticmethod
    def _ask_native(rpc, peer, payload):
        status, reply = call_work_peer(rpc, peer, ROUTE, payload)
        if status != 200 or reply.get("schema") != SCHEMA:
            raise ValueError("The peer has no audit payment votes at this head")
        return reply
