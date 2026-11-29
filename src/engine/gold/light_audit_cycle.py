"""Retain an independent audit answer across calculation, commit and opening."""

import json
import sqlite3
from contextlib import closing, nullcontext
from hashlib import sha256
from random import uniform
from secrets import token_hex
from subprocess import SubprocessError
from time import sleep

from gold_audit_dialogue import ASSIGNMENT
from light_work_client import WorkConnectionError, WorkServiceUnavailable, audit_batch_anchor
from native_audit_partitions import native_audit_counts, prepare_native_audit
from pgn_session import atomic_bytes
from report_commitment import audit_commitment, canonical_bytes
from ticket_intent import audit_challenge, genesis_audit_nonce_challenge


def run_planned_audit(observe, run_jobs, stopping, *, context, slot, batch_anchor):
    while not stopping():
        quote = observe()
        planned = dict(quote, slot=slot, attempt=0, ranges=quote["audit_slots"][slot],
                       report_root=quote["committed_report_root"])
        scope = {field: quote[field] for field in ("ticket", "audit_seed", "committed_report_root")}
        scope["batch_anchor"] = batch_anchor
        cycle = LightAuditCycle(**context, request=quote["request_id"], slot=slot, attempt=0, planned_scope=scope)
        cycle.compute(run_jobs, planned=planned)
        if not stopping() and observe() == quote:
            cycle.sign_planned_commitment()
            if observe() == quote:
                return True
    return False


def _verify_audit_batch_state(state, batch_anchor):
    observed = state.get("batch_anchor")
    if observed != batch_anchor and (observed is not None or state["committed"]):
        raise WorkConnectionError("Gold audit dialogue belongs to a different batch")


def prepare_genesis_audit(client, *, actor, actor_script, sign, state, job, head):
    """Authenticate an audit before scheduling its five owned native jobs."""
    batch_anchor = audit_batch_anchor(job, actor_script)
    request, slot, root = (job[key] for key in ("request_id", "slot", "report_root"))
    if batch_anchor is None and job["nonce"] is None:
        scope = dict(genesis=client.genesis, actor=actor_script, request_id=request, root=root, slot=slot)
        folder = state / "audit-nonces"
        folder.mkdir(exist_ok=True)
        path = folder / f"{request}-{slot}.json"
        legacy = folder / (request + ".json")
        retained = path if path.is_file() else legacy
        saved = None
        if retained.is_file():
            with retained.open("rb") as stream:
                saved = json.loads(stream.read(4097))
            if saved.get("scope") != scope:
                if retained != legacy or saved.get("scope") != dict(scope, slot=1-slot):
                    raise ValueError("Retained nonce came from a different audit assignment")
                saved = None
        if saved is None:
            nonce = token_hex(32)
            challenge = genesis_audit_nonce_challenge(client.genesis, request, root, slot, nonce, actor_script)
            saved = {"scope": scope, "nonce": nonce, "signature": sign(challenge)}
        if retained == legacy:
            atomic_bytes(path, canonical_bytes(saved) + b"\n")
        client.submit_planned_audit_nonce(head, request, slot, saved["nonce"], saved["signature"])
        return "quoted"
    if batch_anchor is None and job["quotes"] is None:
        return "waiting_for_quotes"
    answer_state = client.planned_audit_state(head, request)
    _verify_audit_batch_state(answer_state, batch_anchor)
    if slot in answer_state["revealed"]:
        return "already_revealed"
    if slot in answer_state["committed"] and not answer_state["released"]:
        return "waiting_for_release"
    if batch_anchor is None:
        quote = client.planned_work(client.genesis, job["owner"], job["round"], head, report_root=root,
                                    signature=job["report_signature"], engine_contract=True,
                                    genesis_audit_quotes=job["quotes"])
    else:
        quote = client.planned_work(client.genesis, job["owner"], job["round"], head, batch_anchor=batch_anchor,
                                    engine_contract=True)
        if (quote.get("batch_anchor_verified") is not True or quote.get("self_recheck_permitted") is not True
                or quote.get("audit_seed") in (None, "0" * 64) or quote.get("audit_slots") is None
                or quote.get("committed_report_root") != root):
            raise WorkConnectionError("Self-audit requires a verified batch, report and audit seed")
    if quote["request_id"] != request or quote["ticket_id"] != job["ticket_id"]:
        raise WorkConnectionError("Gold audit quote differs from its assigned ticket")
    wanted = dict(quote, slot=slot, attempt=0, ranges=quote["audit_slots"][slot], report_root=root)
    scope = {key: quote[key] for key in ("ticket", "audit_seed", "committed_report_root")}
    if batch_anchor is not None:
        scope["batch_anchor"] = batch_anchor
    audit = LightAuditCycle(client, actor=actor, actor_script=actor_script, state=state, sign=sign,
                            request=request, slot=slot, attempt=0, planned_scope=scope)
    if slot in answer_state["committed"] and audit._read() is None:
        raise WorkConnectionError("Gateway holds the audit commitment but its local answer is missing")
    return audit, wanted


