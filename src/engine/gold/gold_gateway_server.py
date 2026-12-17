"""HTTPS gateway for the Gold Full Node's own Core."""

import argparse
from dataclasses import asdict
from datetime import datetime, timedelta, timezone
from ipaddress import ip_address
import json
from concurrent.futures import ThreadPoolExecutor
from functools import lru_cache
from http.server import HTTPServer
from pathlib import Path
import logging
import re
import sqlite3
import ssl
import sys
from threading import BoundedSemaphore, Event, Lock, Thread
from time import monotonic, time

from compact_audit_relay import AUDIT_LEASE_SECONDS
from horizon_core_rpc import CoreRpc, CoreRpcError, CoreRpcUnavailable
from early_gold_challenges import ChallengeStore, CoreEarlyAuditIssuer, EarlyGoldChallengeBroker
from gold_audit_proof import EarlyAuditScope
from gold_work_identity import DEFAULT_WORK_PORT, probe_native_work_peer, signed_identity
from late_audit_challenge import ROUTE as LATE_AUDIT_ROUTE, SCHEMA as LATE_AUDIT_SCHEMA
from late_audit_challenge import LateAuditChallenge, offer_authorization
from lease_epoch import LeaseEpoch, epoch_lease_reference
from light_gateway import CoreObservationError, HeadChanged, InvalidScope, _hash, _uint, _validate_signature, _wire
from light_wallet_worker import Wallet, WalletError
from light_wallet_gateway import LightWalletGateway
from light_work_client import LightWorkClient, WorkConnectionError, certificate_key_pin
from native_work_transport import (IDENTITY_SCHEMA, REQUEST_ID, ReplyRouter, call_work_peer, connection_session,
                                   dispatch_work_frame, verify_work_peer, work_identity_challenge, work_overloaded,
                                   work_rejected)
from neighbour_relay import NeighbourRelay
from relay_reports import register_report_kinds
from work_relay import is_relay_frame
from pgn_session import atomic_bytes
from loopback_http import LIGHT_DOOR_PUBLIC_ROUTES, _Handler
from gold_plan_approvals import FirstGoldLeaseHandover
from open_ticket_assignments import OpenTicketAssignments
from planned_work_gateway import PlannedWorkGateway


# Work peer discovery runs every two seconds. A host whose port 30330 cannot be reached is asked
# again only after ten minutes; a host that answered with an identity we could not verify (often
# a peer one block behind, or whose gateway is still starting) after ten seconds; a found peer is
# re-checked once a minute or at a new head. Without this, each node knocked on port 30330 of
# every Core neighbour every two seconds, which wastes up to a second per closed port and looks
# like a port scan (hostile-peer audit, M1).
PROBE_RETRY_SECONDS = 600.0
PROBE_UNVERIFIED_SECONDS = 10.0
PROBE_KEEP_SECONDS = 60.0
PROBE_MEMORY = 256


