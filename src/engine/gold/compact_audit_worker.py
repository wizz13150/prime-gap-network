"""Schedule compact Gold audits on the same owned engine as the next ticket."""

from collections import OrderedDict
from contextlib import nullcontext
from dataclasses import dataclass
from hashlib import sha256
import json
from random import uniform
from subprocess import SubprocessError
from threading import Lock
from time import sleep

from compact_audit_dialogue import dialogue_challenge, job_id
from early_gold_count_proof import EarlyGoldCountProof
from gold_audit_proof import (CountCommitment, EarlyGoldAudit, GoldAudit, GoldReport, MAX_GOLD_SCRIPT_BYTES,
                              receipt_batch, rosette_batch, rosette_claim)
from horizon_gold_proof import build
from light_work_client import (LightWorkClient, WorkConnectionError, WorkPlanInactive, WorkReceiptRejected,
                               WorkServiceUnavailable)
from merit_policy import minimum_gap_ratio
from native_audit_partitions import native_audit_counts, prepare_native_audit
from pgn_session import atomic_bytes
from report_commitment import canonical_bytes, hash_text
from ticket_intent import _script


def compact_report_path(root, request):
    return root / "compact-audits" / f"{hash_text(request)}.json"


def read_state(path):
    with path.open("rb") as stream:
        raw = stream.read(16385)
    if len(raw) > 16384:
        raise ValueError("Active compact report exceeds its local bound")
    return json.loads(raw)


@dataclass(frozen=True)
class RemoteCompactAudit:
    audit: GoldAudit | EarlyGoldAudit
    identity: str
    lease: str
    expires_at: int
    slot: int
    salts: list | None
    work: dict


@dataclass(frozen=True)
class LocalCompactAudit:
    report: tuple
    slot: int