def advance_genesis_audit(client, *, head, run_jobs, observe=None, **context):
    """Advance an assigned Gold audit using only its local signer and owned job runner."""
    prepared = prepare_genesis_audit(client, head=head, **context)
    if isinstance(prepared, str):
        return prepared
    audit, wanted = prepared
    audit.compute(run_jobs, planned=wanted, observe=observe)
    return audit.stage_genesis(head)


class ResidentGenesisAudits:
    """Schedule audits of other actors' reports on the miner's resident engine."""

    def __init__(self, client, context, run_jobs, report, observe=None):
        self.client = client
        self.context = context
        self.run_jobs = run_jobs
        self.report = report
        self.observe = observe
        self.parent = None
        self.after = None

    @staticmethod
    def _require_retained(_):
        raise WorkConnectionError("The retained audit answer is missing")

    def prepare_until(self, cancelled):
        """Resolve assignments and publish answers off the mining thread."""
        idle_delay = 1.0
        warned = False
        while not cancelled():
            made_progress = False
            try:
                status = self.client.status()
                if not status["ready"]:
                    raise WorkServiceUnavailable("The Gold audit gateway is synchronizing")
                head = status["head_hash"]
                if head != self.parent:
                    self.parent, self.after = head, None
                job = self.client.planned_audit_ticket(self.context["actor_script"], head,
                                                       self.after, pending_only=True)
                if job is None:
                    self.after = None
                else:
                    prepared = prepare_genesis_audit(self.client, job=job, head=head, **self.context)
                    if not isinstance(prepared, str):
                        audit, wanted = prepared
                        if audit._read() is None:
                            return prepared
                        audit.compute(self._require_retained, planned=wanted)
                        phase = audit.stage_genesis(head)
                        self.report("Gold audit committed" if phase == "committed"
                                    else "Gold audit answer delivered")
                    made_progress = isinstance(prepared, tuple) or prepared == "quoted"
                    # Leave the cursor before a calculation until its retained
                    # answer has been published by this background pass.
                    self.after = int(job["range"])
                warned = False
            except WorkServiceUnavailable:
                pass
            except (KeyError, OSError, TypeError, ValueError, WorkConnectionError, sqlite3.Error, SubprocessError):
                if not warned and not cancelled():
                    self.report("Gold audit needs attention")
                    warned = True
            if made_progress:
                idle_delay = 1.0
            remaining = uniform(0.4, 0.6) if made_progress else idle_delay * uniform(0.85, 1.15)
            if not made_progress:
                idle_delay = min(60.0, idle_delay * 2)
            while remaining > 0 and not cancelled():
                interval = min(0.25, remaining)
                sleep(interval)
                remaining -= interval
        return None

    def compute(self, prepared):
        """Run only the local engine and retain its answer at a ticket boundary."""
        audit, wanted = prepared
        try:
            audit.compute(self.run_jobs, planned=wanted, observe=self.observe)
        except (KeyError, OSError, TypeError, ValueError, WorkConnectionError, sqlite3.Error, SubprocessError):
            self.report("Gold audit calculation could not be retained")


def run_genesis_audits(client, *, context, run_jobs, stopping, report, observe=None):
    """Scan pending work in order and move past disclosures awaiting the owner."""
    scan_after = None
    active_parent = None
    while not stopping.is_set():
        try:
            status = client.status()
            if not status["ready"]:
                raise WorkServiceUnavailable("The Gold audit gateway is synchronizing")
            head = status["head_hash"]
            if head != active_parent:
                active_parent, scan_after = head, None
            job = client.planned_audit_ticket(context["actor_script"], head, scan_after, pending_only=True)
            if job is None:
                scan_after = None
                stopping.wait(1.0)
                continue
            outcome = advance_genesis_audit(client, **context, job=job, head=head, run_jobs=run_jobs,
                                            observe=observe)
            if outcome in ("committed", "revealed"):
                report(outcome)
            scan_after = int(job["range"])
        except WorkServiceUnavailable:
            stopping.wait(1.0)