class GoldGateway(PlannedWorkGateway, LightWalletGateway):
    """Serve Gold coordination and wallet routes from one verified branch."""
    advertised_work = None
    work_signer = None
    native_work_peers = None
    application_owned_work = False
    _native_audit_scan_offset = 0
    _native_work_api = None

    def status(self):
        packet = super().status()
        signer = self.work_signer
        if signer is not None and packet["ready"]:
            head = packet["head_hash"]
            anchor, plan = self.gold_plan_at(packet)
            epoch = self.gold_lease_epoch_at(packet)
            identity_scope = anchor["anchor"]
            if epoch is not None:
                identity_scope = epoch.identity
                packet["work_epoch"] = {"identity": epoch.identity, "width": epoch.width, "issuers": list(epoch.issuers)}
                store = self.ticket_assignments.epoch_store(epoch) if self.ticket_assignments is not None else None
                if store is not None:
                    signer = self.ticket_assignments.epoch_signer(epoch)
                    packet["work_issuer"] = signer.script
                packet["work_issuer_ready"] = store is not None
                if self.application_owned_work and store is not None and self.supports_native_work():
                    packet["native_owned_work"] = True
            else:
                packet["work_issuer_ready"] = signer.script in plan.actors
            self_signer = None if self.ticket_assignments is None else self.ticket_assignments.self_signer(self.genesis)
            if epoch is None and self_signer is not None:
                # Issuer-free chain: no issuer list, the node's own Work identity reserves its own tickets.
                # Its light miner asks it alone (owned Work), so it must read "ready" here.
                signer = self_signer
                packet["work_issuer"] = signer.script
                packet["work_issuer_ready"] = getattr(self, "self_reservations", None) is not None
                if packet["work_issuer_ready"] and getattr(self, "light_door", None) is not None:
                    # This node serves Light Miners: it keeps and relays the reservations they sign.
                    packet["light_door"] = True
            if self.advertised_work is not None and packet["work_issuer_ready"]:
                packet["work_identity"] = self.work_identity(head, identity_scope, signer)
        return packet

    def work_mtp(self, expected_head=None):
        observed = self._head()
        tip = observed["head_hash"]
        if not observed["ready"] or (expected_head is not None and tip != expected_head):
            raise HeadChanged("The accepted Work head changed before reading its clock")
        epoch = self.gold_lease_epoch_at(observed)
        active = self.ticket_assignments.active_epoch(self, tip, epoch)
        if active is None:
            raise CoreObservationError("The branch-scoped Work clock is unavailable")
        active.require_head()
        return active.scope.mtp

    def supports_native_work(self):
        if self._native_work_api is None:
            try:
                self._native_work_api = type(self.work_signer.rpc.call("getpgnworkpeers", [])) is list
            except CoreRpcError as error:
                if error.code == -32601:
                    self._native_work_api = False
                return False
            except (OSError, CoreRpcUnavailable):
                return False
        return self._native_work_api

    def work_peers(self):
        head = self._head()
        peers = self.native_work_peers
        current = peers[1] if peers is not None and peers[0] == head["head_hash"] else []
        return {"schema":"PGN_GOLD_WORK_PEERS_V1", **head, "peers":current}

    def reserve_owned_work(self, payload):
        observation = self.planned_work(payload, owned_reservation=True)
        if self.application_owned_work and self.early_audit_challenges is not None:
            epoch = self.gold_lease_epoch_at(observation)
            work = observation["work"]
            pledge = self._offer_owned_audit(epoch, observation["head_hash"], work["request_id"],
                                            payload["actor_script"], work["assigned_ticket"])
            if pledge is not None:
                work["early_audit"] = pledge
        return observation

    def _owned_audit_peers(self, authority, tip, epoch, until, challenger=None):
        rpc, owner = authority.rpc, authority.script
        ids = rpc.call("getpgnworkpeers", [])
        if type(ids) is not list or not ids:
            return
        ids = ids[:32]
        offset = self._native_audit_scan_offset % len(ids)
        self._native_audit_scan_offset = offset + 1
        for peer in ids[offset:] + ids[:offset]:
            remaining = until - monotonic()
            if remaining <= 0:
                return
            if type(peer) is not int or peer < 0:
                continue
            try:
                session = connection_session(rpc, peer)
                if session is None:
                    continue
                identity = verify_work_peer(rpc, peer, self.genesis, tip, epoch, authority.verify, timeout=min(remaining, 0.3))
                if identity == owner or (challenger is not None and identity != challenger):
                    continue
                operators = (authority.operator_id(tip, owner), authority.operator_id(tip, identity))
                if (LateAuditChallenge._distinct_operators(operators) and connection_session(rpc, peer) == session):
                    yield peer, session, identity
            except HeadChanged:
                raise
            except (OSError, ValueError, CoreObservationError, CoreRpcError, CoreRpcUnavailable):
                continue

    def _owned_audit_exchange(self, rpc, peer, session, tip, request, payload, until):
        remaining = until - monotonic()
        if remaining <= 0 or connection_session(rpc, peer) != session:
            raise TimeoutError("The chosen native audit peer is unavailable")
        status, response = call_work_peer(rpc, peer, LATE_AUDIT_ROUTE, payload, timeout=remaining)
        if (status != 200 or response.get("schema") != LATE_AUDIT_SCHEMA or response.get("ready") is not True
                or (response.get("genesis"), response.get("head_hash"), response.get("request")) != (self.genesis, tip, request)
                or connection_session(rpc, peer) != session):
            raise CoreObservationError("The native audit reply differs from its verified Work scope")
        challenge = response.get("challenge")
        if (type(challenge) is not dict or (challenge.get("anchor"), challenge.get("challenger"))
                != (payload["head_hash"], payload["challenger"])):
            raise InvalidScope("The native audit reply differs from its retained challenger")
        return challenge

    def _offer_owned_audit(self, epoch, tip, request, owner, lease):
        assignments = self.ticket_assignments
        authority, store = assignments.epoch_signer(epoch), assignments.epoch_store(epoch)
        if store is None:
            return None
        now = (lambda: self.work_mtp(tip)) if assignments.signed_active_frontier else (lambda: int(assignments.clock()))
        try:
            retained = store.owned_offer(request, lease, now())
            if retained is not None:
                anchor, challenger, seal, pledge = retained
                if tip != anchor:
                    self._late_challenge_at(epoch)._require_ancestor(tip, anchor)
                if seal is not None:
                    return {"anchor": anchor, "challenger": challenger, "seal": seal, "pledge": pledge}
            until = monotonic() + 1.0
            chosen = retained[1] if retained is not None else None
            for peer, session, challenger in self._owned_audit_peers(authority, tip, epoch, until, chosen):
                anchor, bound, seal, pledge = store.bind_owned_offer(request, lease, tip, challenger, now())
                if bound != challenger:
                    continue
                if tip != anchor:
                    self._late_challenge_at(epoch)._require_ancestor(tip, anchor)
                if seal is not None:
                    return {"anchor": anchor, "challenger": bound, "seal": seal, "pledge": pledge}
                offer = {"kind": "offer", "head_hash": anchor, "owner": owner, "challenger": bound, "lease": lease}
                offer["authorization"] = authority.sign(owner, offer_authorization(self.genesis, offer))
                reply = self._owned_audit_exchange(authority.rpc, peer, session, tip, request, offer, until)
                if reply.keys() != {"anchor", "challenger", "seal", "pledge"} or not _hash(reply["seal"]):
                    raise InvalidScope("The native audit pledge has invalid fields")
                _validate_signature(reply["pledge"])
                scope = EarlyAuditScope(self.genesis, anchor, request, owner, bound)
                if not authority.verify(bound, reply["pledge"], scope.pledge(reply["seal"])):
                    raise InvalidScope("The native challenger did not sign the retained pledge")
                self._ready_head(tip, "owned Work audit offer")
                store.retain_owned_offer(request, lease, anchor, bound, reply["seal"], reply["pledge"], now())
                return reply
        except HeadChanged:
            raise
        except (OSError, ValueError, CoreObservationError, CoreRpcError, CoreRpcUnavailable, sqlite3.Error):
            # The signed compute lease remains usable when no independent auditor is reachable.
            return None

    def owned_report_epoch(self, observation, owner, lease):
        if not self.application_owned_work or self.ticket_assignments is None:
            return None
        reference = epoch_lease_reference(lease)
        if reference is None or reference[0] != owner:
            return None
        epoch = self.gold_lease_epoch_at(observation)
        authority = self.ticket_assignments.epoch_signer(epoch)
        if authority is not None and owner == authority.script and reference[1] == epoch.identity:
            return epoch
        return None

    def native_owned_audit_eligibility(self, head, inclusion, actor):
        work, owner = inclusion.get("work"), inclusion["owner"]
        if type(work) is not dict or actor == owner:
            return None
        epoch = self.owned_report_epoch(head, owner, work.get("assigned_ticket"))
        if epoch is None:
            return None
        challenge = self._late_challenge_at(epoch)
        try:
            operators = (challenge._operator_at(head["head_hash"], owner), challenge._operator_at(head["head_hash"], actor, auditing=True))
        except InvalidScope:
            return False
        if not challenge._distinct_operators(operators):
            return False
        return True if actor in epoch.issuers else None

    def native_peer_audit_take(self, payload):
        if not self.application_owned_work or self.compact_audits is None:
            raise InvalidScope("Native owned audits are unavailable")
        return self.compact_audits.take(payload, native_owned_only=True)

    def owned_compact_audit_take(self, payload):
        local = self.compact_audit_take(payload)
        if ("worker" not in payload or local["assignments"] or local["local"] or self.ticket_assignments is None):
            return local
        epoch = self.gold_lease_epoch_at(local)
        authority = self.ticket_assignments.epoch_signer(epoch)
        if authority is None or authority.script != payload["actor"]:
            return local
        tip = local["head_hash"]
        until = monotonic() + 0.65
        try:
            for peer, session, issuer in self._owned_audit_peers(authority, tip, epoch, until):
                result = self._native_audit_call(authority.rpc, peer, session, tip, "/v1/owned-peer-audit-take", payload, until)
                if result is None:
                    continue
                assignments = result.get("assignments")
                if (result.get("worker") != payload["worker"] or result.get("local") != []
                        or type(assignments) is not list or len(assignments) > payload["limit"]):
                    raise CoreObservationError("The audit peer returned a mismatched batch")
                if not assignments:
                    continue
                now = int(time())
                for assignment in assignments:
                    if (type(assignment) is not dict or not _hash(assignment.get("id"))
                            or not _hash(assignment.get("lease")) or assignment.get("auditor") != authority.script
                            or type(assignment.get("expires_at")) is not int
                            or not now < assignment["expires_at"] <= now + AUDIT_LEASE_SECONDS + 5
                            or type(assignment.get("inclusion")) is not dict or assignment["inclusion"].get("owner") != issuer
                            or type(assignment.get("work")) is not dict
                            or epoch_lease_reference(assignment["work"].get("assigned_ticket")) != (issuer, epoch.identity)):
                        raise CoreObservationError("The audit lease differs from its authenticated native issuer")
                self._ready_head(tip, "native audit take")
                self.compact_audits.retain_native_routes(issuer, assignments)
                return result
        except (CoreRpcError, CoreRpcUnavailable, OSError):
            # A network interruption leaves the worker free to compute its own ticket.
            return local
        except (ValueError, sqlite3.Error) as error:
            raise CoreObservationError("The native audit lease could not be retained") from error
        return local

    # Plan 81 phase 7: the light miner's side of the issuer-free audit dialogue (relay_open_audits).
    def open_audit_work(self, payload):
        from relay_open_audits import open_audit_route
        return open_audit_route(self, "work", payload)

    def open_audit_open(self, payload):
        from relay_open_audits import open_audit_route
        return open_audit_route(self, "open", payload)

    def open_audit_answer(self, payload):
        from relay_open_audits import open_audit_route
        return open_audit_route(self, "answer", payload)

    def owned_compact_audit_reply(self, payload):
        if (type(payload) is not dict or not _hash(payload.get("id")) or not _hash(payload.get("lease")) or self.compact_audits is None):
            return self.compact_audit_reply(payload)
        try:
            issuer = self.compact_audits.native_route(payload["id"], payload["lease"])
        except sqlite3.Error as error:
            raise CoreObservationError("The native audit reply route is unavailable") from error
        if issuer is None:
            return self.compact_audit_reply(payload)
        if not _hash(payload.get("head_hash")):
            raise InvalidScope("Expected the exact audit reply head")
        head = self._ready_head(payload["head_hash"], "native audit reply")
        tip = head["head_hash"]
        epoch = self.gold_lease_epoch_at(head)
        authority = self.ticket_assignments.epoch_signer(epoch) if self.ticket_assignments is not None else None
        if authority is None:
            raise CoreObservationError("The native audit reply has no ready local authority")
        until = monotonic() + 1.5
        try:
            for peer, session, _ in self._owned_audit_peers(authority, tip, epoch, until, challenger=issuer):
                result = self._native_audit_call(authority.rpc, peer, session, tip, "/v1/compact-audit-reply", payload, until)
                if result is not None and result.get("id") == payload["id"] and result.get("staged") is True:
                    return result
        except (OSError, ValueError, CoreRpcError, CoreRpcUnavailable) as error:
            raise CoreObservationError("The native audit issuer could not confirm the reply") from error
        raise CoreObservationError("The native audit issuer could not confirm the reply")

    def _native_audit_call(self, rpc, peer, session, tip, route, payload, until):
        remaining = until - monotonic()
        if remaining <= 0 or connection_session(rpc, peer) != session:
            return None
        status, reply = call_work_peer(rpc, peer, route, payload, timeout=remaining)
        if (status == 200 and reply.get("schema") == "PGN_LIGHT_COMPACT_AUDIT_V1"
                and (reply.get("genesis"), reply.get("head_hash"), reply.get("ready")) == (self.genesis, tip, True)
                and connection_session(rpc, peer) == session):
            return reply
        return None

    def acknowledge_owned_report(self, epoch, observation, claim, acknowledgement):
        assignments = self.ticket_assignments
        authority, store = assignments.epoch_signer(epoch), assignments.epoch_store(epoch)
        if store is None:
            raise CoreObservationError("The exact local Work report has no authorized signer")
        tip, lease, request, owner = observation["head_hash"], claim.assigned_ticket, claim.request, claim.owner
        report = claim.identity[::-1].hex()
        now = (lambda: self.work_mtp(tip)) if assignments.signed_active_frontier else (lambda: int(assignments.clock()))
        try:
            retained = store.owned_replica(request, lease, now())
            if retained is None:
                offer = store.owned_offer(request, lease, now())
                if offer is None or offer[2] is None:
                    if acknowledgement is not None:
                        raise InvalidScope("The report acknowledgement has no retained audit pledge")
                    pledge = self._offer_owned_audit(epoch, tip, request, owner, lease)
                    if pledge is None:
                        raise CoreObservationError("The exact local Work report is awaiting an independent audit peer")
                    offer = (pledge["anchor"], pledge["challenger"], pledge["seal"], pledge["pledge"])
            else:
                offer = retained[:4]
            anchor, challenger, seal, pledge = offer
            if tip != anchor:
                self._late_challenge_at(epoch)._require_ancestor(tip, anchor)
            scope = EarlyAuditScope(self.genesis, anchor, request, owner, challenger)
            retained_pledge = {"anchor": anchor, "challenger": challenger, "seal": seal, "pledge": pledge}
            if acknowledgement is None:
                acknowledgement = authority.sign(owner, scope.acknowledgement(seal, report))
            verify_owner = lambda signature, message: authority.verify(owner, signature, message)
            verify_peer = lambda signature, message: authority.verify(challenger, signature, message)
            if not verify_owner(acknowledgement, scope.acknowledgement(seal, report)):
                raise InvalidScope("The report acknowledgement differs from its owned lease")
            if retained is not None:
                if retained[4] != report:
                    raise InvalidScope("This local Work lease already contains a different signed report")
                return {"anchor": anchor, "challenger": challenger, "nonce": retained[5], "report": report}, retained_pledge
            until = monotonic() + 1.5
            packet = {"kind": "ack", "head_hash": anchor, "owner": owner, "challenger": challenger,
                      "lease": lease, "request": request, "count_root": claim.count_root,
                      "scientific_root": claim.scientific_root, "ack": acknowledgement}
            for peer, session, _ in self._owned_audit_peers(authority, tip, epoch, until, challenger):
                reply = self._owned_audit_exchange(authority.rpc, peer, session, tip, request, packet, until)
                if (reply.keys() != {"anchor", "challenger", "nonce", "report", "replication_signature"}
                        or reply["report"] != report or not _hash(reply["nonce"]) or scope.digest("SEAL", reply["nonce"]) != seal):
                    raise InvalidScope("The native challenger returned a different report or audit opening")
                nonce, replica = reply["nonce"], reply["replication_signature"]
                _validate_signature(replica)
                if not verify_peer(replica, scope.replication(seal, report)):
                    raise InvalidScope("The native challenger did not sign the replicated report")
                self._ready_head(tip, "owned Work report replication")
                challenges = self.early_audit_challenges.store
                def verify_binding(db):
                    if store.owned_offer(request, lease, now(), db=db) != offer:
                        raise ValueError("The exact local Work lease changed before acknowledgement")
                def retain_binding(db):
                    store.retain_owned_replica(db, request, lease, now(), offer, report, nonce, replica)
                challenges.retain_pledge(scope, nonce, pledge, verify_peer, bind=verify_binding)
                challenges.retain_replica(scope, nonce, report, acknowledgement, replica, verify_owner, verify_peer, bind=retain_binding)
                return {"anchor": anchor, "challenger": challenger, "nonce": nonce, "report": report}, retained_pledge
        except InvalidScope:
            raise
        except (OSError, ValueError, CoreRpcError, CoreRpcUnavailable, sqlite3.Error) as error:
            raise CoreObservationError("The exact owned Work report replica is temporarily unavailable") from error
        raise CoreObservationError("The accepted native challenger is temporarily unavailable")

    def native_work_identity(self, request_id, session):
        if not _hash(session):
            raise InvalidScope("Work identity requires this peer's native encrypted connection")
        head = self._ready_head(None, "native Work identity")
        epoch = self.gold_lease_epoch_at(head)
        assignments = self.ticket_assignments
        signer = assignments.epoch_signer(epoch) if assignments is not None else None
        if signer is None:
            raise CoreObservationError("This Full Node has no Work issuer for the accepted epoch")
        tip = head["head_hash"]
        message = work_identity_challenge(self.genesis, tip, epoch.identity, signer.script, request_id, session)
        signed = signer.sign(signer.script, message)
        self._ready_head(tip, "native Work identity")
        return {"schema": IDENTITY_SCHEMA, **head, "epoch": epoch.identity, "issuer": signer.script, "signature": signed}

    def native_peer_active_grants(self, payload):
        assignments = self.ticket_assignments
        if assignments is None or not assignments.signed_active_frontier:
            raise CoreObservationError("The signed Work frontier is inactive")
        observed = self._ready_head(None, "native Work occupancy")
        active = assignments.active_epoch(self, observed["head_hash"], self.gold_lease_epoch_at(observed))
        if active is None:
            raise CoreObservationError("The signed Work frontier is inactive")
        if type(payload) is dict and set(payload) == {"scope", "after"}:
            if payload["scope"] != asdict(active.scope):
                raise InvalidScope("The signed Work page belongs to a different head")
            return active.page(payload["after"])
        return active.receive(payload)

    def relay_active_work(self):
        """The signed Work frontier of the accepted head for the neighbour relay, or None."""
        assignments = self.ticket_assignments
        if assignments is None or not assignments.signed_active_frontier:
            return None
        observed = self._ready_head(None, "neighbour relay")
        return assignments.active_epoch(self, observed["head_hash"], self.gold_lease_epoch_at(observed))

    def sync_signed_active_work(self):
        assignments = self.ticket_assignments
        if assignments is None or not assignments.signed_active_frontier:
            return
        observed = self._ready_head(None, "native Work occupancy")
        active = assignments.active_epoch(self, observed["head_hash"], self.gold_lease_epoch_at(observed))
        if active is None:
            return
        prior = getattr(self, "_native_active_cursors", {})
        self._native_active_cursors = {key: value for key, value in prior.items() if key[0] == active.scope}
        for peer in active.authority.rpc.call("getpgnworkpeers", []):
            try:
                active.pull(peer, self._native_active_cursors)
            except (OSError, ValueError, RuntimeError):
                continue

    @lru_cache(maxsize=3)
    def _late_challenge_at(self, epoch):
        assignments = self.ticket_assignments
        challenges = self.early_audit_challenges
        signer = assignments.epoch_signer(epoch) if assignments is not None else None
        if signer is None or challenges is None:
            return None
        broker = EarlyGoldChallengeBroker(challenges.store, signer.script, signer.sign, signer.verify,
            lambda scope, head: signer.authorize(scope, head, assigned=True),)
        if assignments.signed_active_frontier and epoch.end_range_68 is not None:
            return LateAuditChallenge(epoch, signer, broker, clock=self.work_mtp)
        return LateAuditChallenge(epoch, signer, broker)

    def late_audit_challenge(self, payload):
        if (type(payload) is not dict or not _hash(payload.get("head_hash"))
                or not isinstance(payload.get("lease"), str) or not 0 < len(payload["lease"]) <= 3072):
            raise InvalidScope("Expected a scoped late audit challenge")
        try:
            reference = epoch_lease_reference(payload["lease"])
        except ValueError as error:
            raise InvalidScope("The signed Work lease is malformed") from error
        if reference is None:
            raise InvalidScope("Expected an epoch-bound Work lease")
        head = self._head()
        epoch = self.gold_lease_epoch_at(head) if head["ready"] else None
        anchor, tip = payload["head_hash"], head["head_hash"]
        if head["ready"] and anchor != tip and (epoch is None or epoch.identity != reference[1]):
            state = self._call("getpgngoldticketplan", [tip, anchor])
            if type(state) is not dict or state.get("head_hash") != tip or state.get("challenge_anchor") != anchor:
                raise HeadChanged("The signed audit anchor changed")
            try:
                epoch = LeaseEpoch.from_core(state, self.genesis)
            except ValueError as error:
                raise CoreObservationError("Core supplied an invalid historical Work epoch") from error
        challenge = self._late_challenge_at(epoch) if epoch is not None and epoch.identity == reference[1] else None
        if challenge is None:
            raise CoreObservationError("This Full Node cannot challenge leases in an active Work epoch")
        return challenge.late_audit_challenge(payload)

    @lru_cache(maxsize=8)
    def work_identity(self, head, anchor, signer):
        return signed_identity(self.genesis, head, anchor, signer.script, *self.advertised_work, signer.sign)

    def _paced_probe(self, host, key, probe, now=None):
        """The probe result for host, asking the host again only when its last answer is due."""
        now = monotonic() if now is None else now
        probes = self.__dict__.setdefault("_work_probes", {})
        known = probes.get(host)
        if known is not None and now < known[0] and (known[2] is None or known[1] == key):
            return known[2]
        delay = PROBE_KEEP_SECONDS
        try:
            work = probe()
            if work is None:
                delay = PROBE_UNVERIFIED_SECONDS
        except OSError:
            # Refused, unreachable or timed out: nothing listens there. A peer found before may
            # only be busy (a full gateway drops the connection), so it is asked again soon.
            was_peer = known is not None and known[2] is not None
            work, delay = None, PROBE_UNVERIFIED_SECONDS if was_peer else PROBE_RETRY_SECONDS
        except (ValueError, CoreObservationError):
            work, delay = None, PROBE_UNVERIFIED_SECONDS
        if len(probes) >= PROBE_MEMORY and host not in probes:
            for stale in [name for name, entry in probes.items() if entry[0] <= now] or [next(iter(probes))]:
                del probes[stale]
        probes[host] = (now + delay, key, work)
        return work

    def discover_native_work(self):
        signer = self.work_signer
        head = self._head()
        if signer is None or not head["ready"]:
            return
        from gold_chain_rules import rules_for
        if rules_for(self.genesis).self_reservation:
            # Issuer-free chain: a gateway serves only its own miner and Work travels over the Core
            # transport, so a neighbour's port 30330 has nothing to offer.
            self.native_work_peers = head["head_hash"], []
            return
        metadata, plan = self.gold_plan_at(head)
        epoch = self.gold_lease_epoch_at(head)
        scope, actors = (metadata["anchor"], plan.actors) if epoch is None else (epoch.identity, epoch.issuers)
        if not actors:
            # No key may sign a Work identity (an issuer-free chain): no probe can succeed.
            self.native_work_peers = head["head_hash"], []
            return
        peers = signer.rpc.call("getpeerinfo", [])
        hosts = set()
        discovered = []
        for peer in peers:
            if len(hosts) >= 6 or len(discovered) >= 3:
                break
            if peer.get("version", 0) <= 0:
                continue
            host = peer.get("addr", "").rpartition(":")[0].strip("[]")
            if not host or host in hosts:
                continue
            hosts.add(host)
            work = self._paced_probe(host, (head["head_hash"], scope, tuple(actors)), lambda: probe_native_work_peer(
                host, DEFAULT_WORK_PORT, genesis=self.genesis, head=head["head_hash"], anchor=scope,
                actors=actors, verify=signer.verify))
            if work is not None:
                (origin, pin), pem = work
                discovered.append(dict(origin=origin, pin=pin, certificate=pem))
        self.native_work_peers = head["head_hash"], discovered

    def social(self, payload):
        if (type(payload) is not dict or set(payload) != {"head_hash", "method", "args"} or
                not _hash(payload["head_hash"]) or type(payload["method"]) is not str or type(payload["args"]) is not list):
            raise InvalidScope("Expected a bounded Gold Social request")
        method, args = payload["method"], payload["args"]
        allowed = False
        if method == "submitsocialevent":
            allowed = (len(args) == 2 and type(args[0]) is str and 64 <= len(args[0].encode("utf-8", "surrogatepass")) <= 24576 and
                       type(args[1]) is str and 1 <= len(args[1]) <= 512)
        elif method == "getsocialevents":
            allowed = (len(args) == 3 and (args[0] == "" or _hash(args[0])) and
                       _uint(args[1], 1 << 53) and _uint(args[2], 51) and args[2] > 0)
        elif method == "getsocialpeers":
            allowed = not args
        elif method == "getsocialdisplaylinks":
            if (len(args) in (1, 2) and type(args[0]) is list and 0 < len(args[0]) <= 100):
                if len(args) == 1:
                    allowed = all(type(script) is str and len(script) == 44 and script.startswith("0014") and
                                  all(ch in "0123456789abcdef" for ch in script) for script in args[0])
                else:
                    allowed = (args[1] == payload["head_hash"] and all(_hash(op) for op in args[0]) and len(set(args[0])) == len(args[0]))
        elif method == "getblockhash":
            allowed = len(args) == 1 and _uint(args[0], 1 << 31)
        elif method == "getpgnparticipants":
            allowed = (len(args) == 3 and _uint(args[0], 1) and _uint(args[1], 2) and args[0:2] == [0, 1] and type(args[2]) is str and
                       re.fullmatch(r"[A-Za-z0-9]{8,90}", args[2]) is not None)
        elif method == "getpgnprofilebinding":
            allowed = len(args) == 1 and _hash(args[0])
        elif method == "submitsocialdisplaylink":
            allowed = (1 <= len(args) <= 2 and type(args[0]) is str and 64 <= len(args[0].encode("utf-8", "surrogatepass")) <= 24576)
            if allowed and len(args) == 2:
                opening = args[1]
                allowed = (type(opening) is dict and set(opening) == {"name_b64", "salt"} and type(opening["name_b64"]) is str and
                           re.fullmatch(r"[A-Za-z0-9+/]{1,384}={0,2}", opening["name_b64"]) is not None and _hash(opening["salt"]))
        elif method == "getpgnprofileleaderboard":
            allowed = (2 <= len(args) <= 6 and _uint(args[0], 1 << 53) and _uint(args[1], 101) and args[1] > 0 and
                       (len(args) < 3 or args[2] is None or _hash(args[2])) and
                       (len(args) < 4 or type(args[3]) is str and len(args[3]) <= 16) and
                       (len(args) < 5 or args[4] is None or _uint(args[4], 1 << 53)) and (len(args) < 6 or _hash(args[5])) and
                       (args[0] == 0 or len(args) == 6 and _hash(args[2])))
        elif method == "getpgnleaderboard":
            allowed = (2 <= len(args) <= 5 and _uint(args[0], 1 << 53) and _uint(args[1], 101) and args[1] > 0 and
                       (len(args) < 3 or args[2] is None or _hash(args[2])) and
                       (len(args) < 4 or type(args[3]) is str and len(args[3]) <= 16) and (len(args) < 5 or _uint(args[4], 1 << 53)))
        if not allowed:
            raise InvalidScope("Unsupported Gold Social operation or arguments")
        head = self._ready_head(payload["head_hash"], "Gold Social")
        try:
            result = self._call(method, args)
        except CoreObservationError as error:
            # An older Core without the profile leaderboard: answer "unsupported here" (invalid_scope), the
            # documented signal on which Horizon falls back to the plain leaderboard, not "Core unavailable".
            if method == "getpgnprofileleaderboard" and str(error) == f"Core read {method} is unavailable":
                raise InvalidScope("Gold profile leaderboard is unavailable on this peer") from None
            raise
        matching = (_hash(result) if method == "getblockhash" else type(result) is dict and result.get("genesis") == self.genesis)
        if matching and method == "getpgnparticipants":
            matching = result.get("bestblockhash") == head["head_hash"]
        if matching and method == "getpgnprofilebinding":
            matching = (result.get("operator_id") == args[0] and result.get("bestblockhash") == head["head_hash"])
        if matching and method == "getpgnprofileleaderboard":
            anchor = args[2] if len(args) >= 3 and args[2] else head["head_hash"]
            matching = (result.get("bestblockhash") == anchor and _hash(result.get("profile_revision")))
        _wire(matching, "native Gold Social response")
        self._ready_head(head["head_hash"], "Gold Social")
        return {"schema": "PGN_LIGHT_SOCIAL_V1", **head, "result": result}