class CompactAuditHandoff:
    def __init__(self, cycle, run_jobs, verify, status, observe=None, *, auditors=(), rosette_builder=None):
        self.cycle, self.client = cycle, cycle.client
        self.run_jobs, self.verify, self.status, self.observe = run_jobs, verify, status, observe
        if auditors and (len(auditors) != 2 or len(set(auditors)) != 2):
            raise ValueError("Expected two distinct appointed Gold auditors")
        for auditor in auditors:
            _script(auditor)
        self.auditors = tuple(auditors)
        self.rosette_builder = rosette_builder
        self._files = Lock()
        self._announced = {}
        self._unacknowledged_answers = OrderedDict()
        self._settled_conflicts = (None, set())

    def _active(self):
        for path in sorted((self.cycle.outbox.root / "compact-audits").glob("*.json")):
            try:
                state = read_state(path)
            except FileNotFoundError:
                continue
            if (state["genesis"],state["owner"]) != (self.client.genesis,self.cycle.script):
                raise ValueError("Active compact audit belongs to another miner")
            report = GoldReport(state["genesis"],state["request"],state["range"],state["round"],state["owner"],
                                state["count_root"],state["scientific_root"],state.get("assigned_ticket"))
            if path != compact_report_path(self.cycle.outbox.root,report.request):
                raise ValueError("Active compact audit has a different request path")
            yield path,state,report

    def _inspect(self, head, *, rebind):
        observed_head, settled_conflicts = self._settled_conflicts
        if observed_head != head:
            settled_conflicts = set()
            self._settled_conflicts = (head, settled_conflicts)
        for path,state,report in self._active():
            if not state.get("staged_parent") or report.request in settled_conflicts:
                continue
            pledge = state.get("early_pledge")
            try:
                observation = self.client.observe_compact_report(
                    head, report, early_anchor=pledge["anchor"] if pledge else None)
            except WorkServiceUnavailable:
                raise
            except WorkConnectionError:
                if self.client.settled_compact_report(head, report.request, report.owner) is None:
                    raise
                # Preserve a superseded local report and recheck after a reorg.
                settled_conflicts.add(report.request)
                continue
            if pledge is not None:
                if observation.get("confirmed_report") is None:
                    yield path, state, report, state["early_opening"]
                    continue
            inclusion = observation.get("inclusion")
            if inclusion is None and observation.get("confirmed_report") is None and rebind:
                ready = self._ready(path,None,report)
                if ready is not None:
                    try:
                        # The backup Core verifies the receipt against its own chain.
                        self._share(head,report.request,ready)
                    except WorkReceiptRejected:
                        pass
                    else:
                        continue
                elif not self.auditors:
                    saved = self._retained_inclusion(path,report)
                    if saved is not None:
                        if saved["head"] == head:
                            inclusion = saved["inclusion"]
                        elif observation.get("audit_anchor_recovery") is True:
                            observation = self.client.observe_compact_report(head,report,retained=saved["inclusion"])
                            inclusion = observation.get("inclusion")
            settled = observation.get("confirmed_report") is not None or (
                inclusion is not None and "settlement" in inclusion)
            if inclusion is None and not settled:
                if rebind and (state["staged_parent"] != head or observation.get("staged_here") is False):
                    signature = self.cycle.sign(report.challenge(head))
                    try:
                        self.client.stage_compact_report(state["anchor"],head,report,signature)
                    except WorkPlanInactive:
                        # Keep the report for a possible reorg, while this plan
                        # is ineligible at the exact requested head.
                        continue
                    state["staged_parent"] = head
                    atomic_bytes(path,canonical_bytes(state)+b"\n")
                continue
            if settled:
                detailed = self.cycle.outbox.root / "tickets" / hash_text(state["ticket"]) / "network-report.json"
                if self.rosette_builder is not None:
                    try:
                        self._offer_rosettes(path, state, report, head, detailed)
                    except (ArithmeticError, KeyError, OSError, RuntimeError, TypeError, ValueError, SubprocessError):
                        self.status("Gold accepted · rosette publication will retry")
                        continue
                # Keep the active record until its private material is gone.
                with self._files:
                    detailed.unlink(missing_ok=True)
                    path.with_suffix(".receipt").unlink(missing_ok=True)
                    path.with_suffix(".partial").unlink(missing_ok=True)
                    path.with_suffix(".inclusion").unlink(missing_ok=True)
                    path.unlink(missing_ok=True)
                    self._announced.pop(report.request,None)
                continue
            if "seed" in inclusion:
                if rebind and not self.auditors:
                    current = dict(head=head,inclusion=inclusion)
                    if self._retained_inclusion(path,report) != current:
                        with self._files:
                            if path.is_file():
                                atomic_bytes(path.with_suffix(".inclusion"),canonical_bytes(current)+b"\n")
                yield path,state,report,inclusion

    @staticmethod
    def _retained_inclusion(path,report):
        try:
            saved = read_state(path.with_suffix(".inclusion"))
            inclusion = saved["inclusion"]
            if (type(inclusion) is not dict or inclusion.get("owner") != report.owner
                    or inclusion.get("count_root") != report.count_root
                    or inclusion.get("scientific_root") != report.scientific_root
                    or inclusion.get("range") != str(report.range_number) or inclusion.get("round") != report.round_index):
                return None
            for anchor in (saved["head"],inclusion["block"],inclusion["parent"],inclusion["anchor"],
                           inclusion["seed"]["block"],inclusion["seed"]["material"]):
                hash_text(anchor)
            LightWorkClient._verify_compact_report_path(report,inclusion)
        except (FileNotFoundError,KeyError,TypeError,ValueError,WorkConnectionError):
            return None
        return saved

    def _offer_rosettes(self, path, state, report, head, detailed):
        prepared = path.with_suffix(".rosettes")
        if not prepared.is_file():
            if not detailed.is_file():
                return
            _, body = self.cycle._retained_report(state["ticket"], state["report_root"])
            computed = body["computed"]
            start, end = int(computed["start"]), int(computed["end"])
            numerator, denominator = int(body["target_numerator"]), int(body["target_denominator"])
            work = dict(ticket=state["ticket"], start=str(start), length=str(end-start))
            claims = []
            opened_roots = ((state["rosette_root"], state["gold_membership_root"])
                            if state.get("gold_membership_root") is not None else None)
            for gap in computed["best"]:
                lower = gap["lower_prime"]
                prime, length = int(lower), int(gap["gap"])
                minimum = minimum_gap_ratio(prime,numerator-3*denominator,denominator)
                gold = minimum_gap_ratio(prime,numerator,denominator)
                if minimum <= length < gold:
                    evidence = build(self.rosette_builder, work, computed,lower)
                    claims.append(rosette_claim(report, dict(evidence, rosette_opened_roots=opened_roots)))
            script = rosette_batch(claims) if claims else ""
            atomic_bytes(prepared, script.encode("ascii"))
        with prepared.open("rb") as stream:
            raw = stream.read(2 * MAX_GOLD_SCRIPT_BYTES + 1)
        if len(raw) > 2 * MAX_GOLD_SCRIPT_BYTES:
            raise ValueError("Retained Gold rosette proof exceeds its bound")
        # Its compact evidence is durable before removing the full calculation.
        detailed.unlink(missing_ok=True)
        if raw:
            self.client.stage_rosette_claims(head, raw.decode("ascii"))
        prepared.unlink(missing_ok=True)

    @staticmethod
    def _scope(inclusion):
        return (inclusion["block"],inclusion["seed"]["block"])

    def _ready(self, path, inclusion, report):
        try:
            cached = read_state(path.with_suffix(".receipt"))
        except FileNotFoundError:
            return None
        scope = cached["scope"]
        if type(scope) is not list or len(scope) != 2:
            raise ValueError("Invalid retained Gold receipt scope")
        for anchor in scope:
            hash_text(anchor)
        if inclusion is not None and scope != list(self._scope(inclusion)):
            return None
        raw = bytes.fromhex(cached["entry"])
        if raw[:32] != bytes.fromhex(report.request)[::-1]:
            raise ValueError("Retained Gold receipt contains a different report")
        return raw

    def prepare_until(self, cancelled):
        prepared = self.prepare_audits(cancelled, 1)
        return prepared[0] if prepared else None

    def prepare_audits(self, cancelled, limit):
        """Prefetch distinct local audits while a native ticket is running."""
        idle = 1.0
        warned = False
        while not cancelled():
            prepared = []
            try:
                head = self.cycle._ready_head()
                remote = self._take(head)
                if remote is not None:
                    # The server returns the same outstanding lease until it
                    # is answered. The other slots can still run owned work.
                    prepared.append(remote)
                    if len(prepared) == limit:
                        return tuple(prepared)
                for planned in self._inspect(head,rebind=True):
                    if cancelled():
                        return ()
                    path,state,report,inclusion = planned
                    if remote is not None and remote.audit.report.request == report.request:
                        continue
                    if state.get("early_pledge") is not None:
                        if self.auditors:
                            self._offer_early(planned, head)
                        elif all(state.get("early_answers", [None, None])):
                            if state.get("early_receipt_head") != head:
                                self._share_early(planned, head)
                        else:
                            for slot, answer in enumerate(state.get("early_answers", [None, None])):
                                if answer is None:
                                    prepared.append(LocalCompactAudit(planned, slot))
                                    if len(prepared) == limit:
                                        break
                        if len(prepared) == limit:
                            break
                        continue
                    ready = self._ready(path,inclusion,report)
                    if ready is not None:
                        self._share(head,report.request,ready)
                    elif self.auditors:
                        self._offer(planned,head)
                    else:
                        answers = self._local_answers(path, inclusion)
                        for slot, answer in enumerate(answers):
                            if answer is None:
                                prepared.append(LocalCompactAudit(planned, slot))
                                if len(prepared) == limit:
                                    break
                        if len(prepared) >= limit:
                            break
                warned = False
            except WorkServiceUnavailable:
                pass
            except (KeyError,OSError,TypeError,ValueError,WorkConnectionError,SubprocessError):
                if not warned and not cancelled():
                    self.status("Gold audit needs attention")
                    warned = True
            if prepared:
                return tuple(prepared)
            remaining = idle * uniform(0.85,1.15)
            idle = min(60.0,idle*2)
            while remaining > 0 and not cancelled():
                interval = min(0.25,remaining)
                sleep(interval)
                remaining -= interval
        return ()

    def compute(self, planned):
        try:
            if isinstance(planned,RemoteCompactAudit):
                self._compute_remote(planned)
            else:
                self._compute(planned)
        except (KeyError,OSError,TypeError,ValueError,WorkConnectionError,SubprocessError):
            self.status("Gold audit calculation could not be retained")
            return False
        return True

    @staticmethod
    def _audit(report,inclusion):
        seed = inclusion["seed"]
        return GoldAudit(report,inclusion["parent"],inclusion["block"],inclusion["height"],
                         seed["block"],seed["material"],centiles=inclusion.get("audit_centiles",5))

    def _local_audit(self, planned):
        path,state,report,inclusion = planned
        _,body = self.cycle._retained_report(state["ticket"],state["report_root"])
        commitment = CountCommitment(report.chain,report.request,body["computed"]["counts"],salts=state["salts"])
        work = dict(ticket=state["ticket"],start=body["computed"]["start"],end=body["computed"]["end"],
                    target_numerator=body["target_numerator"],target_denominator=body["target_denominator"])
        return self._audit(report,inclusion),commitment,work

    def _calculate_slot(self,audit,work,slot,actor,salts,expires_at=None):
        start,end = int(work["start"]),int(work["end"])
        ranges = [dict(index=index,start=str(start+(end-start)*index//100),end=str(start+(end-start)*(index+1)//100))
                  for index in audit.partitions[slot]]
        assignment = dict(request_id=audit.report.request,ticket_id=work["ticket"],range=str(audit.report.range_number),
                          slot=slot,attempt=0,ranges=ranges,audit_seed=audit.seed_material,
                          target_numerator=work["target_numerator"],target_denominator=work["target_denominator"])
        if expires_at is not None:
            assignment["expires_at"] = expires_at
        _,jobs = prepare_native_audit(assignment, centiles=audit.centiles)
        with self.observe(assignment,jobs) if self.observe else nullcontext():
            counts = native_audit_counts(jobs,self.run_jobs(jobs),centiles=audit.centiles)
        return self.cycle.sign(audit.answer_challenge(slot,actor,tuple(map(str,counts)),salts))

    def _store_receipt(self,path,inclusion,audit,commitment,auditors,signatures):
        receipt = audit.receipt(commitment.open_for(audit),auditors,signatures,inclusion["signature"],
                                self.verify,self.cycle.sign,position=inclusion["position"],path=inclusion["path"])
        with self._files:
            if not path.is_file():
                return
            atomic_bytes(path.with_suffix(".receipt"),
                         canonical_bytes(dict(scope=self._scope(inclusion),entry=receipt.hex()))+b"\n")
            self._announced.pop(audit.report.request,None)
        self._share(self.cycle._ready_head(),audit.report.request,receipt)
        self.status("Gold audit ready for the next block")

    def _local_answers(self, path, inclusion):
        try:
            value = read_state(path.with_suffix(".partial"))
        except (FileNotFoundError, ValueError):
            return [None, None]
        answers = value.get("answers") if type(value) is dict and value.get("scope") == list(self._scope(inclusion)) else None
        if (type(answers) is list and len(answers) == 2 and answers.count(None) == 1
                and all(answer is None or (type(answer) is str and 0 < len(answer) <= 8192) for answer in answers)):
            return answers
        return [None, None]

    def _compute(self, plan):
        planned, slot = plan.report, plan.slot
        path,state,report,inclusion = planned
        if state.get("early_pledge") is not None:
            self._compute_early(plan)
            return
        answers = self._local_answers(path, inclusion)
        if answers[slot] is not None or self._ready(path, inclusion, report) is not None:
            return
        audit,commitment,work = self._local_audit(planned)
        salts = [commitment.salts[i] for i in audit.partitions[slot]]
        answers[slot] = self._calculate_slot(audit,work,slot,report.owner,salts)
        partial = path.with_suffix(".partial")
        if all(answers):
            try:
                self._store_receipt(path,inclusion,audit,commitment,(report.owner,report.owner),answers)
            except ValueError:
                partial.unlink(missing_ok=True)
                raise
            partial.unlink(missing_ok=True)
        else:
            with self._files:
                if path.is_file():
                    atomic_bytes(partial, canonical_bytes(dict(scope=self._scope(inclusion),answers=answers))+b"\n")

    def _compute_early(self, plan):
        path, _, report, _ = plan.report
        with self._files:
            if not path.is_file():
                return
            state = read_state(path)
        answers = state.get("early_answers", [None, None])
        slot = plan.slot
        if answers[slot] is not None:
            return
        audit = EarlyGoldAudit.from_opening(report, state["early_pledge"], state["early_opening"], self.verify)
        _, body = self.cycle._retained_report(state["ticket"], state["report_root"])
        work = dict(ticket=state["ticket"], start=body["computed"]["start"], end=body["computed"]["end"],
                    target_numerator=body["target_numerator"], target_denominator=body["target_denominator"])
        answer = self._calculate_slot(audit, work, slot, report.owner, None)
        with self._files:
            if not path.is_file():
                return
            current = read_state(path)
            if (current["early_pledge"], current["early_opening"]) != (state["early_pledge"], state["early_opening"]):
                return
            answers = current.get("early_answers", [None, None])
            if answers[slot] is None:
                answers[slot] = answer
                current["early_answers"] = answers
                atomic_bytes(path, canonical_bytes(current) + b"\n")
        if all(answers):
            self._share_early((path, current, report, current["early_opening"]), self.cycle._ready_head())

    def _share_early(self, planned, head):
        path, state, report, opening = planned
        audit = EarlyGoldAudit.from_opening(report, state["early_pledge"], opening, self.verify)
        _, body = self.cycle._retained_report(state["ticket"], state["report_root"])
        proof = EarlyGoldCountProof.create(self.cycle.count_proof_helper, body["computed"]["counts"],
                                          retained=state["early_proof"])
        sampled = proof.open(index for group in audit.partitions for index in group)
        answers = state.get("early_remote_answers")
        if answers is None:
            answers = [dict(actor=report.owner, signature=signature) for signature in state["early_answers"]]
        self.client.stage_early_audit(head, report, state["early_ack"], sampled, answers)
        with self._files:
            if path.is_file():
                current = read_state(path)
                if (current["early_opening"] == opening and current.get("early_answers") == state.get("early_answers")
                        and current.get("early_remote_answers") == state.get("early_remote_answers")
                        and current.get("early_receipt_head") == state.get("early_receipt_head")):
                    current["early_receipt_head"] = head
                    atomic_bytes(path, canonical_bytes(current) + b"\n")
        self.status("Gold audit ready for the next block")

    def _offer_early(self, planned, head):
        path, state, report, opening = planned
        if state.get("early_receipt_head") == head:
            return
        if state.get("early_remote_answers") is not None:
            self._share_early(planned, head)
            return
        _, body = self.cycle._retained_report(state["ticket"], state["report_root"])
        answers = []
        for slot, actor in enumerate(self.auditors):
            job = dict(request_id=report.request, report_block=opening["report"], seed_block=opening["anchor"],
                       slot=slot, auditor=actor, salts=[], start=body["computed"]["start"],
                       end=body["computed"]["end"], reassign=True, early=True)
            signature = self.cycle.sign(dialogue_challenge(report.chain, job["seed_block"], report.owner, "offer", job))
            result = self.client.exchange_compact_audit(head, "offer", dict(job=job, signature=signature))
            if result.get("id") != job_id(job):
                raise WorkConnectionError("Early audit offer was replaced in transit")
            answers.append(dict(actor=result["auditor"], signature=result["answer"]))
        if any(answer["signature"] is None for answer in answers):
            return
        with self._files:
            if not path.is_file():
                return
            current = read_state(path)
            if current.get("early_opening") != opening:
                return
            current["early_remote_answers"] = answers
            atomic_bytes(path, canonical_bytes(current) + b"\n")
        self._share_early((path, current, report, opening), head)

    def _offer(self,planned,head):
        path,_,report,inclusion = planned
        audit,commitment,work = self._local_audit(planned)
        answers, actors = [], []
        for slot,actor in enumerate(self.auditors):
            salts = [commitment.salts[i] for i in audit.partitions[slot]]
            job = dict(request_id=report.request,report_block=audit.report_block,seed_block=audit.seed_block,
                       slot=slot,auditor=actor,salts=salts,start=work["start"],end=work["end"],reassign=True)
            signature = self.cycle.sign(dialogue_challenge(report.chain,audit.seed_block,report.owner,"offer",job))
            response = self.client.exchange_compact_audit(head,"offer",dict(job=job,signature=signature))
            if response.get("id") != job_id(job):
                raise WorkConnectionError("Compact audit offer was replaced in transit")
            answers.append(response.get("answer"))
            actors.append(response.get("auditor",actor))
        if all(answers):
            self._store_receipt(path,inclusion,audit,commitment,tuple(actors),answers)

    def _take(self,head):
        actor,chain = self.cycle.script,self.client.genesis
        lookup = {"actor":actor}
        signature = self.cycle.sign(dialogue_challenge(chain,head,actor,"take",lookup))
        response = self.client.exchange_compact_audit(head,"take",dict(lookup,signature=signature))
        assignment = response.get("assignment")
        if assignment is None:
            return None
        job,included,work = (assignment[name] for name in ("job","inclusion","work"))
        if (assignment.get("auditor") != actor or (job["auditor"] != actor and job.get("reassign") is not True)
                or assignment["id"] != job_id(job)
                or hash_text(assignment["lease"]) != assignment["lease"]
                or type(assignment.get("expires_at")) is not int or assignment["expires_at"] <= 0
                or type(job["slot"]) is not int or not 0 <= job["slot"] < 2
                or work["request_id"] != job["request_id"] or work["range"] != included["range"]
                or any(work[key] != job[key] for key in ("start","end"))
                or work["genesis"] != chain):
            raise WorkConnectionError("Compact audit assignment has a different actor or branch")
        report = GoldReport(chain,job["request_id"],int(included["range"]),included["round"],included["owner"],
                            included["count_root"],included["scientific_root"],work.get("assigned_ticket"))
        if job.get("early") is True:
            audit = EarlyGoldAudit.from_opening(report, included["pledge"], included["opening"], self.verify)
            if (job["salts"] != [] or job["report_block"] != report.identity[::-1].hex()
                    or job["seed_block"] != audit.seed_block
                    or not self.verify(report.owner, dialogue_challenge(chain, audit.seed_block, report.owner, "offer", job),
                                       assignment["owner_signature"])):
                raise WorkConnectionError("Early audit assignment differs from the signed report")
            return RemoteCompactAudit(audit, assignment["id"], assignment["lease"], assignment["expires_at"],
                                      job["slot"], None, work)
        if (job["report_block"] != included["block"] or job["seed_block"] != included["seed"]["block"]
                or len(job["salts"]) != included.get("audit_centiles",5)):
            raise WorkConnectionError("Compact audit assignment has a different report or seed")
        if (not self.verify(report.owner,report.challenge(included["parent"]),included["signature"])
                or report.batch_root(included["position"],included["path"]) != included["commitment"]
                or not self.verify(report.owner,dialogue_challenge(chain,job["seed_block"],report.owner,"offer",job),
                                   assignment["owner_signature"])):
            raise WorkConnectionError("Compact audit assignment differs from its signed owner and inclusion")
        return RemoteCompactAudit(self._audit(report,included),assignment["id"],assignment["lease"],
                                  assignment["expires_at"],job["slot"],job["salts"],work)

    def _compute_remote(self, plan):
        actor = self.cycle.script
        with self._files:
            answer = self._unacknowledged_answers.get(plan.identity)
        if answer is None:
            answer = self._calculate_slot(plan.audit,plan.work,plan.slot,actor,plan.salts,plan.expires_at)
            with self._files:
                self._unacknowledged_answers[plan.identity] = answer
                self._unacknowledged_answers.move_to_end(plan.identity)
                if len(self._unacknowledged_answers) > 16:
                    self._unacknowledged_answers.popitem(last=False)
        payload = dict(id=plan.identity,lease=plan.lease,answer=answer)
        signature = self.cycle.sign(dialogue_challenge(self.client.genesis,plan.audit.seed_block,actor,"reply",payload))
        observed = self.client.exchange_compact_audit(self.cycle._ready_head(),"reply",dict(payload,signature=signature))
        if observed.get("id") != plan.identity or observed.get("staged") is not True:
            raise WorkConnectionError("Compact audit answer acknowledgement differs")
        with self._files:
            self._unacknowledged_answers.pop(plan.identity,None)
        self.status("Gold audit answer delivered")

    def _share(self,head,request,entry):
        digest = sha256(entry).digest()
        with self._files:
            if self._announced.get(request) == (digest, self.client.preferred_gateway):
                return
        result, gateway = self.client.stage_compact_receipts(head,receipt_batch([entry]),include_gateway=True)
        if result != [request]:
            raise WorkConnectionError("Shared compact receipt acknowledgement differs")
        with self._files:
            # A concurrent status read may already have changed the preferred
            # gateway. Cache the receiver that actually acknowledged this proof.
            self._announced[request] = (digest, gateway)

    def prepare_batch(self,head,winner):
        for path,state,report,inclusion in self._inspect(head,rebind=True):
            if report.request != winner:
                if state.get("early_pledge") is not None:
                    if self.auditors:
                        self._offer_early((path, state, report, inclusion), head)
                    elif all(state.get("early_answers", [None, None])) and state.get("early_receipt_head") != head:
                        self._share_early((path, state, report, inclusion), head)
                    continue
                receipt = self._ready(path,inclusion,report)
                if receipt is not None:
                    self._share(head,report.request,receipt)

    def collect_batch(self,head,winner,max_bytes=MAX_GOLD_SCRIPT_BYTES):
        gateway = self.client.preferred_gateway
        receipt = self.client.collect_compact_receipts(head,winner,max_bytes)
        if self.client.preferred_gateway != gateway:
            # The first collection may have reached a backup that lacks the
            # locally retained proofs already acknowledged by the old gateway.
            self.prepare_batch(head,winner)
            receipt = self.client.collect_compact_receipts(head,winner,max_bytes)
        return receipt

    def ready_batch(self,head,winner,max_bytes=MAX_GOLD_SCRIPT_BYTES):
        self.prepare_batch(head,winner)
        return self.collect_batch(head,winner,max_bytes)

    def retire_confirmed_after_publication(self):
        try:
            head = self.cycle._ready_head()
            for _ in self._inspect(head,rebind=False):
                pass
        except (OSError,WorkConnectionError):
            # The per-report marker remains available for the next scan.
            # A failed cleanup must never change a durable publication receipt.
            self.status("Gold accepted · audit cleanup will retry")