class LightAuditCycle:
    def __init__(self, client, *, actor, actor_script, sign, state, request, slot, attempt, planned_scope=None):
        self.client = client
        self.script = actor_script
        self.sign = sign
        self.file = state / "audit-result.json"
        self.identity = {"actor": actor, "request_id": request, "slot": slot, "attempt": attempt}
        self.planned_scope = planned_scope
        if planned_scope is not None:
            self.database = state / "planned-audits.sqlite"
            self.key = sha256(canonical_bytes([client.genesis, actor_script, self.identity, planned_scope])).hexdigest()
            with closing(sqlite3.connect(self.database)) as db, db:
                db.execute("CREATE TABLE IF NOT EXISTS planned_audits (scope TEXT PRIMARY KEY, value BLOB NOT NULL)")

    def _read(self):
        if self.planned_scope is None:
            try:
                with self.file.open("rb") as stream:
                    data = stream.read(16385)
            except FileNotFoundError:
                return None
        else:
            with closing(sqlite3.connect(self.database)) as db:
                row = db.execute("SELECT substr(value,1,16385) FROM planned_audits WHERE scope = ?", (self.key,)).fetchone()
            if row is None:
                return None
            data = row[0]
        if len(data) > 16384:
            raise ValueError("Stored audit exceeds the expected answer size")
        record = json.loads(data)
        if (record["identity"] != self.identity or record["actor_script"] != self.script
                or record["genesis"] != self.client.genesis
                or record.get("planned_scope") != self.planned_scope):
            raise ValueError("A different audit is still retained by this worker")
        return record

    def _save(self, record):
        if self.planned_scope is None:
            atomic_bytes(self.file, canonical_bytes(record) + b"\n")
        else:
            raw = canonical_bytes(dict(record, planned_scope=self.planned_scope))
            if len(raw) > 16384:
                raise ValueError("Stored audit exceeds the expected answer size")
            with closing(sqlite3.connect(self.database)) as db, db:
                db.execute("""INSERT INTO planned_audits VALUES (?, ?)
                              ON CONFLICT(scope) DO UPDATE SET value = excluded.value""", (self.key, raw))

    def _head(self):
        status = self.client.status()
        if not status["ready"]:
            raise WorkConnectionError("Gateway is synchronizing")
        return status["head_hash"]

    def compute(self, run_jobs, *, nonce=None, planned=None, observe=None):
        retained = self._read()
        if planned is not None:
            indices, jobs = prepare_native_audit(planned)
            if retained is not None:
                body = retained["answer"]["body"]
                if (retained.get("audit_seed") != planned["audit_seed"]
                        or retained["report_root"] != planned["report_root"] or body["partitions"] != list(indices)
                        or body["ticket"] != planned["ticket"]):
                    raise WorkConnectionError("Retained audit belongs to a different planned challenge")
        if retained is not None:
            return retained["answer"]["commitment"]
        if planned is None:
            head = self._head()
            work = self.client.audit_work(**self.identity, actor_script=self.script, head_hash=head)
            indices, jobs = prepare_native_audit(work)
        else:
            work = planned
        with nullcontext() if observe is None else observe(work, jobs):
            counts = native_audit_counts(jobs, tuple(run_jobs(jobs)))
        answer = audit_commitment(work["ticket"], work["attempt"], indices, list(map(str, counts)),
                                  nonce if nonce is not None else token_hex(32))
        record = dict(identity=self.identity, actor_script=self.script, genesis=self.client.genesis,
                      report_root=work["report_root"], answer=answer)
        if planned is not None:
            record["audit_seed"] = planned["audit_seed"]
        self._save(record)
        return answer["commitment"]

    def sign_planned_commitment(self):
        record = self._read()
        if record is None or "audit_seed" not in record:
            raise ValueError("A calculated planned audit is required")
        saved = record.get("planned_commitment")
        if saved is not None:
            return saved
        body = record["answer"]["body"]
        answer = audit_commitment(body["ticket"], body["attempt"], body["partitions"], body["counts"], body["nonce"])
        if answer != record["answer"]:
            raise ValueError("The local audit commitment no longer matches its answer")
        scope = dict(genesis=self.client.genesis, parent=record["audit_seed"],
                     request_id=self.identity["request_id"], report_root=record["report_root"], actor_script=self.script,
                     slot=self.identity["slot"], attempt=self.identity["attempt"])
        lease = canonical_bytes({"schema": "PGN_AUDIT_ASSIGNMENT_V2", "lease_seconds": 86400}).hex()
        events = {"assign": lease, "commit": answer["commitment"]}
        signed = {action: {"body": data,
                           "signature": self.sign(audit_challenge(**scope, action=action, body_hex=data))}
                  for action, data in events.items()}
        record["planned_commitment"] = signed
        self._save(record)
        return signed

    def stage_genesis(self, parent):
        """Commit or reveal the retained answer without signing another scope."""
        record = self._read()
        if record is None or "audit_seed" not in record:
            raise ValueError("A calculated Gold audit is required")
        request, slot, attempt = (self.identity[key] for key in ("request_id", "slot", "attempt"))
        if attempt != 0:
            raise ValueError("The initial Gold plan binds audit attempt zero")
        body = record["answer"]["body"]
        answer = audit_commitment(body["ticket"], body["attempt"], body["partitions"], body["counts"], body["nonce"])
        if answer != record["answer"]:
            raise ValueError("The local Gold audit answer differs from its commitment")
        scope = dict(genesis=self.client.genesis, parent=parent, request_id=request, report_root=record["report_root"],
                     actor_script=self.script, slot=slot, attempt=0)
        view = self.client.planned_audit_state(parent, request)
        batch_anchor = (self.planned_scope or {}).get("batch_anchor")
        _verify_audit_batch_state(view, batch_anchor)
        if slot in view["revealed"]:
            return "revealed"
        phase = "reveal" if view["released"] else "commit"
        if phase == "commit" and slot in view["committed"]:
            return "committed"
        data = canonical_bytes(body).hex() if phase == "reveal" else answer["commitment"]
        cached = record.get("genesis_dialogue", {})
        if cached.get("parent") != parent:
            cached = {"parent": parent}
        if phase not in cached:
            message = {"body": data, "signature": self.sign(audit_challenge(**scope, action=phase, body_hex=data))}
            if phase == "commit":
                message["assign_signature"] = self.sign(audit_challenge(**scope, action="assign", body_hex=ASSIGNMENT))
            cached[phase] = message
            record["genesis_dialogue"] = cached
            self._save(record)
        if cached[phase]["body"] != data:
            raise ValueError("The retained Gold audit message differs from its answer")
        options = {"batch_anchor": batch_anchor} if batch_anchor is not None else {}
        self.client.submit_planned_audit_message(parent, request, phase, slot, cached[phase], **options)
        return "committed" if phase == "commit" else "revealed"

    def advance(self):
        record = self._read()
        if record is None:
            raise ValueError("The audit must be computed before publication")
        body = record["answer"]["body"]
        answer = audit_commitment(body["ticket"], body["attempt"], body["partitions"], body["counts"], body["nonce"])
        if answer != record["answer"] or body["attempt"] != self.identity["attempt"]:
            raise ValueError("The local audit commitment no longer matches its answer")

        head = self._head()
        request, slot, attempt = (self.identity[key] for key in ("request_id", "slot", "attempt"))
        view = self.client.reconcile(self.identity["actor"], [request], head)["items"][0]
        job, = (entry for entry in view["audits"] if entry["slot"] == slot and entry["attempt"] == attempt)
        commitment = answer["commitment"]
        if job["state"] == "assigned":
            if job["expired"]:
                raise WorkConnectionError("The audit assignment expired")
            scope = dict(self.identity, head_hash=head, commitment=commitment)
            cached = record.get("signed_commit")
            if not cached or cached["head_hash"] != head:
                expected = audit_challenge(genesis=self.client.genesis, parent=head, request_id=request,
                    report_root=record["report_root"], actor_script=self.script, action="commit",
                    slot=slot, attempt=attempt, body_hex=commitment)
                challenge = self.client.prepare_audit_commit(**scope, actor_script=self.script)
                if challenge != expected:
                    raise WorkConnectionError("Audit commit proposal differs from the retained answer")
                cached = {"head_hash": head, "signature": self.sign(expected)}
                record["signed_commit"] = cached
                self._save(record)
            self.client.submit_audit_commit(**scope, signature=cached["signature"])
            return "commit_staged"

        if job.get("commitment") != commitment:
            raise WorkConnectionError("Canonical audit commitment differs from the retained answer")
        if job["state"] in ("passed", "failed"):
            return job["state"]
        if job["state"] != "committed":
            raise WorkConnectionError("The audit is not ready to open")
        signed = record.get("opening")
        if not signed or signed["head_hash"] != head:
            signed = self.client.sign_opening(**self.identity, actor_script=self.script, head_hash=head,
                action="reveal", report_root=record["report_root"], commitment=commitment,
                body=canonical_bytes(body), sign=self.sign)
            record["opening"] = signed
            self._save(record)
        self.client.stage_opening(signed, actor_script=self.script)
        return "opening_staged"