def _public_dns_authority(authority):
    host, separator, service_port = authority.partition(":")
    labels = host.split(".")
    return (separator == ":" and len(host) <= 253 and len(labels) >= 2
            and all(re.fullmatch(r"[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?", label) for label in labels)
            and re.fullmatch(r"[1-9][0-9]{0,4}", service_port) is not None and int(service_port) <= 65535)


class _PooledTlsServer(HTTPServer):
    """A TLS listener with a bounded pool: a request beyond its slots is closed at once, never queued."""
    request_queue_size = 128

    def _pool(self, workers, name):
        self.slots = BoundedSemaphore(workers * 2)
        self.executor = ThreadPoolExecutor(max_workers=workers, thread_name_prefix=name)

    def process_request(self, request, address):
        if not self.slots.acquire(blocking=False):
            self.shutdown_request(request)
            return
        try:
            self.executor.submit(self._handle, request, address)
        except RuntimeError:
            self.shutdown_request(request)
            self.slots.release()

    def _handle(self, request, address):
        try:
            request.settimeout(2.0)
            request = self.tls.wrap_socket(request, server_side=True)
            self.finish_request(request, address)
        except OSError:
            pass
        finally:
            self.shutdown_request(request)
            self.slots.release()

    def server_close(self):
        super().server_close()
        if hasattr(self, "executor"):
            self.executor.shutdown()


