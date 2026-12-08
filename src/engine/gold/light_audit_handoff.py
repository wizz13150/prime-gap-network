"""Prepare a paired-device audit without touching the auditors' signing keys."""

import json
from contextlib import nullcontext
from pathlib import Path
from subprocess import CalledProcessError
from time import monotonic, sleep

from light_work_client import WorkConnectionError
from native_audit_partitions import native_audit_counts, prepare_native_audit
from pgn_session import atomic_bytes
from report_commitment import canonical_bytes, decimal, hash_text


class LightAuditHandoff:
    def __init__(self, state, client, owner_script, auditor_scripts, run_jobs, on_error, observe=None):
        self.state = Path(state)
        self.client = client
        self.owner = owner_script
        self.auditors = tuple(auditor_scripts)
        self.run_jobs = run_jobs
        self.on_error = on_error
        self.observe = observe

    def prepare_until(self, cancelled):
        """Notice a new local request while the current ticket is running."""
        path = self.state / "audit-handoff.json"
        observed = None
        retry_at = 0.0
        while not cancelled():
            try:
                stamp = path.stat()
                identity = stamp.st_ino, stamp.st_mtime_ns, stamp.st_size
            except OSError:
                identity = None
            if identity is not None and (identity != observed or monotonic() >= retry_at):
                observed = identity
                prepared = self.prepare()
                if prepared is not None:
                    return prepared
                retry_at = monotonic() + 2.0
            sleep(0.25)
        return None

    def prepare(self):
        """Read one staged request and rebuild its exact jobs from the gateway."""
        path = self.state / "audit-handoff.json"
        try:
            try:
                with path.open("rb") as stream:
                    raw = stream.read(4097)
            except FileNotFoundError:
                return None
            if len(raw) > 4096:
                raise ValueError("Audit handoff exceeds its size limit")
            request = json.loads(raw)
            if (type(request) is not dict or set(request) != {"schema", "genesis", "request_id", "range"}
                    or request["schema"] != "PGN_LOCAL_AUDIT_HANDOFF_V1"
                    or request["genesis"] != self.client.genesis):
                raise ValueError("Audit handoff belongs to another testnet")
            request_id = hash_text(request["request_id"])
            number = decimal(request["range"], (1 << 64) - 1)
            done = self.state / "audit-handoff-receipts" / (request_id + ".json")
            if done.is_file():
                return None
            status = self.client.status()
            if not status["ready"]:
                return None
            head = status["head_hash"]
            cursor = number - 1 if number else None
            assignments = [
                self.client.planned_audit_ticket(script, head, cursor, pending_only=True)
                for script in self.auditors
            ]
            if any(not job or job["request_id"] != request_id or job["owner"] != self.owner
                   or int(job["range"]) != number or not job["quotes"] for job in assignments):
                return None
            pair = sorted(assignments, key=lambda item: item["slot"])
            first, second = pair
            if ([job["slot"] for job in pair] != [0, 1]
                    or any(first[key] != second[key] for key in
                           ("quotes", "round", "report_root", "report_signature", "ticket_id"))):
                raise ValueError("Audit handoff lacks two identical signed scopes")
            quote = self.client.planned_work(
                self.client.genesis, self.owner, first["round"], head,
                report_root=first["report_root"], signature=first["report_signature"],
                engine_contract=True, genesis_audit_quotes=first["quotes"],
            )
            if quote["request_id"] != request_id or quote["ticket_id"] != first["ticket_id"]:
                raise ValueError("The authenticated audit work differs from the handoff")
            batches = []
            for slot in (0, 1):
                audit = dict(quote, slot=slot, attempt=0, ranges=quote["audit_slots"][slot],
                             report_root=first["report_root"])
                indices, jobs = prepare_native_audit(audit)
                batches.append((indices, jobs, audit))
            if len({index for indices, _, _ in batches for index in indices}) != 10:
                raise ValueError("The two auditors were assigned overlapping partitions")
            return raw, done, head, request_id, quote["audit_seed"], first["report_root"], batches
        # LookupError, not only KeyError: a gateway reply with a short list (audit_slots) raised
        # IndexError, which escaped to the mining stream and stopped it.
        except (LookupError, OSError, TypeError, ValueError, WorkConnectionError):
            self.on_error("The paired audit handoff is unavailable")
            return None

    def compute(self, prepared):
        """Run only the authorized jobs, using the same resident engine as search."""
        raw, done, head, request_id, seed, report_root, batches = prepared
        try:
            with (self.state / "audit-handoff.json").open("rb") as stream:
                if stream.read(4097) != raw:
                    return
            result = []
            for slot, (indices, jobs, assignment) in enumerate(batches):
                with nullcontext() if self.observe is None else self.observe(assignment, jobs):
                    reports = self.run_jobs(jobs, "Light Miner calculating an assigned paired audit")
                    native_audit_counts(jobs, tuple(reports))
                result.append({"slot": slot, "indices": list(indices),
                               "tickets": [job["ticket_id"] for job in jobs]})
            done.parent.mkdir(exist_ok=True)
            atomic_bytes(done, canonical_bytes({
                "schema": "PGN_LOCAL_AUDIT_HANDOFF_RESULT_V1", "genesis": self.client.genesis, "head": head,
                "request_id": request_id, "audit_seed": seed, "report_root": report_root, "slots": result,
            }) + b"\n")
        except FileNotFoundError:
            return
        except (LookupError, OSError, TypeError, ValueError, WorkConnectionError, CalledProcessError):
            self.on_error("The paired audit failed validation. The search can continue.")
