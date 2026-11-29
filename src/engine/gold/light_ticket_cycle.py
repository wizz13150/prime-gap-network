"""Compute and publish Light Miner tickets with an owned engine and signer."""

from collections import deque
from concurrent.futures import ThreadPoolExecutor, wait
from contextlib import ExitStack
import json
from math import log
from random import uniform
from threading import Event
from time import monotonic, sleep

from compact_audit_worker import compact_report_path, read_state
from early_gold_count_proof import EarlyGoldCountProof
from gold_audit_dialogue import sign_report_release
from gold_audit_proof import (CountCommitment, EarlyAuditScope, EarlyGoldAudit, GoldReport, MAX_GOLD_CLAIM_HEX, MAX_GOLD_SCRIPT_BYTES,
                              publication_receipt_budget)
from gold_publication import MAX_PROOF_HEX, sign_publication
from horizon_gold_proof import build, scientific_commitment
from horizon_report_outbox import ReportOutbox
from light_work_client import (WorkConnectionError, WorkHeadChanged, WorkNotAssigned, WorkPlanChanged,
                               WorkPlanInactive, WorkServiceUnavailable)
from native_ticket_job import prepare_native_ticket
from pgn_session import atomic_bytes
from report_commitment import (MAX_REPORT_BYTES, canonical_bytes, hash_text, seal_report, validate_computed_report,
                               verify_report_reveal)
from ticket_intent import planned_report_intent


MAX_PENDING_REPORTS = 4
AUDIT_SLOTS_PER_TICKET = 3
GOLD_STARTUP_AUDIT_WAIT_SECONDS = 0.25