def _background_warning(log):
    """One writer per warning source, shared across restarts. Never queue behind a blocked log."""
    lock = Lock()
    pending = None

    def warn(*args):
        nonlocal pending
        with lock:
            if pending is not None and pending.is_alive():
                return False
            pending = Thread(target=log, args=args, name="gold-gateway-warning", daemon=True)
            try:
                pending.start()
            except RuntimeError:
                pending = None
                return False
            return True

    return warn


# The log (including logger lookup) is best effort. Only the warning runs in
# a daemon: shutdown must still join any audit transaction before returning.
@_background_warning
def _warn_audit(message):
    logging.getLogger(__name__).warning("Audit deadline maintenance will retry: %s", message)


@_background_warning
def _warn_key(*args):
    logging.warning(*args)


class GoldGatewayServer(_PooledTlsServer):
    audit_deadline_poll_seconds = 1.0
    neighbour_relay = False  # plan 81: tickets also travel neighbour to neighbour (--neighbour-relay, off for now)
    relay = None

    def __init__(self, gateway, tls, port, workers, *, public_authority=None, peer_listener=False):
        if peer_listener and public_authority is None:
            raise ValueError("A peer Work listener requires its advertised TLS authority")
        if public_authority is not None and not _public_dns_authority(public_authority):
            raise ValueError("Expected a canonical public Gold DNS name and port")
        self.gateway = gateway
        self.tls = tls
        super().__init__(("0.0.0.0" if peer_listener else "127.0.0.1", port), _Handler)
        self.accepted_hosts = {f"127.0.0.1:{self.server_port}"}
        if public_authority is not None:
            self.accepted_hosts.add(public_authority)
        self._pool(workers, "gold-gateway")

    def serve_forever(self, poll_interval=0.5):
        if self.gateway.ticket_assignments is None:
            return super().serve_forever(poll_interval)
        stop = Event()
        maintenance = Thread(target=self._maintain_audit_deadlines, args=(stop,),
                             name="gold-audit-deadlines", daemon=True)
        maintenance.start()
        discovery = None
        native_work = None
        router = None
        if self.gateway.work_signer is not None:
            if self.neighbour_relay:
                # One reader per direction: the router takes every reply, _poll_native_work every offer.
                rpc = self.gateway.work_signer.rpc
                router = ReplyRouter(rpc)
                router.start()
                self.relay = NeighbourRelay(rpc, router, self.gateway.relay_active_work)
                register_report_kinds(self.relay, self.gateway)  # reports and audit offers (relay_reports)
            from audit_payments import AuditPayments
            payments = AuditPayments(self.gateway)
            self.gateway.audit_payment_votes = payments.exchange
            if self.relay is not None:  # plan 81: Gold candidates, receipts and votes travel too
                from relay_gold import add_gold_kinds
                add_gold_kinds(self.relay, self.gateway, payments)
            # Plan 81 step 3: on an issuer-free chain this node reserves its own tickets and
            # relays every live reservation; on every other genesis nothing is registered.
            from relay_self_reservations import add_self_reservation_kind
            add_self_reservation_kind(self.relay, self.gateway)
            # Phase 6: the open audit dialogue (opening, answers, receipt) travels the same relay.
            from relay_open_audits import add_open_audit_kinds
            add_open_audit_kinds(self.relay, self.gateway)
            # The first offer can finish before the next instruction. An unknown
            # kind is cached as stale, preventing a later reannouncement.
            if self.relay is not None:
                self.relay.start()
            discovery = Thread(target=self._discover_work_peers, args=(stop,), name="gold-work-peers", daemon=True)
            discovery.start()
            native_work = Thread(target=self._poll_native_work, args=(stop,), name="gold-native-work", daemon=True)
            native_work.start()
            Thread(target=payments.run, args=(stop,), name="gold-audit-payments", daemon=True).start()
        try:
            super().serve_forever(poll_interval)
        finally:
            stop.set()
            maintenance.join()
            if discovery is not None:
                discovery.join(timeout=3)
            if native_work is not None:
                native_work.join(timeout=3)
            if getattr(self.gateway, "open_audits", None) is not None:
                self.gateway.open_audits.stop()
            if self.relay is not None:
                self.relay.stop()
                self.relay = None
            if router is not None:
                router.stop()

    def _poll_native_work(self, stop):
        rpc = self.gateway.work_signer.rpc
        while not stop.is_set():
            started = monotonic()
            try:
                frame = rpc.call("pgnworkpoll", [False, 250])
            except CoreRpcError as error:
                if error.code == -32601:
                    return
                stop.wait(.25)
                continue
            except (OSError, RuntimeError, ValueError):
                stop.wait(.25)
                continue
            if type(frame) is not dict or set(frame) != {"peer", "id", "payload"}:
                # Disabled or older Core builds can return an empty poll immediately.
                stop.wait(max(0, .25 - (monotonic() - started)))
                continue
            peer, identity, payload = frame["peer"], frame["id"], frame["payload"]
            if (type(peer) is not int or peer < 0 or type(identity) is not str
                    or REQUEST_ID.fullmatch(identity) is None or type(payload) is not str):
                continue
            relay = self.relay
            if relay is not None and is_relay_frame(payload):
                # An ack or an in-memory read: answered here, at once, without a gateway slot.
                try:
                    answer = relay.offer(peer, identity, payload).encode("ascii")
                except Exception:
                    logging.getLogger(__name__).exception("Neighbour relay offer failed")
                    answer = work_rejected(identity)
                self._send_native_work(rpc, peer, identity, answer)
                continue
            if not self.slots.acquire(blocking=False):
                self._send_native_work(rpc, peer, identity, work_overloaded(identity))
                continue
            try:
                self.executor.submit(self._serve_native_work, rpc, peer, identity, payload)
            except RuntimeError:
                self.slots.release()
                return

    def _serve_native_work(self, rpc, peer, identity, payload):
        # Every offer gets an answer: Core keeps an unanswered one in an exchange slot for 15 s,
        # and a peer could fill all of them with malformed offers.
        try:
            try:
                response = dispatch_work_frame(self.gateway, payload.encode("utf-8"), identity,
                                               session_lookup=lambda: connection_session(rpc, peer))
            except Exception:
                logging.getLogger(__name__).exception("Work offer from peer %s failed", peer)
                response = None
            self._send_native_work(rpc, peer, identity, response if response is not None else work_rejected(identity))
        finally:
            self.slots.release()

    @staticmethod
    def _send_native_work(rpc, peer, identity, response):
        try:
            rpc.call("pgnworksend", [peer, identity, True, response.decode("ascii")])
        except (OSError, RuntimeError):
            # A disconnected peer retries using the original signed request.
            return

    def _discover_work_peers(self, stop):
        # Discovery reads replies from any node that reaches the Core, so one round may fail in a way
        # nobody foresaw. That round is lost and logged; the thread, and the signed work sync it carries,
        # must keep running until the gateway stops.
        logger = logging.getLogger(__name__)
        while not stop.is_set():
            try:
                self.gateway.discover_native_work()
            except (OSError, ValueError, RuntimeError):
                self.gateway.native_work_peers = None
            except Exception:
                logger.exception("Work peer discovery round failed")
                self.gateway.native_work_peers = None
            try:
                self.gateway.sync_signed_active_work()
            except (OSError, ValueError, RuntimeError):
                pass
            except Exception:
                logger.exception("Signed active work sync round failed")
            stop.wait(2.0)

    def _maintain_audit_deadlines(self, stop):
        last_error = None
        while not stop.wait(self.audit_deadline_poll_seconds):
            try:
                self.gateway.expire_due_reports()
            except CoreObservationError as error:
                message = str(error)
                if message != last_error and _warn_audit(message):
                    last_error = message
            else:
                last_error = None

