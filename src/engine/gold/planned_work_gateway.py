"""Private gateway for a native, previously retained Gold ticket plan."""

from base64 import b64decode
from contextlib import closing
from functools import lru_cache
from hashlib import sha256
import sqlite3
import struct
from threading import Lock
from time import monotonic, time

from chain_gold_claims import ChainGoldClaims, receipt_hours
from horizon_core_rpc import CoreRpcError
from compact_audit_relay import CompactAuditRelay
from genesis_audit_queue import GenesisAuditQueue
from gold_audit_proof import EarlyAuditScope, MAX_GOLD_CLAIM_HEX
from gold_chain_rules import ONE_HOUR, reserved_seconds, reserved_seconds_until, rules_for
from gold_plan_approvals import GoldPlanApprovals
from gold_publication import validate_gold_publication_quote
from gold_ticket_plan import GoldTicketPlan, read_compact
from horizon_gold_proof import canonical_hex, compact
from lease_epoch import FINAL_RECEIPT_GRACE_SECONDS, LeaseEpoch
from light_gateway import (DECIMAL, SCRIPT, CoreObservationError, HeadChanged, InvalidScope, RoundAlreadyAudited,
                           LightGateway, _hash, _uint, _validate_signature, _wire)
from planned_gold_settlement import PlannedGoldSettlement
from ticket_start_target import read_ticket_targets
from ticket_intent import _id, _script, _tagged_hash, early_ticket_challenge, genesis_audit_seed, worker_ticket_challenge


# The work page lists this many of the next unissued tickets; the screen shows as many as fit.
NEXT_UNISSUED_TICKETS = 24
UNISSUED_REFRESH_SECONDS = 5

PUBLICATION_QUOTE_FIELDS = {
    "publication_target_numerator": "target_numerator",
    "publication_target_denominator": "target_denominator",
    "publication_header_time": "header_time",
}