class LightTicketCycle:
    def __init__(self, client, *, actor, actor_script, sign, state, observe=None, on_unassigned=None,
                 count_proof_helper=None, verify=None):
        self.client = client
        self.actor = actor
        self.script = actor_script
        self.sign = sign
        self.outbox = ReportOutbox(state)
        self.observe = observe
        self.on_unassigned = on_unassigned
        self.count_proof_helper, self.verify = count_proof_helper, verify

    def _announce(self, phase, work, root=None):
        if self.observe is not None:
            self.observe(phase, work, root)

    def assigned_work(self, request_id):
        head = self._ready_head()
        assignment = self.client.ticket_work(actor=self.actor, actor_script=self.script,
                                             request_id=request_id, head_hash=head)
        job = prepare_native_ticket(assignment)
        work = {key: assignment[key] for key in ("request_id", "ticket", "start", "work_id",
                                                 "target_numerator", "target_denominator")}
        work.update(genesis=self.client.genesis, miner_script=self.script,
                    length=str(int(job["end"]) - int(job["start"])))
        return work, job

    def compute(self, request_id, run_job):
        """Run the owned worker and durably hand off the complete report."""
        work, job = self.assigned_work(request_id)
        self._announce("computing", work)
        computed = run_job(job)
        body = validate_computed_report(computed, work)
        if body["policy_sha256"] != job["threshold_policy"]["sha256"]:
            raise ValueError("Engine used a different threshold policy")
        entry = self.outbox.put(work, computed)
        self._announce("computed", work, entry["report_root"])
        return entry

    def stage_planned(self, anchor, round_index, run_job):
        """Compute once and stage the same signed commitment after a restart."""
        assignment = self.client.observe_planned_work(anchor, self.script, round_index, engine_contract=True)
        work, root = self.compute_planned(assignment, run_job)
        return self.publish_planned(anchor, round_index, work, root)

    def compute_planned(self, assignment, run_job):
        """Seal and retain a verified planned ticket before any network publication."""
        job = prepare_native_ticket(dict(assignment, state="assigned"))
        request, ticket = assignment["request_id"], assignment["ticket"]
        work = dict(genesis=self.client.genesis, request_id=request, ticket=ticket,
                    start=job["start"], length=str(int(job["end"]) - int(job["start"])), work_id=request,
                    target_numerator=assignment["target_numerator"], target_denominator=assignment["target_denominator"])
        display_work = dict(work, range=assignment.get("range"))
        saved = self.outbox.root / "tickets" / ticket / "network-report.json"
        retained = saved.is_file()
        if retained:
            sealed, body = self._retained_report(ticket)
        else:
            self._announce("computing", display_work)
            computed = run_job(job)
            sealed = seal_report(computed, work)
            body = sealed["body"]
        if (any(body[key] != work[key] for key in ("genesis", "request_id", "ticket"))
                or body["issue_context"] != request
                or body["computed"]["start"] != job["start"] or body["computed"]["end"] != job["end"]
                or body["computed"]["policy_sha256"] != job["threshold_policy"]["sha256"]):
            raise ValueError("Retained planned report differs from its engine contract")
        if not retained:
            saved.parent.mkdir(parents=True, exist_ok=True)
            try:
                atomic_bytes(saved, canonical_bytes(sealed) + b"\n", replace=False)
            except FileExistsError:
                # Reuse the nonce of the report published by the first writer.
                committed, committed_body = self._retained_report(ticket)
                if committed_body != {**body, "commitment_nonce": committed_body["commitment_nonce"]}:
                    raise ValueError("Concurrent computation differs from the retained planned report")
                sealed = committed
        root = sealed["report_root"]
        self._announce("computed", display_work, root)
        if "early_audit" in assignment:
            display_work["early_audit"] = assignment["early_audit"]
        if "assigned_ticket" in assignment:
            display_work.update(assigned_ticket=assignment["assigned_ticket"], issued_round=assignment["issued_round"])
        return display_work, root

    def publish_planned(self, anchor, round_index, work, root, *, announce=True):
        request, ticket = work["request_id"], work["ticket"]
        intent = planned_report_intent(self.client.genesis, anchor, int(work["range"]), root, self.script)
        signature = self.sign(intent.challenge)

        def stage():
            head = self._ready_head()
            return self.client.planned_work(anchor, self.script, round_index, head, report_root=root,
                                            signature=signature, stage_report=True)

        try:
            receipt = stage()
        except WorkServiceUnavailable:
            receipt = stage()
        if receipt["request_id"] != request or receipt["ticket"] != ticket:
            raise WorkConnectionError("Planned report receipt differs from the local computation")
        if announce:
            self._announce("staged", work, root)
        return {"request_id": request, "report_root": root, "report_id": receipt["report_id"]}

    def stream_gold_plans(self, initial_anchor, first_round, run_job, stopping, *, audit_handoff, publish_report,
                          observe_plan=None):
        idle = 1.0
        waiting_on = None
        while not stopping():
            try:
                status = self.client.status()
                if not status["ready"] or "ticket_plan" not in status:
                    raise WorkServiceUnavailable("The active Gold ticket plan is unavailable")
                if observe_plan is not None:
                    observe_plan(status)
                anchor = status["ticket_plan"]["anchor"]
                self.stream_planned(anchor, first_round if anchor == initial_anchor else 0, run_job, stopping,
                                    audit_handoff=audit_handoff, publish_report=publish_report, follow_gold_plan=True,
                                    round_limit=status.get("ticket_work_rounds", status.get("ticket_plan_rounds")),
                                    observe_plan=observe_plan)
                idle = 1.0
                waiting_on = None
                continue
            except WorkPlanChanged:
                idle = 1.0
                waiting_on = None
                continue
            except WorkNotAssigned as error:
                # Absence from the current roster affects tickets only. A
                # registered signer can still serve the live audit backlog.
                deadline = monotonic() + 0.5
                try:
                    audit = audit_handoff.prepare_until(lambda: stopping() or monotonic() >= deadline)
                except WorkServiceUnavailable:
                    audit = None
                if audit is not None and not stopping():
                    audit_handoff.compute(audit)
                    idle = 1.0
                    waiting_on = None
                    continue
                if self.on_unassigned is not None and waiting_on != anchor and not stopping():
                    self.on_unassigned(str(error))
                    waiting_on = anchor
            except WorkServiceUnavailable:
                pass
            until = monotonic() + idle * uniform(0.85, 1.15)
            idle = min(60.0, idle * 2)
            while not stopping():
                remaining = until - monotonic()
                if remaining <= 0:
                    break
                sleep(min(0.25, remaining))

    def stream_planned(self, anchor, first_round, run_job, stopping, *, audit_handoff=None, publish_report=None,
                       follow_gold_plan=False, round_limit=None, observe_plan=None):
        """Prepare the next ticket and publish retained work while the GPU is busy."""
        name = (f"planned-work-cursor-{anchor}.json" if follow_gold_plan and anchor != self.client.genesis
                else "planned-work-cursor.json")
        cursor = self.outbox.root / name
        identity = {"genesis": self.client.genesis, "anchor": anchor, "actor": self.script}
        round_index = first_round
        if cursor.is_file():
            with cursor.open("rb") as stream:
                saved = json.loads(stream.read(4097))
            if any(saved.get(key) != value for key, value in identity.items()):
                raise ValueError("Planned work cursor belongs to a different lane")
            round_index = saved["round"]
        if type(round_index) is not int or not first_round <= round_index < 2**32:
            raise ValueError("Invalid planned work cursor")
        if round_limit is not None and round_index >= round_limit:
            raise WorkNotAssigned(f"All {round_limit} rounds are finished. Waiting for the next Gold plan")
        if publish_report is None:
            publish_report = self.publish_planned

        plan_requirement = {"require_active_gold_plan": True} if follow_gold_plan else {}
        if follow_gold_plan:
            plan_requirement["ticket_signer"] = self.sign

        def observe(number):
            return self.client.observe_planned_work(anchor, self.script, number, include_head=True,
                                                    engine_contract=True, **plan_requirement)

        def publish(previous, number, work, root):
            if previous is not None:
                previous.result()
            try:
                publish_report(anchor, number, work, root, announce=False)
            except WorkPlanInactive as error:
                if not follow_gold_plan:
                    raise
                raise WorkPlanChanged("The ticket finished after its plan closed") from error
            atomic_bytes(cursor, canonical_bytes({**identity, "round": number + 1}) + b"\n")

        with (
            ThreadPoolExecutor(max_workers=2 if audit_handoff else 1) as network,
            ThreadPoolExecutor(max_workers=1) as publisher,
            ExitStack() as lifetime,
        ):
            audit_cancelled = Event()
            lifetime.callback(audit_cancelled.set)
            pending = deque()
            prepared_audit = None
            if stopping():
                return
            _, assignment = observe(round_index)
            def prefetch_audits():
                return network.submit(audit_handoff.prepare_audits,
                    lambda: audit_cancelled.is_set() or stopping(), AUDIT_SLOTS_PER_TICKET)
            def run_prepared_audits():
                nonlocal prepared_audit
                if prepared_audit is None or not prepared_audit.done():
                    return
                prepared = prepared_audit.result()
                prepared_audit = None
                for audit in prepared:
                    if stopping():
                        break
                    audit_handoff.compute(audit)
                if prepared and not stopping():
                    prepared_audit = prefetch_audits()

            first_gold_search = follow_gold_plan
            while not stopping():
                next_round = round_index + 1
                following = (network.submit(observe, next_round)
                             if round_limit is None or next_round < round_limit else None)
                if audit_handoff and prepared_audit is None:
                    prepared_audit = prefetch_audits()
                if follow_gold_plan:
                    if first_gold_search and prepared_audit is not None:
                        # Start promptly even when the gateway is still preparing audits.
                        wait((prepared_audit,), timeout=GOLD_STARTUP_AUDIT_WAIT_SECONDS)
                    # Consume at most one batch per Gold ticket. The next batch
                    # may be prepared during the search and belongs to the next cycle.
                    run_prepared_audits()
                first_gold_search = False
                if stopping():
                    break
                work, root = self.compute_planned(assignment, run_job)
                previous = pending[-1] if pending else None
                pending.append(publisher.submit(publish, previous, round_index, work, root))
                round_index += 1
                if stopping():
                    break
                if not follow_gold_plan:
                    run_prepared_audits()
                # Signed receipts advance the cursor in order. Computed reports
                # stay on disk if publication fails or the worker stops.
                while pending and (pending[0].done() or len(pending) >= MAX_PENDING_REPORTS):
                    pending.popleft().result()
                if following is None:
                    break
                try:
                    observed_head, assignment = following.result()
                    if follow_gold_plan:
                        status = self.client.status()
                        if not status["ready"] or "ticket_plan" not in status:
                            raise WorkServiceUnavailable("The active Gold ticket plan is unavailable")
                        if observe_plan is not None:
                            observe_plan(status)
                        if status["ticket_plan"]["anchor"] != anchor:
                            break
                        current_head = status["head_hash"]
                    else:
                        current_head = self._ready_head()
                    if observed_head != current_head:
                        _, assignment = observe(round_index)
                except WorkPlanChanged:
                    break
                except WorkServiceUnavailable:
                    if follow_gold_plan:
                        raise
                    _, assignment = observe(round_index)
            for publication in pending:
                publication.result()

    def release_genesis(self, parent, work, root, assigned_auditors, verify):
        """Open a retained report after both verified slot commitments."""
        request = work["request_id"]
        view = self.client.planned_audit_state(parent, request)
        batch_anchor = view.get("batch_anchor")
        if (batch_anchor is not None) != ("round" in work):
            raise WorkConnectionError("Gold report opening and audit dialogue disagree on batch recheck")
        options = {}
        if batch_anchor is not None:
            quote = self.client.planned_work(self.client.genesis, self.script, work["round"], parent,
                                             batch_anchor=batch_anchor, engine_contract=True)
            if (quote.get("batch_anchor_verified") is not True or quote.get("self_recheck_permitted") is not True
                    or quote.get("audit_seed") in (None, "0" * 64) or quote.get("audit_slots") is None
                    or quote.get("request_id") != request or quote.get("ticket") != work["ticket"]
                    or quote.get("committed_report_root") != root):
                raise WorkConnectionError("Report opening requires the verified owner batch and audit seed")
            assigned_auditors = (self.script, self.script)
            options["batch_anchor"] = batch_anchor
        if view["released"]:
            return True
        if view["release_id"] is None:
            return False
        _, body = self._retained_report(work["ticket"], root)
        if body["genesis"] != self.client.genesis or body["request_id"] != request:
            raise ValueError("Retained report differs from the signed Gold audit scope")
        release_path = self.outbox.root / "tickets" / work["ticket"] / "gold-report-release.json"
        scope = dict(parent=parent, request=request, root=root, release_id=view["release_id"], **options)
        saved = None
        if release_path.is_file():
            with release_path.open("rb") as stream:
                saved = json.loads(stream.read(140001))
            if saved.get("scope") != scope:
                saved = None
        if saved is None:
            message = sign_report_release(self.client.genesis, parent, request, root, self.script, canonical_bytes(body),
                                          assigned_auditors, view, self.sign, verify, **options)
            saved = {"scope": scope, "message": message}
            atomic_bytes(release_path, canonical_bytes(saved) + b"\n")
        message = saved["message"]
        if message["body"] != canonical_bytes(body).hex():
            raise ValueError("Retained release differs from the disclosed Gold report")
        self.client.submit_planned_audit_message(parent, request, "release", 0, message, **options)
        return True

    def publish_genesis(self, parent, work, builder):
        """Sign one eligible reported gap and durably retain its exact submission."""
        pending = self.outbox.root / "gold-pending-publication.json"
        if pending.is_file():
            return self._recover_genesis_publication(pending)
        request, ticket, root = (hash_text(work[key]) for key in ("request_id", "ticket", "report_root"))
        sealed, report = self._retained_report(ticket, root)
        if (report["genesis"] != self.client.genesis or report["request_id"] != request
                or report["ticket"] != ticket):
            raise ValueError("Gold queue is outside the retained report scope")
        records = report["computed"]["best"]
        if not records:
            return None
        offer = self.client.planned_gold_work(parent, request)
        contract = offer["work"]
        target = int(contract["target_numerator"]) / int(contract["target_denominator"])
        best = max(records, key=lambda row: int(row["gap"]) / log(int(row["lower_prime"])))
        lower = best["lower_prime"]
        if int(best["gap"]) / log(int(lower)) < target * (1 - 1e-12):
            return None
        proof = sign_publication(contract, self.client.genesis, parent, self.script, report, lower, builder, self.sign)
        if len(proof) > MAX_PROOF_HEX:
            raise ValueError("Signed Gold proof exceeds the transport budget")
        intent = dict(genesis=self.client.genesis, actor=self.script, parent=parent, request_id=request,
                      ticket=ticket, report_root=root, commitment=offer["commitment"], proof=proof,
                      height=contract["height"], sealed_report=sealed)
        atomic_bytes(pending, canonical_bytes(intent) + b"\n")
        return self._recover_genesis_publication(pending)

    def _owned_compact_report(self, anchor, work, root, round_index, builder, body, evidence):
        request, ticket = work["request_id"], work["ticket"]
        round_index = work.get("issued_round", round_index)
        path = compact_report_path(self.outbox.root,request)
        scope = dict(genesis=self.client.genesis, request=request, ticket=ticket, owner=self.script,
                     report_root=root,anchor=anchor,range=int(work["range"]),round=round_index)
        if "assigned_ticket" in work:
            scope["assigned_ticket"] = work["assigned_ticket"]
        pledge = work.get("early_audit")
        if pledge is not None:
            if (type(pledge) is not dict or pledge.keys() != {"anchor", "challenger", "seal", "pledge"}
                    or self.count_proof_helper is None or self.verify is None):
                raise ValueError("The early Gold audit has no local proof helper or bounded pledge")
            quoted = EarlyAuditScope(self.client.genesis, pledge["anchor"], request, self.script, pledge["challenger"])
            if not self.verify(quoted.challenger, quoted.pledge(pledge["seal"]), pledge["pledge"]):
                raise ValueError("The early Gold audit pledge is not signed by its challenger")
            scope["early_pledge"] = pledge
        counts = body["computed"]["counts"]
        if path.is_file():
            state = read_state(path)
            if (any(state.get(name) != value for name, value in scope.items())
                    or state.get("early_pledge") != pledge):
                raise ValueError("Retained compact report belongs to a different ticket")
            if pledge is None:
                count_root = CountCommitment(self.client.genesis, request, counts, salts=state["salts"]).root
            else:
                count_root = EarlyGoldCountProof.create(self.count_proof_helper, counts,
                                                       retained=state["early_proof"]).count_root
            if count_root != state["count_root"]:
                raise ValueError("Local counts differ from the staged compact Gold commitment")
        else:
            scientific_root = (evidence["details_root"] if evidence is not None
                               else scientific_commitment(builder, work, body["computed"]))
            if pledge is None:
                commitment = CountCommitment(self.client.genesis, request, counts)
                state = dict(scope, count_root=commitment.root, salts=commitment.salts)
            else:
                proof = EarlyGoldCountProof.create(self.count_proof_helper, counts)
                state = dict(scope, count_root=proof.count_root, early_proof=proof.pending_state())
            state["scientific_root"] = scientific_root
            path.parent.mkdir(parents=True,exist_ok=True)
            atomic_bytes(path, canonical_bytes(state) + b"\n")
        if evidence is not None and evidence["details_root"] != state["scientific_root"]:
            raise ValueError("Gold evidence differs from the staged scientific commitment")
        return (GoldReport(self.client.genesis, request, int(work["range"]), round_index, self.script,
                           state["count_root"], state["scientific_root"], scope.get("assigned_ticket")),path,state)

    def publish_compact(self, anchor, round_index, work, root, *, builder, audit_handoff=None, announce=True):
        """Stage every report and submit an eligible Gold through the same owned signer."""
        pending = self.outbox.root / "gold-pending-publication.json"
        if pending.is_file():
            recovered = self._recover_genesis_publication(pending,audit_handoff=audit_handoff)
            if recovered is not None and recovered["request_id"] == work["request_id"]:
                return recovered
        request, ticket = (hash_text(work[key]) for key in ("request_id", "ticket"))
        sealed, body = self._retained_report(ticket, root)
        if body["genesis"] != self.client.genesis or body["request_id"] != request or body["ticket"] != ticket:
            raise ValueError("Compact Gold report differs from the local ticket")
        def merit(record):
            return int(record["gap"]) / log(int(record["lower_prime"]))
        best = max(body["computed"]["best"], key=merit, default=None)
        target = int(work["target_numerator"]) / int(work["target_denominator"])
        evidence = None
        certification_failed = False
        if best is not None and merit(best) >= target * (1 - 1e-12):
            try:
                evidence = build(builder, work, body["computed"], best["lower_prime"])
            except RuntimeError:
                certification_failed = True
        owned,path,state = self._owned_compact_report(anchor,work,root,round_index,builder,body,evidence)
        parent = self._ready_head()
        signature = self.sign(owned.challenge(parent))
        pledge = state.get("early_pledge")
        options = {}
        if pledge is not None:
            quoted = EarlyAuditScope(owned.chain, pledge["anchor"], owned.request, owned.owner, pledge["challenger"])
            acknowledgement = state.get("early_ack")
            if acknowledgement is None:
                acknowledgement = self.sign(quoted.acknowledgement(pledge["seal"], owned.identity[::-1].hex()))
                state["early_ack"] = acknowledgement
                atomic_bytes(path, canonical_bytes(state) + b"\n")
            options["early_ack"] = acknowledgement
        try:
            staged = self.client.stage_compact_report(anchor, parent, owned, signature, **options)
        except WorkServiceUnavailable:
            raise
        except WorkConnectionError:
            # A restarted worker can have a different local report for the
            # exact ticket already settled on this branch by the same owner.
            confirmed = self.client.settled_compact_report(parent, owned.request, owned.owner)
            if confirmed is None:
                raise
            return {"report_included": True, "confirmed_report": confirmed}
        if pledge is not None:
            opening = staged["early_audit"]
            EarlyGoldAudit.from_opening(owned, pledge, opening, self.verify)
            state.update(early_ack=acknowledgement, early_opening=opening)
        if state.get("staged_parent") != parent or pledge is not None:
            state["staged_parent"] = parent
            atomic_bytes(path,canonical_bytes(state)+b"\n")
        if announce:
            self._announce("staged", work, root)
        if evidence is None or staged.get("report_included") is True:
            return {**staged, "gold_proof_needs_attention": True} if certification_failed else staged
        if audit_handoff is not None:
            audit_handoff.prepare_batch(parent,owned.request)
        batch_info = self.client.planned_gold_batch(parent,owned)
        batch = batch_info["commitment"]
        claim = owned.claim(signature,batch_info["position"],batch_info["path"])
        offer = self.client.planned_gold_work(parent, owned.request, claim=claim,
                                              scientific_root=owned.scientific_root, commitment=batch)
        contract = offer["work"]
        proof = sign_publication(contract, self.client.genesis, parent, self.script, body, best["lower_prime"],
                                 builder, self.sign, evidence=evidence)
        if len(proof) > MAX_PROOF_HEX:
            raise ValueError("Signed Gold proof exceeds the transport budget")
        audit_receipts = None
        if audit_handoff is not None:
            available = publication_receipt_budget(proof, claim)
            if available:
                audit_receipts = audit_handoff.collect_batch(parent,owned.request,available)
        intent = dict(genesis=self.client.genesis, actor=self.script, parent=parent, request_id=owned.request,
                      ticket=work["ticket"], report_root=root, commitment=batch, proof=proof, height=contract["height"],
                      claim=claim, audit_receipts=audit_receipts, sealed_report=sealed)
        atomic_bytes(pending, canonical_bytes(intent) + b"\n")
        accepted = self._recover_genesis_publication(pending,audit_handoff=audit_handoff)
        if accepted is None:
            raise WorkHeadChanged("The worker needs to re-sign against the new Gold parent")
        return accepted

    def _recover_genesis_publication(self, pending, *, audit_handoff=None):
        maximum = MAX_PROOF_HEX + MAX_GOLD_CLAIM_HEX + 2 * MAX_GOLD_SCRIPT_BYTES + MAX_REPORT_BYTES + 4096
        with pending.open("rb") as stream:
            raw = stream.read(maximum + 1)
        if len(raw) > maximum:
            raise ValueError("Retained Gold publication exceeds its budget")
        intent = json.loads(raw)
        ticket = hash_text(intent["ticket"])
        if intent["genesis"] != self.client.genesis or intent["actor"] != self.script:
            raise ValueError("Retained Gold publication belongs to a different signer")
        root = hash_text(intent["report_root"])
        if "sealed_report" in intent:
            # Resume the exact report signed with this submission. The latest
            # report in the ticket folder may have been replaced independently.
            report = verify_report_reveal(intent["sealed_report"], root)
        else:
            _, report = self._retained_report(ticket, root)
        if (report["genesis"] != self.client.genesis or report["request_id"] != intent["request_id"]
                or report["ticket"] != ticket):
            raise ValueError("Retained Gold publication differs from its ticket")
        try:
            options = (dict(claim=intent["claim"], audit_receipts=intent["audit_receipts"])
                       if "claim" in intent else {})
            receipt = self.client.submit_planned_gold(intent["parent"], intent["request_id"], intent["commitment"],
                                                      intent["proof"], intent["height"], **options)
        except WorkHeadChanged:
            if "sealed_report" in intent:
                try:
                    self._retained_report(ticket, root)
                except (ValueError, FileNotFoundError) as error:
                    raise ValueError("The Gold parent changed and the signed report remains in its pending journal") from error
            pending.unlink()
            return None
        path = self.outbox.root / "tickets" / ticket / "gold-network-acceptance.json"
        atomic_bytes(path, canonical_bytes(receipt) + b"\n")
        pending.unlink()
        if audit_handoff is not None and intent.get("audit_receipts") is not None:
            audit_handoff.retire_confirmed_after_publication()
        return receipt

    def run_genesis_releases(self, stopping, assigned_auditors, verify, *, builder=None, on_gold=None):
        scan_after = 0
        queue = None
        active_parent = None
        pending = self.outbox.root / "gold-pending-publication.json"
        while not stopping.is_set():
            try:
                head = self._ready_head()
                if active_parent != head:
                    active_parent, scan_after = head, 0
                work = self.client.planned_owner_opening(self.script, head)
                if work is not None and self.release_genesis(head, work, work["report_root"], assigned_auditors, verify):
                    continue
                if builder is not None:
                    proposal = None
                    if not pending.is_file():
                        observed_queue, proposal = self.client.planned_owner_gold(self.script, head, scan_after, queue)
                        if observed_queue != queue:
                            queue, scan_after = observed_queue, 0
                    if pending.is_file() or proposal is not None:
                        receipt = self.publish_genesis(head, proposal, builder)
                        if receipt is not None and on_gold is not None:
                            on_gold(receipt)
                        if proposal is not None:
                            scan_after = proposal["cursor"]
                        continue
            except WorkServiceUnavailable:
                pass
            stopping.wait(1.0)

    def publish_next(self):
        """Publish a retained report or recover its receipt after a lost reply."""
        entry = self.outbox.next_for_publication()
        if entry is None:
            return None
        work, root = entry["work"], hash_text(entry["report_root"])
        if work["genesis"] != self.client.genesis or work["miner_script"] != self.script:
            raise ValueError("Retained report belongs to a different chain or miner")
        request, ticket = hash_text(work["request_id"]), hash_text(work["ticket"])
        sealed, body = self._retained_report(ticket, root)
        if (sealed.get("scientific_accepted") is not False or body["issue_context"] != work["work_id"]
                or any(body[key] != work[key] for key in ("genesis", "request_id", "ticket",
                                                          "target_numerator", "target_denominator"))
                or body["computed"]["start"] != work["start"]
                or int(body["computed"]["end"]) - int(work["start"]) != int(work["length"])):
            raise ValueError("Retained report differs from its issued work")
        head = self._ready_head()
        view = self.client.reconcile(self.actor, [request], head)["items"][0]
        known = view.get("report")
        if known is None:
            intent = self.client.prepare_report(head_hash=head, request_id=request, ticket=ticket,
                                                report_root=root, miner_script=self.script)
            receipt = self.client.submit_report(head_hash=head, request_id=request, report_root=root,
                                                intent=intent, signature=self.sign(intent.challenge))
            block = hash_text(receipt["block"])
        else:
            if type(known) is not dict or known.get("report_root") != root or known.get("ticket") != ticket:
                raise WorkConnectionError("Canonical report differs from the retained seal")
            block = hash_text(known.get("block"))
        if block == "0" * 64:
            raise WorkConnectionError("Report inclusion did not identify an accepted block")
        self.outbox.acknowledge(request, root)
        self._announce("staged", work, root)
        return {"block": block, "request_id": request, "report_root": root}

    def open_report(self, request):
        head = self._ready_head()
        view = self.client.reconcile(self.actor, [request], head)["items"][0]
        report = view.get("report")
        if type(report) is not dict:
            raise WorkConnectionError("The owner report is not confirmed")
        ticket, root = hash_text(report["ticket"]), hash_text(report["report_root"])
        sealed, body = self._retained_report(ticket, root)
        if (body["genesis"] != self.client.genesis or body["request_id"] != request
                or body["ticket"] != ticket or sealed.get("scientific_accepted") is not False):
            raise ValueError("Retained opening belongs to different work")
        if report["audited"]:
            return "passed"
        path = self.outbox.root / "tickets" / ticket / "owner-opening.json"
        try:
            with path.open("rb") as stream:
                raw = stream.read(2 * MAX_REPORT_BYTES + 4097)
        except FileNotFoundError:
            signed = None
        else:
            if len(raw) > 2 * MAX_REPORT_BYTES + 4096:
                raise ValueError("Retained owner opening exceeds its size limit")
            signed = json.loads(raw)
        opening = canonical_bytes(body)
        if (not signed or signed.get("head_hash") != head or signed.get("request_id") != request
                or signed.get("body") != opening.hex()):
            signed = self.client.sign_opening(actor=self.actor, actor_script=self.script, request_id=request,
                head_hash=head, slot=0, attempt=0, action="reveal_report", report_root=root, commitment=root,
                body=opening, sign=self.sign)
            atomic_bytes(path, canonical_bytes(signed) + b"\n")
        self.client.stage_opening(signed, actor_script=self.script)
        return "opening_staged"

    def _retained_report(self, ticket, root=None):
        with (self.outbox.root / "tickets" / ticket / "network-report.json").open("rb") as stream:
            raw = stream.read(MAX_REPORT_BYTES + 2)
        if len(raw) > MAX_REPORT_BYTES + 1:
            raise ValueError("Retained report exceeds its size limit")
        sealed = json.loads(raw)
        return sealed, verify_report_reveal(sealed, sealed["report_root"] if root is None else root)

    def _ready_head(self):
        status = self.client.status()
        if not status["ready"]:
            raise WorkServiceUnavailable("Gateway is synchronizing")
        return status["head_hash"]