class LightDoorServer(_PooledTlsServer):
    """The public listener of a full node that serves Light Miners (--light-door-port).

    It stays on 127.0.0.1: the public relay in front of it only passes bytes on. What makes it public is
    here, in the gateway itself, not in the relay's configuration:
      - its own short route table (loopback_http.LIGHT_DOOR_PUBLIC_ROUTES), body sizes bounded per route;
      - nobody is "the local miner" on it, although every request arrives from 127.0.0.1;
      - its own request slots, so strangers can never take those of the node's own miner and of its
        Work peers, which stay on the main listener (audit I4).
    """
    public_door = True
    public_routes = LIGHT_DOOR_PUBLIC_ROUTES

    def __init__(self, gateway, tls, port, workers=8, *, public_authority=None):
        if public_authority is not None and not _public_dns_authority(public_authority):
            raise ValueError("Expected a canonical public door DNS name and port")
        self.gateway, self.tls = gateway, tls
        super().__init__(("127.0.0.1", port), _Handler)
        self.accepted_hosts = {f"127.0.0.1:{self.server_port}"}
        if public_authority is not None:
            self.accepted_hosts.add(public_authority)
        self._pool(workers, "light-door")


LOCAL_CERTIFICATE_DAYS = 825
LOCAL_CERTIFICATE_RENEWAL_DAYS = 60