def network_metrics_window(span):
    """Seconds each of the 256 samples measures: the step between samples, never under ten minutes.

    Same rule as networkMetricsWindowSeconds in src/wallet/network_metrics_snapshot.h. A 600 s window
    on the 2 372 s step of a seven-day history saw one quarter of the reported work.
    """
    return max(600, (span + 254) // 255)


def _claim_audit_jobs(draw, claim_height, deadline, answers, now):
    """The audits of a claimed Gold as tab 02 shows them: an answer already given is committed (blue). The chain's
    draw is never shown as an assignment (Alex, 17 Dec 2026: violet only once a miner took the audit, otherwise
    orange). At the ticket's hour E (signed in the claim) an answer not in a block returns to the pool:
    shown expired, the row turns orange. Display only: Core decides who may answer and what a block carries.

    One author's answer covers both slots (open_gold_audits.answer), yet outside solo Core needs two distinct
    authors, never the miner: one blue dot per distinct author. Only a solo chain lets one author fill both."""
    solo, owner = draw.get("solo") is True, draw.get("owner")
    authors = [actor for actor, count in answers if count > 0 and (solo or actor != owner)]
    if solo and len(authors) == 1:
        authors = authors * 2  # solo: a lone author's answer covers both audits
    jobs = [{"slot": slot, "actor": actor, "state": "committed", "expired": False, "attempt": 0,
             "issued": claim_height + 1} for slot, actor in enumerate(authors[:2])]
    if type(deadline) is int and now >= deadline:
        jobs = [{**job, "expired": True, "state": "assigned"} for job in jobs]
    return jobs


class PlannedWorkGateway(LightGateway):
    def __init__(self, rpc, expected_genesis, *, report_database=None, atomic_reads=True, initial_plan=None,
                 approved_report_batch=None, archive_free_gold=False, plan_renewal=False, rosettes=False,
                 early_audit_challenges=None, plan_signer=None, ticket_assignments=None, publication_quotes=False):
        if initial_plan is not None and (not isinstance(initial_plan, str) or not initial_plan or
                len(initial_plan) > 8192 or bytes.fromhex(initial_plan).hex() != initial_plan):
            raise ValueError("Expected a bounded canonical genesis lane witness")
        if archive_free_gold and (approved_report_batch is not None or report_database is None):
            raise ValueError("Block-only Gold requires local publication metadata")
        if plan_renewal and not archive_free_gold:
            raise ValueError("Gold plan approvals require a block-only Gold gateway")
        if rosettes and not archive_free_gold:
            raise ValueError("Rosettes require a block-only Gold gateway")
        if early_audit_challenges is not None and not archive_free_gold:
            raise ValueError("Early audit challenges require a block-only Gold gateway")
        if ticket_assignments is not None and early_audit_challenges is None:
            raise ValueError("Open ticket assignments need the existing early audit authority")
        if publication_quotes and not (archive_free_gold and atomic_reads):
            raise ValueError("Publication quotes require atomic Gold reads")
        super().__init__(rpc, expected_genesis, genesis_work=archive_free_gold or initial_plan is not None)
        self.report_database = report_database
        self.atomic_reads = atomic_reads
        self.initial_plan = initial_plan
        self.archive_free_gold = archive_free_gold
        self.early_audit_challenges = early_audit_challenges
        self.ticket_assignments = ticket_assignments
        self.publication_quotes = publication_quotes
        self.audit_queue = (GenesisAuditQueue(report_database, self.genesis, initial_plan, self._call)
                            if not archive_free_gold and initial_plan is not None and report_database is not None else None)
        if approved_report_batch is not None and self.audit_queue is None:
            raise ValueError("Gold report batch publication requires the native audit queue")
        self.plan_approvals = GoldPlanApprovals(self, plan_signer) if plan_renewal else None
        self.gold_settlement = (PlannedGoldSettlement(self, report_database, approved_report_batch,
                                                      plan_approvals=self.plan_approvals, rosettes=rosettes)
                                if archive_free_gold or self.audit_queue is not None else None)
        self.compact_audits = (CompactAuditRelay(self,self.gold_settlement,report_database)
                               if archive_free_gold else None)
        self._backlog_refresh = Lock()
        self._backlog_cache = None
        self._gold_plan_refresh = Lock()
        self._gold_plan_cache = None
        self._audit_animation_refresh = Lock()
        self._audit_animation_cache = None
        self._confirmed_audit_refresh = Lock()
        self._confirmed_audit_cache = {}
        self._coverage_refresh = Lock()
        self._coverage_cache = None
        self._unissued_refresh = Lock()
        self._unissued_cache = None

    @property
    def early_pledges(self):
        """Whether a report carries an early audit pledge (the owner's acknowledgement) from its ticket.

        An issuer-free chain keeps the early audit broker for its ticket authorizations, but gives no
        pledge at ticket time: its audits open after the claim (plan 81). Reports there have no early_ack.
        """
        return self.early_audit_challenges is not None and not rules_for(self.genesis).open_audits

    def status(self):
        status = {**super().status(), "gateway_audit_backlog": self.archive_free_gold or self.audit_queue is not None}
        if self.archive_free_gold:
            status["archive_free_gold"] = True
            status["gold_work_head_view"] = True
            status["compact_audit_worker_leases"] = True
            status["compact_audit_paired_batches"] = True
            status["compact_local_audit_progress"] = True
            if self.early_audit_challenges is not None:
                status["early_gold_audits"] = True
            if status["ready"]:
                anchor, plan = self.gold_plan_at(status)
                status["ticket_plan"] = dict(anchor)
                status["ticket_plan_rounds"] = plan.rounds
                status["ticket_work_rounds"] = self.gold_ticket_round_limit_at(status)
                status["gold_audit_centiles"] = self.gold_audit_centiles_at(status)
                if self.gold_followups_at(status):
                    status["gold_followups"] = True
                targets = self.ticket_targets()
                if targets is not None:
                    status["ticket_targets"] = [list(row) for row in targets]
                pending = getattr(getattr(self, "open_audits", None), "own_openings_pending", None)
                if pending is not None:
                    # Horizon closes only at 0: the audits of this miner's tickets in a block must start first.
                    status["open_audits_pending"] = pending()
                if self.plan_approvals is not None:
                    status["gold_plan_renewal"] = True
                if self.gold_settlement.rosettes is not None:
                    status["gold_rosettes"] = True
        return status

    def expire_due_reports(self):
        head = self._ready_head(None, "audit deadline maintenance")
        plan, _ = self.gold_plan_at(head)
        self.ticket_assignments.expire_audits(self, head, plan["anchor"])

    def gold_plan_at(self, head):
        tip = head["head_hash"]
        cached = self._gold_plan_cache
        if cached is None or cached[0] != tip:
            with self._gold_plan_refresh:
                cached = self._gold_plan_cache
                if cached is None or cached[0] != tip:
                    plan = self._call("getpgngoldticketplan", [tip])
                    _wire(type(plan) is dict and plan.get("head_hash") == tip
                          and _hash(plan.get("anchor")) and _uint(plan.get("anchor_height"), 1 << 31)
                          and plan["anchor_height"] <= head["head_height"]
                          and ((plan["anchor_height"] == 0) == (plan["anchor"] == self.genesis)),
                          "active Gold ticket plan")
                    try:
                        verified_plan = GoldTicketPlan.from_hex(plan.get("plan"))
                        lease_epoch = LeaseEpoch.from_core(plan, self.genesis)
                    except ValueError as error:
                        raise CoreObservationError("Invalid Gold ticket plan or Work epoch") from error
                    centiles = plan.get("audit_centiles",5)
                    _wire(type(centiles) is int and centiles in (4,5), "active Gold audit profile")
                    recovery = plan.get("audit_anchor_recovery",False)
                    _wire(type(recovery) is bool, "Gold audit anchor recovery capability")
                    followups = plan.get("gold_followups", False)
                    _wire(type(followups) is bool, "Audited Gold follow-up capability")
                    targets = read_ticket_targets(plan["ticket_targets"]) if "ticket_targets" in plan else None
                    _wire((targets is None) == ("ticket_targets" not in plan), "Targets of the start of a ticket")
                    work_rounds = plan.get("work_rounds", verified_plan.rounds)
                    _wire(type(work_rounds) is int and verified_plan.rounds <= work_rounds < 2**32,
                          "active Gold ticket reserve limit")
                    cached = (tip, {"anchor": plan["anchor"], "anchor_height": plan["anchor_height"]},
                              verified_plan, centiles, recovery, work_rounds, followups, lease_epoch, targets)
                    self._gold_plan_cache = cached
        return cached[1], cached[2]

    def ticket_targets(self):
        """The targets a ticket may take from its start, at the last head read; None before the rule holds."""
        cached = self._gold_plan_cache
        return None if cached is None else cached[8]

    def gold_lease_epoch_at(self, head):
        self.gold_plan_at(head)
        cached = self._gold_plan_cache
        if cached is None or cached[0] != head["head_hash"]:
            raise HeadChanged("The Work epoch changed while reading the Gold plan")
        return cached[7]

    def gold_audit_centiles_at(self, head):
        self.gold_plan_at(head)
        cached = self._gold_plan_cache
        if cached is None or cached[0] != head["head_hash"]:
            raise HeadChanged("Gold audit profile changed while reading the plan")
        return cached[3]

    def gold_followups_at(self, head):
        self.gold_plan_at(head)
        cached = self._gold_plan_cache
        if cached is None or cached[0] != head["head_hash"]:
            raise HeadChanged("Gold follow-up capability changed while reading the plan")
        return cached[6]

    def gold_audit_anchor_recovery_at(self, head):
        self.gold_plan_at(head)
        cached = self._gold_plan_cache
        if cached is None or cached[0] != head["head_hash"]:
            raise HeadChanged("Gold audit recovery changed while reading the plan")
        return cached[4]

    def gold_ticket_round_limit_at(self, head):
        self.gold_plan_at(head)
        cached = self._gold_plan_cache
        if cached is None or cached[0] != head["head_hash"]:
            raise HeadChanged("Gold ticket reserve changed while reading the plan")
        return cached[5]

    def stage_gold_plan_approval(self, payload):
        if self.plan_approvals is None:
            raise InvalidScope("Gold plan renewal is unavailable")
        return self.plan_approvals.stage(payload)

    def gold_plan_for_approval(self, payload):
        if (self.plan_approvals is None or type(payload) is not dict or set(payload) != {"head_hash"}
                or not _hash(payload["head_hash"])):
            raise InvalidScope("Expected an active Gold plan approval scope")
        head = self._ready_head(payload["head_hash"], "Gold plan approval")
        anchor, plan = self.gold_plan_at(head)
        return {"schema": "PGN_LIGHT_GOLD_PLAN_SCOPE_V1", **head, **anchor, "plan": plan.encode().hex()}

    def audit_backlog(self):
        if self.audit_queue is None and not self.archive_free_gold:
            raise InvalidScope("Gold audit queue is unavailable")
        head = self._ready_head(None, "Gold audit backlog")
        snapshot = self._audit_backlog_at(head)
        if self.archive_free_gold and snapshot is not None:
            snapshot = {**snapshot, "gateway_recent_search": self.gold_settlement.recent_reports.snapshot()}
        return {"schema": "PGN_LIGHT_AUDIT_BACKLOG_V1", **head, "backlog": snapshot}

    def _audit_backlog_at(self, head):
        if self.early_audit_challenges is not None:
            return self._live_audit_sample(head)[1]
        tip = head["head_hash"]
        cache = self._backlog_cache
        snapshot = cache[2] if cache is not None and cache[0] == tip else None
        if snapshot is not None and monotonic() < cache[1]:
            return snapshot
        if self._backlog_refresh.acquire(blocking=False):
            try:
                snapshot = (self.gold_settlement.batches.backlog_snapshot(head) if self.archive_free_gold
                            else self.audit_queue.backlog_snapshot(tip))
                self._ready_head(tip, "Gold audit backlog")
                self._backlog_cache = tip, monotonic() + 10, snapshot
            finally:
                self._backlog_refresh.release()
        # While a concurrent request refreshes the ledger, keep the last
        # verified snapshot for this exact Gold tip.
        return snapshot

    def planned_gold_work(self, payload):
        if self.gold_settlement is None:
            raise InvalidScope("Gold publication is unavailable")
        return self.gold_settlement.prepare(payload)

    def planned_gold_batch(self, payload):
        if not self.archive_free_gold:
            raise InvalidScope("Compact Gold batches are unavailable")
        return self.gold_settlement.batches.prepare(payload)

    def planned_gold_inclusion(self, payload):
        if not self.archive_free_gold:
            raise InvalidScope("Compact Gold inclusion is unavailable")
        result = self.gold_settlement.batches.inclusion(payload)
        inclusion = result["inclusion"]
        if inclusion and "settlement" in inclusion:
            self.compact_audits.retire(result["request_id"],inclusion["block"],inclusion["seed"]["block"])
        confirmed = result.get("confirmed_report")
        if self.early_audit_challenges is not None and confirmed and "challenge_anchor" in confirmed:
            self.retire_early_audit(result["request_id"], confirmed["report_root"],
                                    confirmed["challenge_anchor"], confirmed["miner_script"])
        return result

    def retire_early_audit(self, request, identity, anchor, owner):
        store = self.early_audit_challenges.store
        scope = store.pending_scope(self.genesis, request)
        if scope is None or scope.head != anchor or scope.owner != owner:
            return
        try:
            store.receipt_context(scope, identity)
        except ValueError:
            return
        if self.ticket_assignments is not None:
            self.ticket_assignments.close_submitted(self.genesis, request)
        # Keep the scope until the local relay rows and report metadata are gone.
        self.compact_audits.retire(request, identity, anchor)
        self.gold_settlement.batches.retire_early_metadata(scope)
        store.retire_settled(scope, identity)

    def compact_audit_offer(self, payload):
        if self.compact_audits is None:
            raise InvalidScope("Compact Gold audits are unavailable")
        return self.compact_audits.offer(payload)

    def retain_early_replica(self, payload):
        broker = self.early_audit_challenges
        if broker is not None and type(payload) is dict and payload.keys() == {"head_hash", "early_audit"}:
            settled = self.stage_compact_receipts(payload, replicate=False)
            return {**settled, "schema": "PGN_EARLY_AUDIT_REPLICA_V1",
                    "request_id": settled["staged"][0], "retained": True}
        common = {"chain", "anchor", "request", "owner", "challenger", "nonce"}
        pledge_fields = common | {"pledge"}
        report_fields = common | {"report", "owner_signature", "attestation"}
        # The issuer sends the ticket's single hour; an older issuer does not.
        hour = None
        if type(payload) is dict and "deadline" in payload:
            hour = payload["deadline"]
            payload = {key: value for key, value in payload.items() if key != "deadline"}
        if hour is not None and (type(hour) is not int
                                 or not 0 < hour <= int(time()) + reserved_seconds(self.genesis, time()) + 300):
            raise InvalidScope("Expected the ticket's hour as its issuer fixed it")
        if (broker is None or type(payload) is not dict
                or payload.keys() not in (pledge_fields, pledge_fields | {"ticket"}, report_fields)
                or payload["chain"] != self.genesis
                or any(not _hash(payload[key]) for key in ("anchor", "request", "nonce"))
                or any(type(payload[key]) is not str or not SCRIPT.fullmatch(payload[key])
                       for key in ("owner", "challenger"))):
            raise InvalidScope("Expected an authenticated early audit replica")
        scope = EarlyAuditScope(self.genesis, payload["anchor"], payload["request"],
                                payload["owner"], payload["challenger"])
        head = self._ready_head(None, "early audit replica")
        registry = self.ticket_assignments
        requeued = False
        if "ticket" in payload:
            if registry is None:
                raise InvalidScope("Signed ticket replication is unavailable")
            ticket = payload["ticket"]
            deadline = registry.verify_replica(self, head, scope, ticket)
        elif not broker.authorize(scope, head) and not (
                "report" in payload and registry is not None
                and registry.assigned_owner(scope, for_attestation=True)
                and registry.issuer.authorize(scope, head, assigned=True)):
            raise InvalidScope("Early audit replica is outside the accepted ticket plan")

        def bind(db):
            nonlocal requeued
            if registry is not None:
                registry.require_live_challenge(db, scope, payload["nonce"])
                if "ticket" in payload:
                    requeued = registry.retain_replica(db, scope, ticket, deadline, self, head)

        verify_owner = lambda signature, challenge: broker.verify(scope.owner, signature, challenge)
        verify_issuer = lambda signature, challenge: broker.verify(scope.challenger, signature, challenge)
        try:
            if "pledge" in payload:
                _validate_signature(payload["pledge"])
                broker.store.retain_pledge(scope, payload["nonce"], payload["pledge"], verify_issuer, bind=bind,
                                           deadline=hour)
            else:
                if not _hash(payload["report"]):
                    raise InvalidScope("Expected the exact early audit report")
                _validate_signature(payload["owner_signature"])
                _validate_signature(payload["attestation"])
                broker.store.retain_replica(scope, payload["nonce"], payload["report"], payload["owner_signature"],
                                            payload["attestation"], verify_owner, verify_issuer, bind=bind,
                                            deadline=hour)
        except (ValueError, sqlite3.Error) as error:
            raise InvalidScope("Early audit replica conflicts with its signed scope") from error
        if requeued:
            self.gold_settlement.batches.early_reports_changed()
        return {"schema": "PGN_EARLY_AUDIT_REPLICA_V1", **head, "request_id": scope.request, "retained": True}

    def compact_audit_take(self, payload):
        if self.compact_audits is None:
            raise InvalidScope("Compact Gold audits are unavailable")
        return self.compact_audits.take(payload)

    def compact_audit_reply(self, payload):
        if self.compact_audits is None:
            raise InvalidScope("Compact Gold audits are unavailable")
        return self.compact_audits.reply(payload)

    def stage_compact_receipts(self, payload, *, replicate=True):
        if not self.archive_free_gold:
            raise InvalidScope("Compact Gold receipts are unavailable")
        if type(payload) is dict and "early_audit" in payload:
            proof = payload["early_audit"]
            keys = {"request_id", "report_id", "claim", "opening", "answers"}
            if (self.early_audit_challenges is None or payload.keys() != {"head_hash", "early_audit"}
                    or not _hash(payload["head_hash"]) or type(proof) is not dict or proof.keys() != keys
                    or not _hash(proof["request_id"]) or not _hash(proof["report_id"])
                    or type(proof["claim"]) is not str or not 0 < len(proof["claim"]) <= MAX_GOLD_CLAIM_HEX
                    or type(proof["opening"]) is not str or len(proof["opening"]) != 322
                    or type(proof["answers"]) is not list or len(proof["answers"]) != 2):
                raise InvalidScope("Expected one complete early Gold audit")
            for answer in proof["answers"]:
                if (type(answer) is not dict or answer.keys() != {"actor", "signature"}
                        or type(answer["actor"]) is not str or not SCRIPT.fullmatch(answer["actor"])):
                    raise InvalidScope("Expected the two signed early Gold audit answers")
                _validate_signature(answer["signature"])
            head = self._ready_head(payload["head_hash"], "early Gold receipt")
            def verify(args):
                checked = self._call("pgnpreviewearlyaudit", args)
                self._ready_head(head["head_hash"], "early Gold receipt")
                return checked
            self.early_audit_challenges.complete(head, proof["request_id"], proof["report_id"],
                                                 proof["claim"], proof["opening"], proof["answers"], verify,
                                                 replicate=replicate)
            self.gold_settlement.batches.early_reports_changed()
            return {"schema": "PGN_LIGHT_COMPACT_RECEIPTS_V1", **head, "staged": [proof["request_id"]]}
        return self.gold_settlement.receipts.stage(payload)

    def collect_compact_receipts(self, payload):
        if not self.archive_free_gold:
            raise InvalidScope("Compact Gold receipts are unavailable")
        return self.gold_settlement.receipts.collect(payload)

    def stage_rosette_claims(self, payload):
        if self.gold_settlement is None or self.gold_settlement.rosettes is None:
            raise InvalidScope("Gold rosette claims are unavailable")
        return self.gold_settlement.rosettes.stage(payload)

    def planned_gold_submit(self, payload):
        if self.gold_settlement is None:
            raise InvalidScope("Gold publication is unavailable")
        return self.gold_settlement.submit(payload)

    def planned_audit_ticket(self, payload):
        fields = {"head_hash", "auditor", "after"}
        if (self.audit_queue is None or type(payload) is not dict
                or not (fields <= payload.keys() <= fields | {"pending_only","batch_recheck"})
                or type(payload.get("pending_only", False)) is not bool or not _hash(payload["head_hash"])
                or type(payload.get("batch_recheck",False)) is not bool
                or (payload.get("batch_recheck") is True and payload.get("pending_only") is not True)
                or not isinstance(payload["auditor"], str)):
            raise InvalidScope("Expected a scoped Gold audit queue lookup")
        head = self._ready_head(payload["head_hash"], "Gold audit queue")
        pending_at = head["head_hash"] if payload.get("pending_only") else None
        completed_at = self.audit_queue.signing_anchors(head) if pending_at is not None else ()
        work = self.audit_queue.work(payload["auditor"], payload["after"], pending_at=pending_at,
                                     completed_at=completed_at)
        if work is None and payload.get("batch_recheck") is True:
            work = self.gold_settlement.recheck_work(payload["auditor"],head,payload["after"])
        if pending_at is not None:
            self._ready_head(head["head_hash"], "Gold audit queue")
        return {"schema": "PGN_LIGHT_PLANNED_AUDIT_TICKET_V1", **head, "work": work}

    def planned_audit_nonce(self, payload):
        if (self.audit_queue is None or type(payload) is not dict
                or set(payload) != {"head_hash", "request_id", "slot", "nonce", "signature"}
                or not _hash(payload["head_hash"])):
            raise InvalidScope("Expected a scoped signed Gold audit nonce")
        head = self._ready_head(payload["head_hash"], "Gold audit nonce")
        self.audit_queue.retain(payload["request_id"],payload["slot"],payload["nonce"],payload["signature"],
                                parent=head["head_hash"])
        return {"schema": "PGN_LIGHT_PLANNED_AUDIT_NONCE_V1", **head,
                **{key: payload[key] for key in ("request_id", "slot", "nonce")}}

    def planned_audit_state(self, payload):
        if (self.audit_queue is None or type(payload) is not dict
                or set(payload) != {"head_hash", "request_id"} or not _hash(payload["head_hash"])):
            raise InvalidScope("Expected an exact Gold audit state lookup")
        head = self._ready_head(payload["head_hash"], "Gold audit state")
        return {"schema": "PGN_LIGHT_PLANNED_AUDIT_STATE_V1", **head, "request_id": payload["request_id"],
                "audit": self.audit_queue.state(payload["request_id"], head["head_hash"])}

    def planned_owner_opening(self, payload):
        if (self.audit_queue is None or type(payload) is not dict
                or set(payload) != {"head_hash", "owner"} or not _hash(payload["head_hash"])
                or not isinstance(payload["owner"], str)):
            raise InvalidScope("Expected a scoped Gold report opening lookup")
        head = self._ready_head(payload["head_hash"], "Gold report opening")
        job = self.audit_queue.owner_opening(payload["owner"], head["head_hash"])
        return {"schema": "PGN_LIGHT_PLANNED_OWNER_OPENING_V1", **head, "work": job}

    def planned_owner_gold(self, payload):
        if (self.audit_queue is None or type(payload) is not dict
                or set(payload) != {"head_hash", "owner", "after", "queue"} or not _hash(payload["head_hash"])
                or not isinstance(payload["owner"], str)):
            raise InvalidScope("Expected a scoped Gold publication lookup")
        head = self._ready_head(payload["head_hash"], "Gold publication queue")
        job = self.audit_queue.owner_gold(payload["owner"], head, payload["after"], payload["queue"])
        self._ready_head(head["head_hash"], "Gold publication queue")
        return {"schema": "PGN_LIGHT_PLANNED_OWNER_GOLD_V1", **head, "work": job, "queue": self.audit_queue.identity}

    def planned_audit_message(self, payload):
        fields={"head_hash","request_id","phase","slot","message"}
        if (self.audit_queue is None or type(payload) is not dict
                or not (fields <= payload.keys() <= fields | {"batch_anchor"})
                or not all(_hash(payload[key]) for key in ("head_hash","request_id"))
                or ("batch_anchor" in payload and not _hash(payload["batch_anchor"]))):
            raise InvalidScope("Expected an exact signed Gold audit message")
        head = self._ready_head(payload["head_hash"], "Gold audit message")
        batch_anchor=payload.get("batch_anchor")
        if batch_anchor is not None:
            self.gold_settlement.verify_recheck(head,payload["request_id"],batch_anchor)
        self.audit_queue.remember_anchor(head["head_hash"])
        self.audit_queue.retain_message(payload["request_id"], head["head_hash"], payload["phase"],
                                        payload["slot"],payload["message"],batch_anchor=batch_anchor)
        receipt={"schema":"PGN_LIGHT_PLANNED_AUDIT_MESSAGE_V1",**head,
                 **{key:payload[key] for key in ("request_id","phase","slot")}}
        if batch_anchor is not None:
            receipt["batch_anchor"]=batch_anchor
        return receipt

    def ticket_atlas(self, payload=None):
        arguments = ()
        anchor = None
        if payload is not None:
            if (type(payload) is not dict or set(payload) != {"head_hash", "start", "end", "bins"}
                    or not _hash(payload["head_hash"]) or not _uint(payload["bins"], 513)
                    or payload["bins"] < 1):
                raise InvalidScope("Expected a bounded ticket atlas at the current head")
            start, end = payload["start"], payload["end"]
            if (type(start) is not str or type(end) is not str or bool(start) != bool(end)
                    or (start and (not DECIMAL.fullmatch(start) or not DECIMAL.fullmatch(end)
                                   or int(start) >= int(end)))):
                raise InvalidScope("Expected both canonical ticket atlas bounds")
            anchor = payload["head_hash"]
            arguments = [start or None, end or None, payload["bins"]]
        head = self._ready_head(anchor, "ticket atlas")
        atlas = self._call("getpgnticketatlas", arguments)
        _wire(type(atlas) is dict and atlas.get("schema") == "PGN_TICKET_ATLAS_V1"
              and atlas.get("genesis") == self.genesis, "native ticket atlas")
        if atlas.get("bestblockhash") != head["head_hash"] or atlas.get("height") != head["head_height"]:
            raise HeadChanged("Core moved while reading the ticket atlas")
        return {"schema": "PGN_LIGHT_TICKET_ATLAS_V1", **head, "atlas": atlas}

    def network_metrics(self):
        return self._network_metrics(None, 600)

    def network_history(self, payload):
        if (type(payload) is not dict or set(payload) != {"head_hash", "span"}
                or not _hash(payload["head_hash"]) or type(payload["span"]) is not int
                or payload["span"] not in (86400, 604800)):
            raise InvalidScope("Expected a verified network history window")
        return self._network_metrics(payload["head_hash"], payload["span"])

    def _network_metrics(self, expected_head, span):
        head = self._ready_head(expected_head, "network metrics")
        metrics = self._call("getpgnnetworkmetrics", [256, span, network_metrics_window(span)])
        _wire(type(metrics) is dict and metrics.get("schema") == "PGN_NETWORK_METRICS_V1"
              and metrics.get("genesis") == self.genesis, "native network metrics")
        if metrics.get("bestblockhash") != head["head_hash"] or metrics.get("height") != head["head_height"]:
            raise HeadChanged("Core moved while reading network metrics")
        if self.archive_free_gold:
            # Keep the wall-clock gateway sample outside the chain history.
            metrics = {**metrics, "gateway_recent_search": self.gold_settlement.recent_reports.snapshot()}
        return {"schema": "PGN_LIGHT_NETWORK_METRICS_V1", **head, "metrics": metrics}

    def _ticket_series(self, payload):
        # Settled rows come from the chain only. Never inspect the local queues.
        if (payload.keys() != {"kind", "head_hash", "offset", "limit"}
                or not _hash(payload["head_hash"]) or not _uint(payload["offset"], 1 << 31)
                or type(payload["limit"]) is not int or not 1 <= payload["limit"] <= 2048):
            raise InvalidScope("Expected a bounded ticket series at the current head")
        head = self._ready_head(payload["head_hash"], "ticket series")
        offset, limit = payload["offset"], payload["limit"]
        high = head["head_height"] - offset
        if high < 0:
            raise InvalidScope("Ticket series outside current chain")
        view = self._call("getpgnworkview", ["ticket_series", offset, limit])
        _wire(type(view) is dict and view.get("schema") == "PGN_WORK_VIEW_V1"
              and all(view.get(key) == payload[key] for key in ("kind", "offset", "limit"))
              and type(view.get("state")) is dict and view["state"].get("genesis") == self.genesis
              and _hash(view.get("previous")) and type(view.get("blocks")) is list
              and len(view["blocks"]) == min(high, limit)
              and all(type(pair) is list and len(pair) == 2 and _uint(pair[0], 1 << 32)
                      and pair[0] > 0 and _uint(pair[1], 1 << 31) for pair in view["blocks"]),
              "native ticket series")
        if (view["state"].get("height") != head["head_height"]
                or view["state"].get("bestblockhash") != head["head_hash"]):
            raise HeadChanged("Core moved while reading the ticket series")
        return {"schema": "PGN_LIGHT_WORK_VIEW_V1", **head, "view": view}

    def work_view(self, payload):
        if type(payload) is dict and payload.get("kind") == "ticket_series":
            return self._ticket_series(payload)
        if type(payload) is dict and payload.get("kind") == "head":
            if not self.archive_free_gold or payload.keys() != {"kind", "head_hash"} or not _hash(payload["head_hash"]):
                raise InvalidScope("Expected an exact Gold Work head")
            head = self._head()
            if head["head_hash"] != payload["head_hash"]:
                raise HeadChanged("Expected Gold Work head is no longer current")
            if not head["ready"]:
                raise CoreObservationError("Core is not ready for Gold Work handoff")
            return {"schema": "PGN_LIGHT_WORK_VIEW_V1", "kind": "head", **head}
        fields = {"head_hash", "kind", "offset", "limit"}
        if (type(payload) is not dict or not fields.issubset(payload)
                or payload.keys() - fields - {"request_id"}
                or payload["kind"] not in ("tickets", "audits")
                or not _hash(payload["head_hash"]) or not _uint(payload["offset"], 1 << 31)
                or type(payload["limit"]) is not int or not 1 <= payload["limit"] <= 100
                or ("request_id" in payload and (not _hash(payload["request_id"])
                    or payload["offset"] != 0 or payload["limit"] != 1))):
            raise InvalidScope("Expected a bounded public work page at an exact head")
        head = self._ready_head(payload["head_hash"], "public work page")
        core_offset, core_limit = payload["offset"], payload["limit"]
        pending = []
        pending_rank = None
        assigned, assigned_page, own = [], [], []
        claims, claims_page = [], []
        page_revision = None
        if self.archive_free_gold and self.audit_queue is None:
            request_id = payload.get("request_id")
            _, pending = self.gold_settlement.batches.pending_work(
                head, newest_first=True)
            if self.ticket_assignments is not None:
                grants = self.ticket_assignments.public_deadlines(
                    self.genesis, [report.request for _, _, report, _ in pending])
                pending.sort(key=lambda row: grants.get((row[2].request, row[2].owner), 0), reverse=True)
                if payload["kind"] == "tickets":
                    # Every ticket issued here shows on the page, even before its report (Robert, 8 December).
                    reported = {row[2].request for row in pending}
                    assigned = [row for row in self.ticket_assignments.live_unreported(self.genesis, int(time()))
                                if row[0] not in reported]
                    held = {row[0] for row in assigned}
                    own = [row for row in self._own_reservation_rows(int(time()), head)
                           if row[0] not in reported and row[0] not in held]
                    assigned = own + assigned
            if request_id is not None:
                pending_rank = next((index for index, row in enumerate(pending)
                                     if row[2].request == request_id), None)
                assigned_rank = next((index for index, row in enumerate(assigned) if row[0] == request_id), None)
                if pending_rank is not None:
                    pending_rank += len(assigned)
                elif assigned_rank is not None:
                    pending_rank = assigned_rank
                pending = [row for row in pending if row[2].request == request_id]
                assigned = [row for row in assigned if row[0] == request_id]
            if payload["kind"] == "tickets":
                # A Gold and another owner's batch member can share the physical request.
                # Place local rows before chain claims, also for the multi-node page reader.
                shown = {(r.request, r.owner, r.identity[::-1].hex()) for _, _, r, _ in pending}
                claims = self._own_placed_rows(head, shown, request_id)
                if request_id is None:
                    known = {row[2].request for row in pending} | {row[0] for row in assigned}
                    claims.extend(self._chain_claim_rows(head, known))
                elif claims and claims[0][1].get("ticket_request") == request_id:
                    # An unqualified physical ID selects the Gold if one is pending.
                    # The placed member has its own stable audit key for direct lookup.
                    gold = [r for r in self._chain_claim_rows(head, set()) if r[0]["request"] == request_id]
                    if gold:
                        claims = gold[:1]
                # Display only. Never feed unplaced reports to the audit queue.
                if request_id is None or not (assigned or pending):
                    submitted = self._submitted_rows(head, shown, request_id, claims)
                    if submitted and request_id == submitted[0][0]["ticket_request"]:
                        # A physical ID still selects a competing chain claim.
                        gold = next((row for row in self._chain_claim_rows(head, set())
                                     if row[0]["request"] == request_id), None)
                        if gold:
                            submitted = [gold]
                    claims[:0] = submitted
            if payload["kind"] == "tickets" and request_id is None:
                # Taken before this page renames its placed members to their audit keys (Alex, 21 Dec 2026:
                # the page holding one disagreed with every other page, so pages 2 and later never showed).
                page_revision = self._ticket_page_revision(assigned, pending, claims)
            # Live tickets first, newest first: held without a report, then reported and not yet settled, then
            # the Golds claimed in the chain and waiting for their audits, then Core's audited Golds.
            first, limit = payload["offset"], payload["limit"]
            core_offset = max(0, core_offset - len(assigned) - len(pending) - len(claims))
            assigned_page = assigned[first:first + limit]
            reported_first = max(0, first - len(assigned))
            pending_page = pending[reported_first:reported_first + limit - len(assigned_page)]
            claims_first = max(0, reported_first - len(pending))
            claims_page = claims[claims_first:claims_first + limit - len(assigned_page) - len(pending_page)]
            core_limit -= len(assigned_page) + len(pending_page) + len(claims_page)
        else:
            pending_page = []
        view = self._call("getpgnworkview", [payload["kind"], core_offset, max(1, core_limit),
                                            payload.get("request_id")])
        _wire(type(view) is dict and view.get("schema") == "PGN_WORK_VIEW_V1"
              and all(view.get(key) == payload.get(key) for key in ("kind", "request_id"))
              and view.get("offset") == core_offset and view.get("limit") == max(1, core_limit)
              and type(view.get("state")) is dict and view["state"].get("genesis") == self.genesis
              and all(type(view.get(key)) is list and len(view[key]) <= payload["limit"]
                      for key in ("reports", "audits")), "native public work page")
        state = view["state"]
        if state.get("height") != head["head_height"] or state.get("bestblockhash") != head["head_hash"]:
            raise HeadChanged("Core moved while reading the public work page")
        # Also identify this duration beside an older Core. Its timed native
        # ticket requests keep their separate lease and original issue times.
        if rules_for(self.genesis).self_reservation:
            state["self_reservation_seconds"] = reserved_seconds(self.genesis, time())
        if self.audit_queue is not None:
            self._append_pending_work(view, payload, head)
        elif self.archive_free_gold:
            if (payload.get("request_id") and claims_page and
                    any(r.get("request_id") == payload["request_id"] for r in view["reports"])):
                # Core already has the exact settled key, including a different owner's Gold.
                claims_page, claims, core_limit = [], [], 1
            if core_limit == 0:
                # The native query still provides the branch identity and total.
                state["leases"] = []
                view["reports"] = []
                view["audits"] = []
            self._append_chain_claims(view, claims_page, len(claims))
            self._place_reports_on_gold_blocks(view)
            self._append_compact_pending_work(view, pending_page, len(pending))
            self._show_autonomous_audits(view)
            self._prepend_assigned_work(view, assigned_page, len(assigned))
            self._time_own_reservations(view, own if payload["kind"] == "tickets" else ())
            if pending_rank is not None:
                state["leases"][0]["work_page_offset"] = pending_rank // 100 * 100
            state["work_order"] = "live_then_confirmed"
            state["lease_offset"] = view["offset"] = payload["offset"]
            view["limit"] = payload["limit"]
            if self.ticket_assignments is not None:
                self._add_ticket_issue_times(view, head, pending_page)
            self._add_claim_signed_hours(view)
            self._add_settled_signed_hours(view)
            if payload["kind"] == "tickets":
                # Alex, 17 Dec: one list, the newest ticket first whatever its colour, never grouped by colour.
                state["leases"].sort(key=lambda lease: -lease["deadline_time"]
                                     if type(lease.get("deadline_time")) is int else 0)
                self._ticket_display_keys(view, payload.get("request_id"))
                if request_id is None and rules_for(self.genesis).report_audits_from:
                    state["ticket_page_revision"] = page_revision
        if payload["kind"] == "tickets" and "request_id" not in payload:
            coverage = self._scientific_coverage_at(head)
            if coverage is not None:
                state["scientific_coverage"] = coverage
            unissued = self._next_unissued_tickets(head)
            if unissued is not None:
                state["next_unissued_tickets"] = unissued
        if payload["kind"] == "tickets" and self.archive_free_gold:
            self._add_rosette_previews(view, head)
        self._ready_head(head["head_hash"], "public work page")
        return {"schema": "PGN_LIGHT_WORK_VIEW_V1", **head, "view": view}

    def _add_rosette_previews(self, view, head):
        """Optional display evidence. Its absence must not reject an otherwise valid page."""
        for row in view.get("reports", ()):
            row.pop("rosette_preview", None)
        queue = getattr(getattr(self, "gold_settlement", None), "rosettes", None)
        if not hasattr(queue, "preview"):
            return
        try:
            queue.preview(view, head)
        except (sqlite3.Error, KeyError, TypeError, ValueError, OverflowError):
            for row in view["reports"]:
                row.pop("rosette_preview", None)

    def _add_claim_signed_hours(self, view):
        """A row not yet settled that still has no hour takes E signed in its Gold's claim block, as a chain_claim row
        does: its issue and E, never another deadline. A settled row keeps "Settled" (Alex, 11 Dec 2026)."""
        claims = getattr(self, "_chain_claims", None)
        if claims is None or not hasattr(claims, "signed_hours"):
            return
        hours = None
        for lease in view["state"]["leases"]:
            if "settlement_height" in lease or lease.get("issued_time") or lease.get("deadline_time"):
                continue
            if hours is None:
                hours = claims.signed_hours()
            deadline = hours.get((lease.get("request"), lease.get("miner_script")))
            if deadline is None and lease.get("ticket_request"):
                deadline = hours.get((lease.get("ticket_request"), lease.get("miner_script")))
            if deadline is not None:
                lease.update(deadline_time=deadline, deadline_clock="issuer_time",
                             issued_time=deadline - reserved_seconds_until(self.genesis, deadline),
                             issued_time_source="issuer_wall", compute_deadline_source="issuer_hour")

    def _add_settled_signed_hours(self, view):
        """A settled ticket keeps the issue time signed in it, read from the block that carries its audits: the same on
        every node, for ever (Alex, 16 Dec 2026: "issued ne doit jamais changer"). Never the time of a block."""
        for lease in view["state"]["leases"]:
            height, number = lease.get("settlement_height"), lease.get("ticket_number")
            if type(height) is not int or height <= 0 or not isinstance(number, str) or not number.isdigit():
                continue
            try:
                hours = self._settled_hours(self._hash_at(height))
            except (CoreObservationError, CoreRpcError):
                continue  # asked again on the next page
            deadline = hours.get((self._ticket_rules().ticket_range(int(number)), lease.get("miner_script")))
            if deadline is not None:
                lease.update(issued_time=deadline - reserved_seconds_until(self.genesis, deadline),
                             issued_time_source="issuer_wall")

    def _hash_at(self, height):
        """The hash of the block at this height on this node's branch, read once per head (bench 53, 21 Dec 2026:
        about 745 getblockhash a minute for the same settled heights, one per lease of each work view)."""
        remembered = self._remembered() if callable(getattr(self, "_remembered", None)) else None
        head = remembered.get("head_hash") if type(remembered) is dict else None
        if head is None:
            return self._call("getblockhash", [height])  # no head in memory: asked as before, never one call more
        kept = self.__dict__.get("_hashes_at")
        if kept is None or kept[0] != head:
            kept = self._hashes_at = (head, {})
        if height not in kept[1]:
            if len(kept[1]) >= 4096:
                kept[1].clear()
            kept[1][height] = self._call("getblockhash", [height])
        return kept[1][height]

    @lru_cache(maxsize=2048)
    def _settled_hours(self, block_hash):
        return receipt_hours(self._call("getblock", [block_hash, 2]))

    def _add_ticket_issue_times(self, view, head, pending=()):
        state = view["state"]
        leases = state["leases"]
        times = self.ticket_assignments.public_deadlines(
            self.genesis, [lease["request"] for lease in leases], display=True)
        reporting_proofs = {(report.request, report.owner, report.identity[::-1].hex()): report.assigned_ticket
                            for _, _, report, _ in pending}
        report_roots = {(r.get("ticket_request", r["request_id"]), r["miner_script"]): r["report_root"]
                        for r in view.get("reports", ())
                        if r.get("request_id") and r.get("miner_script") and r.get("report_root")}
        confirmed_blocks = {(r["request_id"], r["miner_script"], r["report_root"]): r["block"]
                            for r in view.get("reports", ())
                            if r.get("request_id") and r.get("miner_script") and r.get("report_root")
                            and r.get("block") and _hash(r["block"])}
        self._add_report_display_times(leases, report_roots)
        if not times:
            return
        duration = state.get("ticket_lease_seconds")
        if type(duration) is not int or duration <= 0:
            legacy = next((owner for (_, owner), (_, _, chain_clock, _, _) in times.items() if not chain_clock), None)
            duration = self.ticket_assignments.ticket_duration(self, head, legacy) if legacy else 0
        for lease in leases:
            if (lease.get("ticket_in_block") or lease.get("report_staged")) and "deadline_time" in lease:
                continue  # Never replace the hour signed in a Gold claim or a verified opening.
            timing = times.get((lease["request"], lease.get("miner_script")))
            if timing is None:
                continue
            deadline, issued, chain_clock, proof, committed_roots = timing
            if not isinstance(committed_roots, frozenset):
                committed_roots = frozenset({committed_roots} - {None})
            owner_key = lease["request"], lease.get("miner_script")
            report_root = lease.get("report_root") or report_roots.get(owner_key)
            if chain_clock and report_root is not None:
                report_key = (*owner_key, report_root)
                if report_root not in committed_roots and reporting_proofs.get(report_key) != proof:
                    block = confirmed_blocks.get(report_key)
                    if block is None or not self._confirmed_report_has_lease(block, report_key, proof):
                        continue
            lease.update(deadline_clock="issuer_time", deadline_time=deadline)
            if chain_clock:
                lease.pop("issued_time", None)
                lease["compute_deadline_source"] = "chain_signed"
                if type(issued) is int and issued > 0:
                    lease["issued_time"] = issued
                    lease["issued_time_source"] = "issuer_wall"
                    # One deadline per ticket, with or without a report, fixed at its issue.
                    lease["deadline_time"] = min(deadline, issued + reserved_seconds(self.genesis, issued))
                    lease["compute_deadline_source"] = "issuer_hour"
            elif deadline > duration:
                lease["issued_time"] = deadline - duration

    def _add_report_display_times(self, leases, report_roots):
        reports = self.gold_settlement.recent_reports
        if reports is None or not report_roots:
            return
        requests = tuple({request for request, _ in report_roots})
        placeholders = ','.join('?' for _ in requests)
        try:
            with closing(sqlite3.connect(reports.database, timeout=.2)) as db:
                rows = db.execute(f"""SELECT request_id,actor,report_root,received,audit_deadline
                    FROM compact_gold_report_display_times WHERE genesis=? AND request_id IN ({placeholders})""",
                    (self.genesis, *requests)).fetchall()
        except sqlite3.Error:
            return
        timestamps = {(request, actor, root): (received, deadline)
                      for request, actor, root, received, deadline in rows}
        for lease in leases:
            key = lease['request'], lease.get('miner_script')
            root = lease.get('report_root') or report_roots.get(key)
            known = timestamps.get((*key, root))
            if known is not None:
                lease['reported_time'], lease['report_deadline_time'] = known

    def _confirmed_report_has_lease(self, block_hash, report_key, proof):
        try:
            receipt = self._accepted_report_witnesses(block_hash).get(report_key)
            return receipt is not None and receipt.endswith(bytes.fromhex(proof))
        except (CoreObservationError, ValueError, TypeError, KeyError, IndexError):
            return False

    @lru_cache(maxsize=8)
    def _accepted_report_witnesses(self, block_hash):
        block = self._call("getblock", [block_hash, 2])
        if block.get("hash") != block_hash or block.get("confirmations", 0) <= 0:
            return {}
        witness = block["tx"][0]["vin"][0].get("txinwitness", ())
        if len(witness) != 2 or len(witness[1]) > 8_000_000:
            return {}
        payload = bytes.fromhex(witness[1])
        batch, tag = b"PGN-EARLY-BATCH-1", b"PGN-EARLY-COUNT-1"

        def field(raw, offset):
            size, start = read_compact(raw, offset)
            end = start + size
            if end > len(raw):
                raise ValueError("Truncated Gold receipt field")
            return raw[start:end], end

        if payload.startswith(batch):
            count, offset = read_compact(payload, len(batch))
            if not 2 <= count <= 2500:
                return {}
            entries = []
            for _ in range(count):
                item, offset = field(payload, offset)
                entries.append(item)
            if offset != len(payload):
                return {}
        else:
            entries = (payload,)

        reports = {}
        for item in entries:
            if not item.startswith(tag):
                continue
            request = item[len(tag):len(tag) + 32]
            owner, offset = field(item, len(tag) + 44)
            science = item[offset:offset + 32]
            _, offset = field(item, offset + 32)
            _, offset = field(item, offset + 32)
            _, offset = field(item, offset + 32)
            sample_commitment = item[offset:offset + 48]
            if len(sample_commitment) != 48:
                continue
            counts = sha256(sample_commitment).digest()
            root = sha256(b"PGN/GOLD/AUDIT-REPORT/1\0" + _id(self.genesis) + request + counts + science)
            reports[request[::-1].hex(), owner.hex(), root.digest()[::-1].hex()] = item
        return reports

    def _next_unissued_tickets(self, head):
        """The next tickets nobody holds yet, lowest first (Robert, 8 December 2026).

        Read from the issuers' common Work window: the ranges the chain has not settled and no active
        grant holds. Only a node that issues tickets on this head knows it; any other node says nothing.
        Kept a few seconds per head: a new grant changes it between two blocks.
        """
        if self.ticket_assignments is None:
            return None
        tip = head["head_hash"]
        with self._unissued_refresh:
            cached = self._unissued_cache
            if cached is not None and cached[0] == tip and monotonic() < cached[1]:
                return cached[2]
            try:
                epoch = self.gold_lease_epoch_at(head)
                active = self.ticket_assignments.active_epoch(self, tip, epoch)
                free = None if active is None else [
                    str(self._ticket_rules().ticket_number(physical)) for physical in active.free_ranges(NEXT_UNISSUED_TICKETS)]
            except (CoreObservationError, HeadChanged, ValueError, TypeError, sqlite3.Error):
                free = None
            self._unissued_cache = tip, monotonic() + UNISSUED_REFRESH_SECONDS, free
            return free

    def _scientific_coverage_at(self, head):
        tip = head["head_hash"]
        with self._coverage_refresh:
            cached = self._coverage_cache
            if cached is not None and cached["bestblockhash"] == tip:
                return cached
            try:
                coverage = self._call("getpgncoverage")
            except CoreObservationError:
                return None
            if (type(coverage) is not dict or coverage.get("genesis") != self.genesis or
                    coverage.get("bestblockhash") != tip or coverage.get("height") != head["head_height"]):
                return None
            self._coverage_cache = coverage
            return coverage

    def _append_pending_work(self, view, payload, head):
        state = view["state"]
        leases = state.get("leases")
        total = state.get("active_lease_count")
        _wire(type(leases) is list and _uint(total, 1 << 31) and len(leases) <= payload["limit"],
              "bounded Core ticket page")
        rows = self.audit_queue.pending_work(head["head_hash"], payload.get("request_id"))
        state["active_lease_count"] = total + len(rows)
        first = max(0, payload["offset"] - total)
        remaining = payload["limit"] - len(leases)
        if not remaining or first >= len(rows):
            return
        try:
            origin, width, domain_end = (int(state[key]) for key in ("range_origin", "ticket_width", "range_limit"))
        except (KeyError, TypeError, ValueError) as error:
            raise CoreObservationError("Native range policy unavailable") from error
        _wire(0 <= origin < domain_end and width > 0, "native range policy")
        for request_id, ticket, range_hex, owner, root in rows[first:first + remaining]:
            _wire(all(_hash(value) for value in (request_id, ticket, root)) and owner in self.audit_queue.actors,
                  "gateway report identity")
            number = int(range_hex, 16)
            shown = self._ticket_rules().ticket_number(number)
            start = origin + (shown - 1) * width
            end = min(domain_end, start + width)
            _wire(start < end, "gateway work range")
            leases.append({"request": request_id, "ticket_number": str(shown), "start": str(start), "end": str(end),
                           "miner_script": owner, "report_root": root, "state": "submitted_pending_audits",
                           "source": "gateway_pending"})
            view["reports"].append({"request_id": request_id, "ticket": ticket, "report_root": root,
                                    "miner_script": owner, "state": "pending_independent_audits",
                                    "scientific_accepted": False, "source": "gateway_pending"})
            view["audits"].append({"request_id": request_id, "audited": False, "jobs": []})

    def _ticket_rules(self):
        return rules_for(self.genesis)

    def _shown_ticket(self, physical):
        return str(self._ticket_rules().ticket_number(physical))

    def _member_key(self, request, owner):
        subject = _tagged_hash("PGN/GOLD/TICKET-AUDIT/1", _id(request) + _script(owner))
        return _tagged_hash("PGN/GOLD/CERTIFIED-BATCH-REPORT/1", _id(self.genesis) + _id(subject))

    @staticmethod
    def _ticket_page_revision(assigned, pending, claims):
        """Bind adjacent pages to the same live prefix. The head covers the settled suffix."""
        import json
        prefix = (
            [tuple(row) for row in assigned],
            [(r.request, r.owner, r.identity.hex()) for _, _, r, _ in pending],
            [(row["request"], row["miner_script"], row["report_root"], row.get("state"),
              row.get("reported_time")) for row, _, _ in claims],
        )
        return sha256(json.dumps(prefix, separators=(",", ":")).encode("ascii")).hexdigest()

    def _submitted_rows(self, head, exclude, exact, claims):
        """Show receipt of the signed report during its hour, separately from any inclusion or audit."""
        import json
        from gold_audit_proof import GoldReport
        from self_reservations import SKEW, SelfReservation
        service = getattr(self, "self_reservations", None)
        reports = getattr(self.gold_settlement, "recent_reports", None)
        if service is None or reports is None or not rules_for(self.genesis).report_audits_from:
            return []
        now = int(time())
        placed = {(l["request"], l["miner_script"]): l for l, _, _ in claims}
        undated = [request for (request, _), lease in placed.items()
                   if lease.get("ticket_in_block") and "deadline_time" not in lease]
        sql = """SELECT r.request_id,r.actor_script,r.range_hex,r.round,r.count_root,
                         r.scientific_root,a.proof,t.received,t.report_root
                 FROM compact_gold_report_display_times t
                 JOIN compact_gold_reports r USING(genesis,request_id)
                 JOIN compact_gold_assignments a USING(genesis,request_id)
                 WHERE t.genesis=? AND t.actor=r.actor_script AND """
        # Receipt is on our clock. Include the whole signed hour of a
        # neighbour already accepted by SelfReservationStore, even if ahead.
        args = (self.genesis, now - reserved_seconds(self.genesis, now) - SKEW)
        query = sql + "t.received>?"
        if undated:
            # Even after E, a confirmed member keeps its own signed dates.
            query += " UNION ALL " + sql + "t.received<=? AND t.request_id IN (SELECT value FROM json_each(?))"
            args += (*args, json.dumps(undated))
        try:
            with closing(sqlite3.connect(reports.database, timeout=.2)) as db:
                records = db.execute(query + " ORDER BY 8 DESC,1,2", args).fetchall()
        except sqlite3.Error:
            return []
        rows = []
        shown = {(request, owner) for request, owner, _ in exclude}
        for request, owner, number, rnd, count, science, proof, received, root in records:
            try:
                physical = int(number, 16)
                if (request, owner) in shown:
                    continue
                report = GoldReport(self.genesis, request, physical, rnd, owner, count, science)
                if report.identity[::-1].hex() != root:
                    continue
                key = self._member_key(request, owner)
                if exact not in (None, request, key):
                    continue
                piece = SelfReservation.from_lease(self.genesis, request, physical, owner, proof)
                if not piece.issued - SKEW <= received < piece.deadline or received > now:
                    continue
            except (TypeError, ValueError, IndexError, OverflowError):
                continue
            dates = dict(deadline_time=piece.deadline, issued_time=piece.issued, issued_time_source="issuer_wall",
                         deadline_clock="issuer_time", compute_deadline_source="issuer_hour")
            located = placed.get((request, owner))
            if located is not None:
                if (located.get("ticket_in_block") and "deadline_time" not in located
                        and located.get("report_root") == root and located.get("ticket_number") == self._shown_ticket(physical)):
                    located.update(dates)
                continue
            if now >= piece.deadline or (exact is not None and claims):
                continue
            display = exact or key
            lease = dict(request=display, ticket_request=request, miner_script=owner, report_root=root,
                         ticket_number=self._shown_ticket(physical), state="report_submitted", source="gateway_pending",
                         report_staged=True, reported_time=received, **dates)
            evidence = dict(request_id=display, report_root=root, miner_script=owner,
                            scientific_accepted=False, source="gateway_pending")
            rows.append((physical, lease, evidence))
            shown.add((request, owner))
        if not rows:
            return []
        try:
            observed = service.window(display_only=True)
            if observed is None or observed[0] != head["head_hash"]:
                return []
            available = set(observed[2])
            missing = {n for n, _, _ in rows} - available
            if missing:
                available.update(service.open_ranges(observed, *missing))
        except (sqlite3.Error, CoreObservationError, CoreRpcError):
            return []
        return [(lease, evidence, None) for n, lease, evidence in rows if n in available]

    def _own_placed_rows(self, head, exclude, request_id):
        """Reports verified locally or from a peer on this exact head, before settlement.

        These rows are display-only. They never enter pending_work or reserve any ticket or audit.
        """
        service = getattr(self, "open_audits", None)
        read = getattr(service, "own_members_for_display", None)
        if read is None:
            return []
        members = {(request, row[1]): (row, None) for request, row in read(head["head_hash"]).items()}
        relayed = getattr(service, "relayed_members_for_display", None)
        if relayed is not None:
            members.update(relayed(head["head_hash"]))
        rounds = getattr(service, "autonomous", None)
        if rounds is not None:
            members.update(rounds.members_for_display(head["head_hash"]))
        rows = []
        for (request, _), (member, deadline) in members.items():
            number, owner, root, block, height, draw = member
            # Same native key as EarlyReportAuditKey(chain, TicketAuditSubject(request, owner)).
            # This is distinct from the off-chain dialogue's subject.
            key = self._member_key(request, owner)
            if (request, owner, root) in exclude or request_id not in (None, request, key):
                continue
            start, end = draw.get("start"), draw.get("end")
            if (type(start) is not str or type(end) is not str or not DECIMAL.fullmatch(start)
                    or not DECIMAL.fullmatch(end) or int(start) >= int(end)
                    or type(height) is not int or not 0 < height <= head["head_height"]):
                continue
            lease = dict(request=request, ticket_number=self._shown_ticket(number), start=start, end=end,
                         miner_script=owner, report_root=root, state="submitted_pending_audits",
                         ticket_in_block=True, source="gateway_pending")
            if deadline is not None:
                lease.update(deadline_time=deadline, deadline_clock="issuer_time",
                             issued_time=deadline - reserved_seconds_until(self.genesis, deadline),
                             issued_time_source="issuer_wall",
                             compute_deadline_source="issuer_hour")
            report = dict(request_id=key, ticket_request=request, report_root=root, miner_script=owner,
                          scientific_accepted=False, source="gateway_pending", commitment_height=height,
                          commitment_block=block)
            audit = dict(request_id=key, audited=False, jobs=[])  # orange until a miner takes an audit
            rows.append((lease, report, audit))
        return sorted(rows, key=lambda row: (-row[1]["commitment_height"], row[0]["request"], row[0]["miner_script"]))

    @staticmethod
    def _ticket_display_keys(view, exact):
        """Keep ticket leases, reports and audits one-to-one on the public page.

        Core returns an ordinary member's physical request on the lease, but
        its owner-specific audit key on both evidence rows. Qt requires unique
        row IDs and an exact lookup must echo the requested key. Keep both
        names on the lease and only project after the signed times are read.
        """
        leases = {(r.get("request"), r.get("miner_script"), r.get("report_root")): r
                  for r in view["state"]["leases"]}
        audits = {a.get("request_id"): a for a in view["audits"]}
        for report in view["reports"]:
            request = report.get("ticket_request")
            if not request:
                continue
            key, owner, root = report["request_id"], report["miner_script"], report["report_root"]
            lease = leases.get((request, owner, root))
            audit = audits.get(key)
            _wire(lease is not None and audit is not None and audit.get("certified_owner", owner) == owner
                  and audit.get("certified_report", root) == root, "owned ticket evidence")
            display = request if exact == request else key
            lease.update(request=display, ticket_request=request, audit_request=key)
            report.update(request_id=display, audit_request=key)
            audit.update(request_id=display, miner_script=owner, report_root=root, audit_request=key)

    def _chain_claim_rows(self, head, exclude):
        """Golds claimed in the chain and still waiting for their audits, newest first, read by every full node
        from its own Core (chain_gold_claims): [(lease, report, audit)]. Core's page lists only audited Golds:
        3 rows for 80 Gold blocks on 9 Dec 2026. A failed read leaves the table as Core gives it."""
        if getattr(self, "_chain_claims", None) is None:
            self._chain_claims = ChainGoldClaims(self._call, self._shown_ticket)
        try:
            claims = self._chain_claims.pending(head, set(exclude))
        except (CoreRpcError, CoreObservationError, HeadChanged, KeyError, IndexError, TypeError, ValueError):
            return []
        rows = []
        service, now = getattr(self, "open_audits", None), int(time())
        for row in claims:
            draw = row["draw"]
            request, root, owner = draw.get("request_id"), draw.get("report_id"), draw.get("owner")
            start, end = str(draw.get("start", "")), str(draw.get("end", ""))
            if (not _hash(request) or not _hash(root) or not isinstance(owner, str) or not SCRIPT.fullmatch(owner)
                    or not DECIMAL.fullmatch(start) or not DECIMAL.fullmatch(end) or int(start) >= int(end)
                    or not 0 < row["height"] <= head["head_height"]):
                continue
            deadline = row.get("deadline")
            answers = []
            if service is not None:
                try:
                    _, answers = service.answer_progress(request)
                except Exception:  # a display read never stops the table
                    answers = []
            lease = dict(request=request, ticket_number=self._shown_ticket(row["range"]), start=start, end=end,
                         miner_script=owner, report_root=root, state="submitted_pending_audits",
                         ticket_in_block=True, source="chain_claim")
            if type(deadline) is int and deadline > ONE_HOUR:
                # E, signed in the claim's lease: every node shows the same hour (Alex, 10 Dec 2026).
                lease.update(deadline_time=deadline, deadline_clock="issuer_time",
                             issued_time=deadline - reserved_seconds_until(self.genesis, deadline),
                             issued_time_source="issuer_wall", compute_deadline_source="issuer_hour")
            rows.append((lease,
                         dict(request_id=request, report_root=root, miner_script=owner, block=row["block"],
                              height=row["height"], scientific_accepted=False, source="chain_claim"),
                         dict(request_id=request, audited=False,
                              jobs=_claim_audit_jobs(draw, row["height"], deadline, answers, now))))
        return rows

    def _show_autonomous_audits(self, view):
        """The audits of the reports whose block carries their deposits: the answers given so far, and the audits
        that failed (Alex, 16 Dec 2026: a failed audit must be seen). Every node reads the same signed answers."""
        rounds = getattr(getattr(self, "open_audits", None), "autonomous", None)
        if rounds is None:
            return
        audits = {row.get("request_id"): row for row in view["audits"]}
        # A ticket without a Gold is audited under a key of its own: its row still carries the ticket's request
        # here (_ticket_display_keys renames it after), so the audit is found through the report.
        audit_keys = {(row.get("ticket_request"), row.get("miner_script"), row.get("report_root")): row.get("request_id")
                      for row in view["reports"] if row.get("ticket_request")}
        for lease in view["state"]["leases"]:
            if (lease.get("state") == "report_submitted" and lease.get("report_staged") is True
                    and lease.get("request") not in audits):
                # Audited before its block (Alex, 16 Dec 2026): taken = violet, answered = blue.
                jobs = rounds.prior_audit_jobs(lease.get("ticket_request", lease.get("request")))
                if jobs:
                    row = dict(request_id=lease.get("request"), audited=False, jobs=jobs)
                    view["audits"].append(row)
                    audits[row["request_id"]] = row
                continue
            identity = lease.get("request"), lease.get("miner_script"), lease.get("report_root")
            audit = audits.get(audit_keys.get(identity, lease.get("request")))
            if lease.get("state") != "submitted_pending_audits" or audit is None or audit.get("audited") is not False:
                continue
            jobs = rounds.audit_jobs(lease.get("ticket_request", lease.get("request")), lease.get("miner_script"),
                                     lease.get("report_root"), audit.get("jobs") or [])
            if jobs is None:
                # Not handed out by this node: the chain's draw is no assignment. Only answers stay (Alex, 17 Dec
                # 2026: violet only once a miner took the audit, otherwise orange).
                jobs = [job for job in audit.get("jobs") or [] if job.get("state") != "assigned"]
            audit["jobs"] = jobs

    def _append_chain_claims(self, view, rows, count):
        """This page's share of the claimed Golds (placed by work_view, which shifted Core's page by all of
        them), before Core's audited Golds; the total counts every one so the pages follow each other."""
        state = view["state"]
        def identity(lease):
            return lease.get("request"), lease.get("miner_script"), lease.get("report_root")
        present = {identity(lease) for lease in state["leases"]}
        rows = [row for row in rows if identity(row[0]) not in present]
        leases = [lease for lease, _, _ in rows]
        for lease in leases:
            if lease.get("report_staged"):
                start, end = self._public_range(state, int(lease["ticket_number"]))
                lease.update(start=str(start), end=str(end))
        reports = [report for _, report, _ in rows]
        audits = [audit for _, _, audit in rows if audit is not None]
        if _uint(state.get("active_lease_count"), 1 << 31):
            state["active_lease_count"] += count  # on every page, even one without a claimed Gold
        state["leases"] = leases + state["leases"]
        view["reports"] = reports + view["reports"]
        view["audits"] = audits + view["audits"]

    def _place_reports_on_gold_blocks(self, view):
        """Each Gold's report was committed in its own Gold block, which dates its row in tab 02. Core gives an
        audited Gold the block where its audits settled, so Golds settled together all showed the same time
        (Alex, 9 Dec 2026, 20 h 45), and a claimed Gold had no commitment at all."""
        claims = getattr(self, "_chain_claims", None)
        if claims is None:
            return
        state = view["state"]
        if not hasattr(claims, "scoped_blocks"):
            return
        blocks = claims.scoped_blocks(state.get("bestblockhash"), state.get("height"))
        if not blocks:
            return
        tickets = {lease.get("request"): lease for lease in state["leases"]}
        for report in view["reports"]:
            if ("ticket_request" in report or
                    (report.get("gold") is not True and report.get("source") != "chain_claim")):
                continue
            request = report.get("request_id")
            lease = tickets.get(request)
            root, owner = report.get("report_root"), report.get("miner_script")
            if (not lease or not isinstance(root, str) or not isinstance(owner, str)
                    or (lease.get("report_root"), lease.get("miner_script")) != (root, owner)):
                continue
            found = blocks.get((str(lease.get("ticket_number")), request, root, owner))
            if found is not None:
                report["commitment_height"], report["commitment_block"] = found

    def _append_compact_pending_work(self, view, rows, pending_count):
        state = view["state"]
        leases = state.get("leases")
        total = state.get("active_lease_count")
        _wire(type(leases) is list and _uint(total,1<<31),
              "bounded Gold ticket page")
        state["active_lease_count"] = total + pending_count
        if not rows:
            return
        try:
            origin,width,limit = (int(state[key]) for key in ("range_origin","ticket_width","range_limit"))
        except (KeyError,ValueError,TypeError) as error:
            raise CoreObservationError("Native range policy unavailable") from error
        _wire(0<=origin<limit and width>0,"native range policy")
        jobs = self._compact_public_slots(rows)
        broker = self.early_audit_challenges
        report_deadlines = (broker.store.report_deadlines(self.genesis, [report.request for _, _, report, _ in rows])
                            if broker is not None else {})
        in_block = (broker.store.reports_in_block(self.genesis, [report.request for _, _, report, _ in rows])
                    if broker is not None else set())
        closed = (broker.store.reports_in_block(self.genesis, sorted(in_block),
                                                closed_before=time() - FINAL_RECEIPT_GRACE_SECONDS)
                  if broker is not None else set())
        verified = self._verified_receipt_auditors(rows)
        pending_leases, pending_reports, pending_audits = [], [], []
        for block,height,report,ready in rows:
            number = self._ticket_rules().ticket_number(report.range_number)
            start = origin + (number-1)*width
            end = min(limit,start+width)
            _wire(start<end,"compact Gold range")
            root = report.identity[::-1].hex()
            report_jobs = jobs[report.request]
            lease = dict(request=report.request,ticket_number=str(number),start=str(start),end=str(end),
                         miner_script=report.owner,report_root=root,
                         state="audits_passed" if ready else "submitted_pending_audits", source="gateway_pending")
            if ready:
                if broker is not None:
                    report_jobs = [dict(slot=slot, actor=actor, state="passed", issued=height)
                                   for slot, actor in enumerate(verified.get(report.request, ()))]
                else:
                    report_jobs = [{**job, "state": "passed", "expired": False} for job in report_jobs
                                   if job["state"] == "committed"]
            else:
                active = [job["deadline_time"] for job in report_jobs
                          if job["state"] == "assigned" and not job["expired"]]
                report_deadline = report_deadlines.get(report.request)
                if report_deadline is not None:
                    lease.update(audit_deadline_time=report_deadline)
                elif active:
                    lease.update(audit_deadline_time=min(active))
                if report.request in closed:
                    # A day past its hour, its miner never filed the final receipt: the screen shows "Closed".
                    lease.update(ticket_closed=True)
                elif report.request in in_block:
                    # Past its hour, its other Golds are still audited: the screen shows "In a block".
                    lease.update(ticket_in_block=True)
            pending_leases.append(lease)
            observation = dict(request_id=report.request, report_root=root, miner_script=report.owner,
                               scientific_accepted=False, source="gateway_pending")
            if self.early_audit_challenges is None:
                observation.update(commitment_height=height, commitment_block=block)
            else:
                observation.update(challenge_anchor=block, challenge_height=height)
            pending_reports.append(observation)
            pending_audits.append(dict(request_id=report.request,audited=ready,jobs=report_jobs))
        state["leases"] = pending_leases + leases
        view["reports"] = pending_reports + view["reports"]
        view["audits"] = pending_audits + view["audits"]

    def _own_reservation_rows(self, now, head=None):
        """Live winning reservations learned locally or from peers, without a known report.

        Robert, 11 Dec 2026: a miner that had not found a Gold yet saw none of its tickets, because the page
        listed only an issuer's tickets. Each row is (request, owner, range, issue time), as live_unreported, then the
        number of the card, signed in the reservation (Alex, 25 Dec 2026: a second card of a miner read "Reserved").
        """
        assignments = self.ticket_assignments
        if not rules_for(self.genesis).self_reservation or assignments is None:
            return []
        try:
            store, signer = assignments.self_store(self.genesis), assignments.self_signer(self.genesis)
            if store is None or signer is None:
                return []
            pieces = list(store.live(now).values())
            # A piece stays stored until its owner's next one or its hour: once its range is reported here
            # (rule 6) or claimed in the chain (it left the window), it is no longer held (review of c912007).
            spent = store.spent(signer.script) if pieces else set()
            service = getattr(self, "self_reservations", None)
            observed = service.window(display_only=True) if pieces and service is not None else None
            if observed is None or (head is not None and observed[0] != head["head_hash"]):
                return []
            # The rule the miner uses: on a chain whose window follows the highest Gold, a free range
            # leaves the drawing list while its ticket is still valid; Core says if it is (open_ranges).
            # Only the local piece gets priority. The normal bounded admission
            # cache covers the other reservations kept here.
            window = service.open_ranges(observed, *(p.range for p in pieces if p.owner == signer.script))
            pieces = [p for p in pieces if p.range not in spent and p.range in window]
            placed = getattr(self.gold_settlement.batches, "placed_reservations", None)
            included = placed(pieces, head["head_height"]) if placed and head is not None else set()
        except (AttributeError, sqlite3.Error, CoreRpcError, CoreObservationError):
            return []
        return sorted(((p.request, p.owner, p.range, p.issued, p.worker) for p in pieces if p.request not in included),
                      key=lambda row: (-row[3], row[0], row[1]))

    def _time_own_reservations(self, view, rows):
        """The hour of an own reservation is signed in it: its issue, and E. Nothing moves it. So is its card."""
        signed = {(request, owner): (issued, worker) for request, owner, _, issued, worker in rows}
        for lease in view["state"].get("leases", ()):
            if lease.get("state") != "assigned" or lease.get("source") != "gateway_pending":
                continue
            issued, worker = signed.get((lease.get("request"), lease.get("miner_script")), (None, None))
            if type(issued) is int and issued > 0:
                lease.update(worker=worker, issued_time=issued, issued_time_source="issuer_wall", deadline_clock="issuer_time",
                             deadline_time=issued + reserved_seconds(self.genesis, issued),
                             compute_deadline_source="issuer_hour")

    @staticmethod
    def _public_range(state, number):
        """The interval of a shown ticket number: numbers follow the places from range_origin."""
        try:
            origin, width, limit = (int(state[key]) for key in ("range_origin", "ticket_width", "range_limit"))
        except (KeyError, ValueError, TypeError) as error:
            raise CoreObservationError("Native range policy unavailable") from error
        start = origin + (number - 1) * width
        end = min(limit, start + width)
        _wire(0 <= origin <= start < end, "native range policy")
        return start, end

    def _prepend_assigned_work(self, view, rows, assigned_count):
        """Put the tickets issued here and still held without a report at the top of the page."""
        state = view["state"]
        total = state.get("active_lease_count")
        _wire(_uint(total, 1 << 31), "bounded Gold ticket page")
        state["active_lease_count"] = total + assigned_count
        if not rows:
            return
        leases = []
        for request, owner, physical, *_ in rows:
            number = self._ticket_rules().ticket_number(physical)
            start, end = self._public_range(state, number)
            _wire(_hash(request) and start < end, "issued Gold ticket range")
            leases.append(dict(request=request, ticket_number=str(number), start=str(start), end=str(end),
                               miner_script=owner, state="assigned", source="gateway_pending"))
        state["leases"] = leases + state["leases"]

    def _compact_public_slots(self, rows):
        early = self.early_audit_challenges is not None
        if early:
            scopes = [(report.request, report.identity[::-1].hex(), block) for block, _, report, _ in rows]
        else:
            seeds = {height: self._call("getblockhash", [height + 1]) for height in {row[1] for row in rows}}
            scopes = [(report.request, block, seeds[height]) for block, height, report, _ in rows]
        jobs = self.compact_audits.public_slots(scopes)
        for _, height, report, _ in rows:
            for job in jobs[report.request]:
                job["issued"] = height if early else height + 1
        return jobs

    def _verified_receipt_auditors(self, rows):
        broker = self.early_audit_challenges
        if broker is None:
            return {}
        return broker.store.receipt_auditors(self.genesis, [
            (report.request, report.identity[::-1].hex(), block)
            for block, _, report, ready in rows if ready
        ])

    def _live_audit_sample(self, head):
        tip = head["head_hash"]
        with self._audit_animation_refresh:
            cached = self._audit_animation_cache
            if cached is not None and cached[0] == tip and monotonic() < cached[1]:
                return cached[2]
            checked, pending = self.gold_settlement.batches.pending_work(head, newest_first=True)
            waiting = [row for row in pending if not row[3]]
            early = self.early_audit_challenges is not None
            ready = [row for row in pending if row[3]] if early else []
            candidates = (waiting + ready)[:64]
            verified = self._verified_receipt_auditors(candidates)
            # The relay can project every waiting scope at once on the early
            # Gold network, independently of the visualization's row budget.
            scopes = waiting + ready[:max(0,64 - len(waiting))] if early else candidates
            slots = self._compact_public_slots(scopes)
            domain = None
            if any(not slots[report.request] for _, _, report, _ in candidates):
                state = self._call("getpgnstate", [0, 1])
                _wire(type(state) is dict and state.get("bestblockhash") == tip,
                      "branch-scoped live audit ranges")
                try:
                    domain = tuple(int(state[key]) for key in ("range_origin", "ticket_width", "range_limit"))
                except (KeyError, ValueError, TypeError) as error:
                    raise CoreObservationError("Native range policy unavailable") from error
            sample = []
            for _, height, report, audited in candidates:
                jobs = slots[report.request]
                if jobs:
                    start, end = jobs[0]["start"], jobs[0]["end"]
                else:
                    origin, width, limit = domain
                    lower = origin + (self._ticket_rules().ticket_number(report.range_number) - 1) * width
                    start, end = str(lower), str(min(limit, lower + width))
                _wire(type(start) is str and type(end) is str and DECIMAL.fullmatch(start) and
                      DECIMAL.fullmatch(end) and 0 < int(start) < int(end) and
                      all(job["start"] == start and job["end"] == end for job in jobs), "live audit interval")
                if audited:
                    actors = verified.get(report.request, ())
                    if len(actors) != 2:
                        continue
                    public_jobs = [{"slot": slot, "actor": actor, "state": "passed",
                                    "expired": False, "attempt": 0, "issued": height}
                                   for slot, actor in enumerate(actors)]
                else:
                    public_jobs = [{"slot": job["slot"], "actor": job["actor"], "state": job["state"],
                                    "expired": job["expired"], "attempt": 0, "issued": job["issued"],
                                    "lease_deadline": job["deadline_time"]} for job in jobs]
                sample.append({"request_id": report.request, "start": start, "end": end,
                               "audited": audited, "jobs": public_jobs})
            open_slots = (self.compact_audits.open_early_slots([
                (report.request, report.identity[::-1].hex(), anchor) for anchor, _, report, _ in waiting
            ]) if early else None)
            value = ({"rows": sample, "truncated": len(waiting) + len(ready) > len(sample)},
                     self.gold_settlement.batches.describe_backlog(checked, pending, slots if early else None,
                                                                 open_slots=open_slots))
            self._audit_animation_cache = tip, monotonic() + 1, value
            return value

    def audit_activity(self, payload):
        if (type(payload) is not dict or set(payload) != {"head_hash", "after", "after_hash", "watched"}
                or not _hash(payload["head_hash"]) or not _uint(payload["after"], 1 << 31)
                or (payload["after"] and not _hash(payload["after_hash"]))
                or type(payload["watched"]) is not list or len(payload["watched"]) > 48
                or any(not _hash(item) for item in payload["watched"])):
            raise InvalidScope("Expected a bounded audit animation cursor at an exact head")
        head = self._ready_head(payload["head_hash"], "audit activity")
        key = (head["head_hash"], payload["after"], payload["after_hash"], tuple(payload["watched"]))
        with self._confirmed_audit_refresh:
            confirmed = self._confirmed_audit_cache.get(key)
            if confirmed is None:
                confirmed = self._call("getpgnauditactivity", [payload["after"], 64, payload["watched"]])
                _wire(type(confirmed) is dict and type(confirmed.get("state")) is dict and
                      confirmed["state"].get("genesis") == self.genesis, "native audit activity")
                if (confirmed["state"].get("height") != head["head_height"] or
                        confirmed["state"].get("bestblockhash") != head["head_hash"]):
                    raise HeadChanged("Core moved while reading audit activity")
                if payload["after"] and not confirmed.get("rebase"):
                    ancestor = (head["head_hash"] if payload["after"] == head["head_height"]
                                else self._call("getblockhash", [payload["after"]]))
                    if ancestor != payload["after_hash"]:
                        confirmed["rebase"] = True
                if len(self._confirmed_audit_cache) >= 8:
                    del self._confirmed_audit_cache[next(iter(self._confirmed_audit_cache))]
                self._confirmed_audit_cache[key] = confirmed
        view = dict(confirmed)
        if self.archive_free_gold:
            view["live_audits"], view["gateway_audit_backlog"] = self._live_audit_sample(head)
        self._ready_head(head["head_hash"], "audit activity")
        return {"schema": "PGN_LIGHT_AUDIT_ACTIVITY_V1", **head, "view": view}

    def planned_work(self, payload, *, accepted_report=None, audit_assignment=False, owned_reservation=False):
        required = {"anchor", "actor_script", "round", "head_hash"}
        quoted = type(payload) is dict and "genesis_audit_quotes" in payload
        if (type(payload) is not dict or not required.issubset(payload)
                or payload.keys() - required - {"report_root", "signature", "batch_anchor", "engine_contract",
                                                "genesis_audit_quotes", "ticket_authorization", "assigned_ticket",
                                                "work_epoch", "previous_audit_lease", "worker"}
                or ("worker" in payload and (type(payload["worker"]) is not int or not 0 <= payload["worker"] < 64
                    or "ticket_authorization" not in payload))
                or not all(_hash(payload[key]) for key in ("anchor", "head_hash"))
                or not isinstance(payload["actor_script"], str) or not SCRIPT.fullmatch(payload["actor_script"])
                or not _uint(payload["round"], 1 << 32)
                or ("report_root" in payload and not _hash(payload["report_root"]))
                or ("engine_contract" in payload and (payload["engine_contract"] is not True
                    or ("report_root" in payload or "signature" in payload) and not quoted))
                or ("batch_anchor" in payload and (not _hash(payload["batch_anchor"])
                    or "report_root" in payload or "signature" in payload))
                or ("signature" in payload and ("report_root" not in payload
                    or not isinstance(payload["signature"], str)))
                or ("ticket_authorization" in payload and (self.early_audit_challenges is None
                    or "engine_contract" not in payload or "report_root" in payload or "batch_anchor" in payload))
                or ("previous_audit_lease" in payload and (not _hash(payload["previous_audit_lease"])
                    or "ticket_authorization" not in payload or audit_assignment))
                or ("work_epoch" in payload and (not _hash(payload["work_epoch"])
                    or "ticket_authorization" not in payload or "assigned_ticket" in payload or audit_assignment))
                or (owned_reservation and (not self.archive_free_gold or "work_epoch" not in payload
                    or "previous_audit_lease" in payload))
                or (quoted and (self.initial_plan is None or payload["anchor"] != self.genesis
                    or "signature" not in payload or "batch_anchor" in payload
                    or type(payload["genesis_audit_quotes"]) is not str
                    or not 136 <= len(payload["genesis_audit_quotes"]) <= 2048))):
            raise InvalidScope("Expected the exact Gold plan and local actor")
        assignment = payload.get("assigned_ticket")
        issued_round = payload["round"]
        epoch_challenger = None
        self_piece = None
        if "assigned_ticket" in payload:
            if not self.archive_free_gold or type(assignment) is not str or not 0 < len(assignment) <= MAX_GOLD_CLAIM_HEX:
                raise InvalidScope("Expected a bounded signed ticket assignment")
            try:
                canonical_hex(assignment)
            except ValueError as error:
                raise InvalidScope("Ticket assignment is malformed") from error
            # A local round replay carries both its original proof and an authorization.
            # Keep publication, audit previews and historical lookups independent of a fresh draw.
            if ("ticket_authorization" in payload and not audit_assignment and accepted_report is None
                    and rules_for(self.genesis).report_audits_from):
                service = getattr(self, "self_reservations", None)
                if service is not None:
                    number = int.from_bytes(bytes.fromhex(assignment)[-8:], "little")
                    if service.replay_settled(payload["head_hash"], number):
                        raise RoundAlreadyAudited()
        if "work_epoch" in payload:
            observed = self._ready_head(payload["head_hash"], "Work epoch assignment")
            epoch = self.gold_lease_epoch_at(observed)
            if epoch is None or epoch.identity != payload["work_epoch"] or epoch.anchor != payload["anchor"]:
                raise HeadChanged("The Work ticket epoch changed")
            if self.ticket_assignments is None:
                raise CoreObservationError("The Work epoch issuer is unavailable on this node")
            if owned_reservation:
                issued_round, assignment = self.ticket_assignments.accept_epoch(
                    self, observed, epoch, payload["actor_script"], payload["round"],
                    payload["ticket_authorization"], owned=True)
            else:
                try:
                    epoch_challenger, _ = epoch.assignment(payload["actor_script"], payload["round"], payload["head_hash"])
                except ValueError as error:
                    raise InvalidScope("No independent issuer is available for this Work owner") from error
                issued_round, assignment = self.ticket_assignments.accept_epoch(
                    self, observed, epoch, payload["actor_script"], payload["round"], payload["ticket_authorization"])
        elif (assignment is None and "ticket_authorization" in payload and not audit_assignment
                and rules_for(self.genesis).self_reservation):
            # Issuer-free chain: this node's own identity reserves its own ticket (plan 81, step 3).
            # Nobody else is served: every full node reserves for itself.
            service = getattr(self, "self_reservations", None)
            signer = None if self.ticket_assignments is None else self.ticket_assignments.self_signer(self.genesis)
            if service is None or signer is None or payload["actor_script"] != signer.script:
                raise InvalidScope("On an issuer-free chain a node reserves only its own tickets")
            if payload["round"] != 0:
                raise InvalidScope("A self reservation has round 0")
            observed = self._ready_head(payload["head_hash"], "self reservation")
            window = service.window()
            if window is None or window[0] != observed["head_hash"] or window[1] != payload["anchor"]:
                raise HeadChanged("The self-reservation plan moved")
            # The hour of a ticket starts when its reservation is signed, and nothing moves it afterwards.
            # Only the miner holding this identity's key may start it: naming the node's script is not
            # enough (audit I7: any peer could send it over /v1/planned-work and burn the node's hour).
            authorization = payload["ticket_authorization"]
            _validate_signature(authorization)
            worker = payload.get("worker", 0)  # voie B: the card asking; its number is signed (S2)
            from self_reservations import workers_active
            if worker and not workers_active(self.genesis, int(time())):
                raise InvalidScope("Tickets per card are not active on this chain yet")
            challenge = worker_ticket_challenge(self.genesis, payload["anchor"], observed["head_hash"],
                                                signer.script, worker)
            if not signer.verify(signer.script, authorization, challenge):
                raise InvalidScope("The self reservation requires its miner's signed request")
            self_piece = service.reserve(worker=worker) if worker else service.reserve()  # worker 0: the call as before
            issued_round, assignment = 0, self_piece.lease_wire()
        elif assignment is None and self.ticket_assignments is not None and "ticket_authorization" in payload:
            observed = self._ready_head(payload["head_hash"], "open ticket assignment")
            if self.gold_lease_epoch_at(observed) is not None:
                raise CoreObservationError("The current Work epoch requires its signed ticket request")
            _, plan = self.gold_plan_at(observed)
            if payload["actor_script"] not in plan.actors:
                issued_round, assignment = self.ticket_assignments.accept(self,observed,payload["anchor"],
                    payload["actor_script"],payload["round"],payload["ticket_authorization"],
                    detect_audited=accepted_report is None and not audit_assignment)
        witness = self.initial_plan if payload["anchor"] == self.genesis and self.initial_plan else ""
        if accepted_report is not None and (not self.archive_free_gold or not _hash(accepted_report)):
            raise InvalidScope("Expected an authenticated historical Gold report block")
        publication_quote = (self.publication_quotes and accepted_report is None and not audit_assignment
                             and "engine_contract" in payload and not quoted
                             and "report_root" not in payload and "batch_anchor" not in payload)
        args = [payload["anchor"], witness, payload["actor_script"], issued_round]
        if "report_root" in payload:
            args.append(payload["report_root"])
        if "signature" in payload:
            args.append(payload["signature"])
        if "batch_anchor" in payload:
            args.extend([None, None, "", payload["batch_anchor"]])
        if "engine_contract" in payload:
            args.extend([None] * (9 - len(args)))
            args.append(True)
        if self.atomic_reads or accepted_report is not None or assignment is not None:
            args.extend([None] * (10 - len(args)))
            args.append(payload["head_hash"])
            if quoted:
                args.append(payload["genesis_audit_quotes"])
            if accepted_report is not None:
                args.extend([None] * (12 - len(args)))
                args.append(accepted_report)
            if assignment is not None:
                args.extend([None] * (13 - len(args)))
                args.append(assignment)
            if publication_quote:
                args.extend([None] * (14 - len(args)))
                args.append(True)
            quote = self._call("pgnpreviewticketlane", args)
            _wire(type(quote) is dict and quote.get("verified_head") == payload["head_hash"]
                  and (accepted_report is None or quote.get("verified_report_block") == accepted_report)
                  and _uint(quote.get("verified_height"), 1 << 31), "exact ready planned head")
            quote = dict(quote)
            head = {"genesis": self.genesis, "head_hash": quote.pop("verified_head"),
                    "head_height": quote.pop("verified_height"), "ready": True}
        else:
            head = self._ready_head(payload["head_hash"], "planned work")
            if quoted:
                args.extend([None] * (11 - len(args)))
                args.append(payload["genesis_audit_quotes"])
            quote = self._call("pgnpreviewticketlane", args)
            if self._head() != head:
                raise HeadChanged("Core moved while reading the Gold plan")
        _wire(type(quote) is dict and quote.get("genesis") == self.genesis and quote.get("anchor") == payload["anchor"]
              and all(_hash(quote.get(key)) for key in ("request_id", "ticket_id"))
              and all(isinstance(quote.get(key), str) and DECIMAL.fullmatch(quote[key])
                      for key in ("range", "start", "end"))
              and int(quote["start"]) < int(quote["end"])
              and ("report_root" not in payload or (_hash(quote.get("report_id"))
                   and isinstance(quote.get("challenge"), str)))
              and ("signature" not in payload or quote.get("signature_verified") is True)
              and ("batch_anchor" not in payload or (quote.get("batch_anchor_verified") is True
                   and _hash(quote.get("committed_report_root")))), "planned work")
        _wire("publication_quote" not in quote, "Gold publication quote encoding")
        publication_fields = quote.keys() & PUBLICATION_QUOTE_FIELDS.keys()
        if publication_quote:
            _wire(publication_fields == PUBLICATION_QUOTE_FIELDS.keys(), "Complete Gold publication quote")
            try:
                quote["publication_quote"] = validate_gold_publication_quote(
                    {field: quote.pop(key) for key, field in PUBLICATION_QUOTE_FIELDS.items()})
            except ValueError as error:
                raise CoreObservationError("Invalid native Gold publication quote") from error
        else:
            _wire(not publication_fields, "Gold publication quote scope")
        if self.archive_free_gold and "engine_contract" in payload:
            quote["gold_audit_centiles"] = self.gold_audit_centiles_at(head)
            if (self.early_audit_challenges is not None and accepted_report is None and not audit_assignment
                    and not owned_reservation and not rules_for(self.genesis).open_audits
                    and "batch_anchor" not in payload):
                # Issuer-free chains open the audit later, on the beacon after the claim: no pledge here.
                signature = payload.get("ticket_authorization")
                _validate_signature(signature)
                actor = payload["actor_script"]
                if epoch_challenger is None:
                    challenge = early_ticket_challenge(self.genesis, payload["anchor"], payload["round"],
                                                       head["head_hash"], actor)
                    if not self.early_audit_challenges.verify(actor, signature, challenge):
                        raise InvalidScope("Early audit ticket must be authorized by its assigned miner")
                if assignment is None:
                    quote["early_audit"] = self.early_audit_challenges.offer(head, quote["request_id"], actor)
                else:
                    ticket = {"anchor": payload["anchor"], "round": issued_round, "proof": assignment}
                    renewal = ticket
                    if self.ticket_assignments is not None:
                        previous_lease = payload.get("previous_audit_lease")
                        if previous_lease is not None:
                            renewal = self.ticket_assignments.certify_reissue(
                                self.genesis, quote["request_id"], ticket, previous_lease=previous_lease)
                        ticket = self.ticket_assignments.certify_reissue(self.genesis, quote["request_id"], ticket)
                        if previous_lease is None:
                            renewal = ticket
                    if "audit_reissue" in renewal:
                        quote["audit_reissue"] = {"previous_lease": renewal["previous_audit_lease"],
                                                  "signature": renewal["audit_reissue"]}
                        if payload.get("previous_audit_lease") is not None:
                            quote["audit_reissue"]["format"] = "scoped"
                    quote["early_audit"] = self.early_audit_challenges.offer(
                        head, quote["request_id"], actor, ticket=ticket, challenger=epoch_challenger)
        if assignment is not None:
            quote.update(assigned_ticket=assignment, issued_round=issued_round)
            hour_left = getattr(self.ticket_assignments, "ticket_hour_left", None)
            if self_piece is not None:
                # The hour E written and signed in the reservation itself; nothing moves it.
                if rules_for(self.genesis).report_audits_from:
                    service.require_current(head["head_hash"], self_piece)
                quote["ticket_hour_left"] = max(0, self_piece.deadline - int(time()))
            elif hour_left is not None:
                # The miner stops computing when its ticket goes back to the pool.
                left = hour_left(self.genesis, assignment)
                if left is not None:
                    quote["ticket_hour_left"] = left
            work_time = getattr(self.ticket_assignments, "lease_time_for_quote", None)
            if work_time is not None:
                accepted_time = work_time(self.genesis, assignment, head["head_hash"])
                if accepted_time is not None:
                    quote["work_lease_time"] = accepted_time
        if quoted:
            try:
                seed = genesis_audit_seed(self.genesis, quote["request_id"], payload["report_root"],
                                          payload["genesis_audit_quotes"])
            except ValueError as error:
                raise InvalidScope("Malformed signed audit quotes") from error
            _wire(quote.get("audit_seed") == seed and type(quote.get("audit_slots")) is list
                  and len(quote["audit_slots"]) == 2, "signed audit quote")
        return {"schema": "PGN_LIGHT_PLANNED_WORK_V1", **head, "work": quote}

    def _light_door(self, action, payload):
        """The two door routes of a full node that serves Light Miners (relay_self_reservations).
        Off unless this gateway carries a LightDoor: every other node answers as if the route did not exist."""
        service = getattr(self, "self_reservations", None)
        if service is None or getattr(self, "light_door", None) is None:
            raise InvalidScope("This node does not serve Light Miners")
        if action == "end":
            # The end of a lease is bound to no head (Astra): a block between a report and its end is its very case.
            if type(payload) is not dict:
                raise InvalidScope("Expected a signed lease end")
            from relay_self_reservations import DOOR_SCHEMA
            return {"schema": DOOR_SCHEMA, **self._ready_head(None, "Light Miner lease end"), "end": service.end(payload)}
        if type(payload) is not dict or not _hash(payload.get("head_hash")):
            raise InvalidScope("Expected an exact head")
        head = self._ready_head(payload["head_hash"], "Light Miner reservation")
        from relay_self_reservations import DOOR_SCHEMA
        result = service.offer(payload) if action == "offer" else service.deposit(payload)
        return {"schema": DOOR_SCHEMA, **head, action: result}

    def owned_ticket_state(self, payload):
        """Is this node's own ticket still its own, or did an earlier reservation of another miner take it?
        Read only: nothing is drawn, kept or withdrawn (light_ticket_cycle.TicketTaken)."""
        service = getattr(self, "self_reservations", None)
        if service is None:
            raise InvalidScope("This node reserves no ticket of its own")
        taken = service.ticket_lost(payload)
        return {"schema": "PGN_LIGHT_TICKET_STATE_V1", **self._ready_head(None, "ticket state"), "taken": taken}

    def self_reservation_offer(self, payload):
        return self._light_door("offer", payload)

    def self_reservation(self, payload):
        return self._light_door("reservation", payload)

    def self_reservation_end(self, payload):
        return self._light_door("end", payload)

    def planned_report(self, payload):
        if self.archive_free_gold:
            self._refuse_settled_report(payload)
            staged = self.gold_settlement.stage_report(payload)
            self._own_lease_end(payload, staged)
            return staged
        if (self.report_database is None or type(payload) is not dict or "signature" not in payload
                or "genesis_audit_quotes" in payload):
            raise InvalidScope("Signed planned report staging is unavailable")
        observation = self.planned_work(payload)
        quote = observation["work"]
        record = (self.genesis, quote["request_id"], payload["anchor"], quote["ticket_id"],
                  f"{int(quote['range']):016x}", payload["actor_script"], payload["round"],
                  payload["report_root"], quote["report_id"])
        # Commit before acknowledgement. Another valid signature over identical
        # work recovers the original row, it cannot replace a report commitment.
        try:
            with closing(sqlite3.connect(self.report_database)) as db, db:
                db.execute("""CREATE TABLE IF NOT EXISTS planned_reports (
                    genesis TEXT NOT NULL, request_id TEXT NOT NULL, anchor TEXT NOT NULL,
                    ticket_id TEXT NOT NULL, range_hex TEXT NOT NULL, actor_script TEXT NOT NULL,
                    round INTEGER NOT NULL, report_root TEXT NOT NULL, report_id TEXT NOT NULL,
                    signature TEXT NOT NULL, PRIMARY KEY (genesis, request_id))""")
                db.execute("""INSERT INTO planned_reports VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
                              ON CONFLICT (genesis, request_id) DO NOTHING""", (*record, payload["signature"]))
                staged = db.execute("""SELECT genesis, request_id, anchor, ticket_id, range_hex, actor_script,
                                              round, report_root, report_id FROM planned_reports
                                       WHERE genesis = ? AND request_id = ?""", record[:2]).fetchone()
                if staged != record:
                    raise InvalidScope("A different signed report already owns this ticket")
        except sqlite3.Error as error:
            raise CoreObservationError("Signed report storage unavailable") from error
        return {**observation, "report_staged": True}

    def _own_lease_end(self, payload, staged):
        """The report of this node's own lease is staged: end that lease (relay_self_reservations.own_report_staged)."""
        service = getattr(self, "self_reservations", None)
        work = staged.get("work") if type(staged) is dict else None
        if service is None or type(work) is not dict or type(payload.get("assigned_ticket")) is not str:
            return
        try:
            service.own_report_staged(work["request_id"], int(work["range"]), payload["actor_script"],
                                      payload["assigned_ticket"])
        except (KeyError, TypeError, ValueError):
            return

    def _refuse_settled_report(self, payload):
        """A report on a range the ledger settled, or that Core closed (most often by this very report's Gold in a
        block), is answered as audited (409): its miner stops offering it. Before, it was refused as not admitted
        and offered again until hour E (WIZZ, 17 Dec 2026: the same refusal every few seconds)."""
        service = getattr(self, "self_reservations", None)
        if (service is None or type(payload) is not dict or type(payload.get("assigned_ticket")) is not str
                or not _hash(payload.get("head_hash")) or not rules_for(self.genesis).report_audits_from):
            return
        try:
            number = int.from_bytes(bytes.fromhex(payload["assigned_ticket"])[-8:], "little")
            settled = service.replay_settled(payload["head_hash"], number)
        except (ValueError, CoreObservationError):
            return  # stage_report gives the exact refusal
        if settled:
            raise RoundAlreadyAudited()

    def prepare_report_batch(self, anchor, head_hash, *, exclude_requests=None):
        """Encode the candidate witness without a chain write or acceptance claim."""
        if self.report_database is None or not _hash(anchor) or not _hash(head_hash):
            raise InvalidScope("Expected an exact plan and batch parent")
        head = self._ready_head(head_hash, "planned report batch")
        try:
            with closing(sqlite3.connect(self.report_database)) as db:
                rows = db.execute("""SELECT request_id, range_hex, actor_script, round, report_root, signature
                                     FROM planned_reports WHERE genesis = ? AND anchor = ?
                                     ORDER BY range_hex""", (self.genesis, anchor)).fetchall()
        except sqlite3.Error as error:
            raise CoreObservationError("Signed report storage unavailable") from error
        if exclude_requests is not None:
            excluded = set(exclude_requests) | self.audit_queue.settled_snapshot([row[0] for row in rows], head_hash)
            rows = [row for row in rows if row[0] not in excluded]
            if not rows:
                return None
        if not rows:
            raise InvalidScope("No signed reports are pending for this plan")
        _, _, signer, signer_round, _, _ = rows[0]
        witness = bytearray(_id(anchor) + compact(len(rows)))
        previous = -1
        for _, range_hex, actor, round_index, root, signature in rows:
            number = int(range_hex, 16)
            if number <= previous:
                raise InvalidScope("Duplicate range in pending report batch")
            previous = number
            signed = b64decode(signature, validate=True)
            witness.extend(struct.pack("<QI", number, round_index))
            witness.extend(_script(actor))
            witness.extend(_id(root))
            witness.extend(compact(len(signed)))
            witness.extend(signed)
        domain = b"PGN_TICKET_REPORT_BATCH_V1"
        commitment = sha256(compact(len(domain)) + domain + _id(self.genesis) + _id(head_hash) + witness).hexdigest()
        plan = self.initial_plan if anchor == self.genesis and self.initial_plan else ""
        verified = self._call("pgnpreviewticketlane", [anchor, plan, signer, signer_round, None, None, witness.hex()])
        if self._head() != head:
            raise HeadChanged("Core moved while forming the planned report batch")
        _wire(type(verified) is dict and verified.get("batch_commitment") == commitment
              and verified.get("batch_count") == len(rows), "planned report batch")
        return {"anchor": anchor, "parent": head_hash, "count": len(rows), "commitment": commitment,
                "witness": bytes(witness), "signer": signer, "round": signer_round}