def _local_certificate(key, now):
    """The application's own loopback certificate: self-signed, 127.0.0.1 only, valid 825 days."""
    from cryptography import x509
    from cryptography.hazmat.primitives import hashes, serialization
    from cryptography.x509.oid import NameOID

    subject = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, "PGN Horizon Work")])
    certificate_ips = [x509.IPAddress(ip_address("127.0.0.1"))]
    certificate = (x509.CertificateBuilder().subject_name(subject).issuer_name(subject)
                   .public_key(key.public_key()).serial_number(x509.random_serial_number())
                   .not_valid_before(now - timedelta(minutes=5))
                   .not_valid_after(now + timedelta(days=LOCAL_CERTIFICATE_DAYS))
                   .add_extension(x509.SubjectAlternativeName(certificate_ips), False)
                   .sign(key, hashes.SHA256()))
    return certificate.public_bytes(serialization.Encoding.PEM)


def renew_owned_certificate(config, now=None):
    """Renew the application's loopback certificate before it expires; return True when renewed.

    The certificate was written once, at the first start, for 825 days, and never again: past that
    date the app refuses its own gateway and the Light Miner can no longer reach its node. The same
    key signs the new certificate, so the key pin that miners and the app hold does not change.
    Only the app's own local profile is touched, never a configured or public certificate.
    """
    from cryptography import x509
    from cryptography.hazmat.primitives import serialization

    if not (config.owned and config.tls_cert == config.state_root / "gateway-cert.pem"
            and config.tls_key == config.state_root / "gateway-key.pem"
            and config.tls_cert.is_file() and config.tls_key.is_file()):
        return False
    if any(path.is_symlink() for path in (config.tls_cert, config.tls_key)):
        raise ValueError("The local Work identity must stay in the application data directory")
    now = now or datetime.now(timezone.utc)
    current = x509.load_pem_x509_certificate(config.tls_cert.read_bytes())
    expiry = getattr(current, "not_valid_after_utc", None) or current.not_valid_after.replace(tzinfo=timezone.utc)
    if expiry - now > timedelta(days=LOCAL_CERTIFICATE_RENEWAL_DAYS):
        return False
    key = serialization.load_pem_private_key(config.tls_key.read_bytes(), password=None)
    if key.public_key().public_bytes(serialization.Encoding.DER, serialization.PublicFormat.SubjectPublicKeyInfo) != \
            current.public_key().public_bytes(serialization.Encoding.DER, serialization.PublicFormat.SubjectPublicKeyInfo):
        raise ValueError("The local Work certificate does not match its key")
    atomic_bytes(config.tls_cert, _local_certificate(key, now), replace=True)
    return True


def provision_owned_work(config, rpc):
    """Keep the Work identity alongside the native wallet owned by this application."""
    from cryptography.hazmat.primitives import serialization
    from cryptography.hazmat.primitives.asymmetric import ec

    directory = config.state_root
    profile = directory / "serve.json"
    if any(path.is_symlink() for path in (profile, config.tls_cert, config.tls_key)):
        raise ValueError("The local Work identity must stay in the application data directory")
    if profile.exists():
        raise ValueError("Refusing to replace an existing Work identity")
    if config.tls_key.exists():
        key = serialization.load_pem_private_key(config.tls_key.read_bytes(), password=None)
    else:
        key = ec.generate_private_key(ec.SECP256R1())
        private_pem = key.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8,
                                        serialization.NoEncryption())
        atomic_bytes(config.tls_key, private_pem, replace=False)
    if not config.tls_cert.exists():
        atomic_bytes(config.tls_cert, _local_certificate(key, datetime.now(timezone.utc)), replace=False)
    wallet_name = "horizon-work"
    if wallet_name not in rpc.call("listwallets"):
        available = {entry["name"] for entry in rpc.call("listwalletdir")["wallets"]}
        rpc.call("loadwallet" if wallet_name in available else "createwallet", [wallet_name])
    wallet = CoreRpc(config.rpc_port, config.cookie, config.genesis, wallet_name)
    address = wallet.call("getnewaddress", ["Work identity", "bech32"], wallet=True)
    document = {"schema":"PGN_HORIZON_GOLD_GATEWAY_V1", "genesis":config.genesis, "port":config.port,
                "local_work":True, "gold_plan_renewal":True, "gold_rosettes":True,
                "early_audit":{"wallet":wallet_name, "address":address}}
    atomic_bytes(profile, json.dumps(document, separators=(",", ":")).encode() + b"\n", replace=False)
    return wallet_name, address


def issuer_free_work_profile(config):
    """On an issuer-free chain, the app's own Work profile signs its own tickets.

    The app never passes --common-owned-work: it provisions its Work identity and stops there.
    On an issuer chain that is right, the issuers sign. On an issuer-free chain no one else can
    sign, so without this the node has no self signer and no ticket at all. Turn the common
    Work window on for the application-owned profile, exactly as the benches run it. A gateway
    that is not the app's own, or has no Work identity, is left as it was.
    """
    from gold_chain_rules import rules_for
    if (rules_for(config.genesis).self_reservation and config.owned
            and (config.early_audit_wallet or config.provision_owned_work)):
        config.common_owned_work = True
    return config


def protected_key_to_await(config):
    """The Light Miner's protected key that this gateway must wait for, or None.

    On an issuer-free chain a node reserves tickets only for its own identity, and the app makes
    that identity the Light Miner's protected key (--protected-work-state). The gateway opens that
    key once, at start. On a fresh Horizon the key is created later, from the Wallet tab: until then
    the node would sign for its internal wallet, and its own miner would never get a ticket. The
    caller restarts once the key exists; the app starts its gateway again by itself.

    Call it BEFORE trying to open the key: a key created while the gateway starts would otherwise
    be seen as present by this check but missed by the opening, and nothing would restart.
    """
    from gold_chain_rules import rules_for
    from light_wallet_worker import protected_key_path
    if not (config.owned and config.protected_work_state is not None and rules_for(config.genesis).self_reservation):
        return None
    vault = protected_key_path(config.protected_work_state)
    return None if vault.is_file() else vault


def restart_when_present(path, restart, stop, interval=5.0):
    """Call restart() once path exists (at most once), checking now and then every interval; return when stop is set.

    Retry a failed check even while its diagnostic is waiting for the log.
    """
    while True:
        try:
            present = path.is_file()
        except OSError as error:
            present = False
            _warn_key("The Light Miner's protected key cannot be checked: %s", str(error))
        if present:
            _warn_key("The Light Miner's protected key now exists: restarting to sign this node's tickets")
            restart()
            return
        if stop.wait(interval):
            return


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--genesis", required=True)
    parser.add_argument("--rpc-port", type=int, required=True)
    parser.add_argument("--cookie", type=Path, required=True)
    parser.add_argument("--state-root", type=Path, required=True)
    parser.add_argument("--tls-cert", type=Path, required=True)
    parser.add_argument("--tls-key", type=Path, required=True)
    parser.add_argument("--port", type=int, required=True)
    parser.add_argument("--public-authority")
    parser.add_argument("--workers", type=int, default=16)
    parser.add_argument("--owned", action="store_true")
    parser.add_argument("--owned-ready-marker", action="store_true",
                        help="Signal to the app when the Work listener is bound")
    parser.add_argument("--provision-owned-work", action="store_true")
    parser.add_argument("--protected-work-state", type=Path)
    parser.add_argument("--common-owned-work", action="store_true",
                        help="Use the accepted Core V4 window for this application-owned Work profile")
    parser.add_argument("--gold-plan-renewal", action="store_true")
    parser.add_argument("--gold-rosettes", action="store_true")
    parser.add_argument("--peer-listener", action="store_true")
    parser.add_argument("--neighbour-relay", action="store_true",
                        help="Also relay signed tickets to direct Core neighbours, beside the gateway path")
    parser.add_argument("--gold-publication-quotes", action="store_true",
                        help="Request candidate block targets from a compatible native Core")
    parser.add_argument("--early-audit-wallet")
    parser.add_argument("--early-audit-address")
    parser.add_argument("--early-audit-peer", metavar=("ORIGIN", "TLS_PIN"), nargs=2, action="append", default=[])
    parser.add_argument("--light-door", action="store_true",
                        help="Serve Light Miners on an issuer-free chain: keep and relay the reservations "
                             "they sign. Off unless given")
    parser.add_argument("--light-door-port", type=int,
                        help="Local port of the door's public listener (short route table, its own slots); "
                             "the public relay forwards to it")
    parser.add_argument("--light-door-authority",
                        help="Public DNS name and port Light Miners use to reach the door (their Host header)")
    parser.add_argument("--light-door-strangers", type=int,
                        help="Live reservations this door keeps for owners without proven work")
    config = issuer_free_work_profile(parser.parse_args(argv))
    if not config.light_door and (config.light_door_port is not None or config.light_door_authority
                                  or config.light_door_strangers is not None):
        parser.error("The door settings require --light-door")
    if config.light_door:
        from gold_chain_rules import rules_for
        from relay_self_reservations import DOOR_STRANGERS, LightDoor
        if not rules_for(config.genesis).self_reservation:
            parser.error("Only a full node of an issuer-free chain serves Light Miners")
        if config.light_door_port is not None and (not 0 < config.light_door_port < 65536
                                                   or config.light_door_port == config.port):
            parser.error("The door needs its own local port")
        if config.light_door_authority and config.light_door_port is None:
            parser.error("A public door name requires --light-door-port")
        try:
            light_door = LightDoor(DOOR_STRANGERS if config.light_door_strangers is None
                                   else config.light_door_strangers)
        except ValueError as error:
            parser.error(str(error))
    else:
        light_door = None
    if not 0 <= config.port < 65536 or not 1 <= config.workers <= 64:
        parser.error("Invalid local gateway port or worker count")
    if config.owned_ready_marker and not config.owned:
        parser.error("Work readiness signaling requires an application-owned listener")
    if bool(config.early_audit_wallet) != bool(config.early_audit_address):
        parser.error("Configure the dedicated audit wallet and its PGN address together")
    if len(config.early_audit_peer) > 3 or (config.early_audit_peer and not config.early_audit_wallet):
        parser.error("Configure at most three pinned replicas with an early audit authority")
    if config.protected_work_state is not None and (not config.owned or not config.protected_work_state.is_absolute()):
        parser.error("Protected Work signing belongs to the application's local profile")
    if config.common_owned_work and (not config.owned or not (config.early_audit_wallet or config.provision_owned_work)):
        parser.error("A common Work window requires an application-owned wallet identity")
    rpc = CoreRpc(config.rpc_port, config.cookie, config.genesis, "", exact_amounts=True)
    config.state_root.mkdir(parents=True, exist_ok=True)
    configured_authority = config.early_audit_wallet is not None
    if config.provision_owned_work:
        if (not config.owned or config.early_audit_wallet or config.peer_listener or config.public_authority or config.port == 0
                or config.tls_cert != config.state_root / "gateway-cert.pem"
                or config.tls_key != config.state_root / "gateway-key.pem"):
            parser.error("Automatic provisioning is limited to the application's local Work profile")
        rpc.verify()
        config.early_audit_wallet, config.early_audit_address = provision_owned_work(config, rpc)
        config.gold_plan_renewal = config.gold_rosettes = True
    if config.owned and sys.platform == "win32" and config.peer_listener:
        # An older profile can still contain the former automatic peer flag.
        # It must not expose the versioned worker on the network after an update.
        config.peer_listener = False
        config.public_authority = None
    if renew_owned_certificate(config):
        logging.info("Local Work certificate renewed for %d days (same key)", LOCAL_CERTIFICATE_DAYS)
    tls = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    tls.minimum_version = ssl.TLSVersion.TLSv1_2
    tls.load_cert_chain(config.tls_cert, config.tls_key)
    if config.gold_plan_renewal:
        help_text = rpc.call("help", ["getpgnscientifictemplate"])
        if (not isinstance(help_text, str) or "successor_plan" not in help_text
                or "successor_approvals" not in help_text):
            parser.error("The selected Core does not support renewed Gold templates")
    if config.gold_rosettes:
        help_text = rpc.call("help", ["getpgnscientifictemplate"])
        if not isinstance(help_text, str) or "gold_rosettes" not in help_text:
            parser.error("The selected Core does not support rosette settlement")
    database = config.state_root / "publications.sqlite"
    early = authority = epoch_authority = ticket_assignments = open_audit_options = None
    awaited = protected_key_to_await(config)  # before the opening below (see protected_key_to_await)
    if awaited is not None:
        # Every node shows the network's tickets, mining or not: create now the key the Light Miner
        # would create at its first start, so a fresh install never waits for it.
        try:
            Wallet(config.protected_work_state, Path(sys.executable).absolute().parent.parent,
                   config.genesis).identity(create=True)
            awaited = None
        except WalletError:
            logging.warning("The Light Miner's protected key could not be created: waiting for it")
    if config.early_audit_wallet:
        help_text = rpc.call("help", ["getpgnscientifictemplate"])
        if not isinstance(help_text, str) or "early_gold_audits" not in help_text:
            parser.error("The selected Core does not support early audit receipts")
        if (config.owned and not config.provision_owned_work
                and config.early_audit_wallet not in rpc.call("listwallets")):
            rpc.call("loadwallet", [config.early_audit_wallet])
        wallet = CoreRpc(config.rpc_port, config.cookie, config.genesis, config.early_audit_wallet)
        authority = CoreEarlyAuditIssuer(rpc, wallet, config.genesis, config.early_audit_address)
        if config.protected_work_state is not None:
            protected = Wallet(config.protected_work_state, Path(sys.executable).absolute().parent.parent, config.genesis)
            if protected.vault.is_file() and not protected.vault.is_symlink():
                try:
                    epoch_authority = CoreEarlyAuditIssuer(rpc, protected, config.genesis)
                except (WalletError, CoreObservationError):
                    logging.warning("The protected Work identity could not be opened: this node will sign for its "
                                    "internal wallet, and its Light Miner gets no ticket until the next restart")
        work_help = rpc.call("help", ["pgnpreviewticketlane"])
        if isinstance(work_help,str) and "assigned_ticket" in work_help:
            branch_availability = re.search(r"\bbranch_availability\b", work_help) is not None
            if config.common_owned_work and not branch_availability:
                parser.error("The managed Core does not provide branch-scoped Work reservations")
            if config.common_owned_work and epoch_authority is None:
                # The existing wallet signs only for its own script. The store
                # validates that script against the Core's accepted epoch.
                epoch_authority = authority
            fallback = authority if config.common_owned_work and configured_authority else None
            ticket_assignments = OpenTicketAssignments(database,authority,epoch_issuer=epoch_authority,
                                                         epoch_fallback_issuer=fallback,
                                                         branch_availability=branch_availability,
                                                         signed_active_frontier=config.common_owned_work)
            authority.assigned_owner = ticket_assignments.assigned_owner
        replication = {}
        if config.early_audit_peer:
            primary, *fallbacks = config.early_audit_peer
            peer = LightWorkClient(primary[0], config.genesis, primary[1], fallbacks=fallbacks, timeout=1.5)

            def mirror(scope, nonce, *, deadline=None, **data):
                try:
                    try:
                        peer.mirror_early_audit(scope, nonce, deadline=deadline, **data)
                    except WorkConnectionError as error:
                        # An older peer refuses the ticket's hour field: it then keeps its own estimate.
                        if deadline is None or (error.observation or {}).get("http_status") != 400:
                            raise
                        peer.mirror_early_audit(scope, nonce, **data)
                except WorkConnectionError as error:
                    raise CoreObservationError("Early audit replica is temporarily unavailable") from error

            def mirror_receipt(head_hash, proof):
                try:
                    peer.mirror_early_receipt(head_hash, proof)
                except WorkConnectionError as error:
                    raise CoreObservationError("Verified audit replica is temporarily unavailable") from error

            replication = {
                "mirror_pledge": lambda scope, nonce, pledge, **assignment: mirror(
                    scope, nonce, pledge=pledge, **assignment),
                "mirror_report": lambda scope, identity, nonce, signature, proof, deadline=None: mirror(
                    scope, nonce, report=identity, owner_signature=signature, attestation=proof, deadline=deadline),
                "mirror_receipt": mirror_receipt,
            }
        def sign_for_scope(actor, challenge):
            signer = epoch_authority if epoch_authority is not None and actor == epoch_authority.script else authority
            return signer.sign(actor, challenge)

        early = EarlyGoldChallengeBroker(ChallengeStore(database), authority.script, sign_for_scope,
                                         authority.verify, authority.authorize, **replication)
        from gold_chain_rules import rules_for
        if rules_for(config.genesis).open_audits:
            # Plan 81 phase 7: an issuer-free chain needs no setting. The challenger key is an address of
            # this same wallet under a fixed label (created once, found again at each start), the drawn
            # identity is the one the light miner mines with, and the light miner answers over HTTP.
            from relay_open_audits import production_open_audit_options
            try:
                open_audit_options = production_open_audit_options(
                    wallet, (epoch_authority if epoch_authority is not None else authority).script)
            except (CoreRpcError, CoreObservationError, OSError, RuntimeError, ValueError):
                logging.warning("The open audit challenger key is unavailable: this node will not open audits")
                open_audit_options = dict(identity=(epoch_authority if epoch_authority is not None
                                                    else authority).script, handoff=True)
    gateway = GoldGateway(rpc, config.genesis, report_database=database, archive_free_gold=True,
                          plan_renewal=config.gold_plan_renewal, rosettes=config.gold_rosettes,
                          early_audit_challenges=early, plan_signer=authority, ticket_assignments=ticket_assignments,
                          publication_quotes=config.gold_publication_quotes)
    gateway.work_signer = authority
    if light_door is not None:
        if ticket_assignments is None or ticket_assignments.self_signer(config.genesis) is None:
            parser.error("A door needs this node's own Work identity")
        gateway.light_door = light_door
    if open_audit_options is not None:
        gateway.open_audit_options = open_audit_options
    gateway.application_owned_work = config.owned
    if config.common_owned_work and ticket_assignments is not None:
        # Core refuses native reservations while the node is in initial download,
        # including at genesis. Report the same readiness to the worker.
        gateway.genesis_work = False
        ticket_assignments.accepted_work_time = gateway.work_mtp
    if config.owned and config.state_root.is_absolute():
        gateway.gold_settlement.lease_handover = FirstGoldLeaseHandover(
            gateway, config.state_root / "first-gold-lease-handover-v3.json")
    if config.peer_listener and config.public_authority:
        certificate = ssl.PEM_cert_to_DER_cert(config.tls_cert.read_text(encoding="ascii"))
        gateway.advertised_work = "https://" + config.public_authority, certificate_key_pin(certificate)
    with GoldGatewayServer(gateway, tls, config.port, config.workers,
                           public_authority=config.public_authority, peer_listener=config.peer_listener) as server:
        # An issuer-free chain has no issuer to carry tickets and audits: its reservations and its open audit
        # dialogue travel only neighbour to neighbour. The app never passes --neighbour-relay, so it is on here.
        from gold_chain_rules import rules_for
        server.neighbour_relay = config.neighbour_relay or rules_for(config.genesis).self_reservation
        if config.owned:
            def until_owner_closes():
                if sys.stdin.buffer.readline(32) in (b"", b"stop\n"):
                    server.shutdown()

            Thread(target=until_owner_closes, daemon=True).start()
        served = Event()
        if awaited is not None:
            Thread(target=restart_when_present, args=(awaited, server.shutdown, served),
                   name="protected-key-watch", daemon=True).start()
        door = None
        if light_door is not None and config.light_door_port is not None:
            door = LightDoorServer(gateway, tls, config.light_door_port,
                                   public_authority=config.light_door_authority)
            Thread(target=door.serve_forever, kwargs={"poll_interval": .2}, name="light-door", daemon=True).start()
        if config.owned_ready_marker:
            print("PGN_OWNED_WORK_READY_V1", flush=True)
        try:
            server.serve_forever(poll_interval=.2)
        except KeyboardInterrupt:
            pass
        finally:
            served.set()
            if door is not None:
                door.shutdown()
                door.server_close()
    return 0
