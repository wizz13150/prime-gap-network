"""Private Horizon v1 work transport for observations and unsigned proposals."""

from hashlib import sha256
from hmac import compare_digest
from http.client import HTTPSConnection, IncompleteRead
import json
import os
import re
import ssl
import struct
from threading import Lock
from urllib.parse import urlsplit

from gold_audit_proof import MAX_GOLD_CLAIM_HEX, MAX_GOLD_SCRIPT_BYTES
from gold_publication import MAX_PROOF_HEX
from horizon_gold_proof import canonical_hex
from ticket_intent import (_id, _script, _tagged_hash, audit_challenge, early_ticket_challenge,
                           genesis_audit_seed, planned_report_intent,
                           validate_report_challenge, validate_ticket_challenge)


SHA256_HEX = re.compile(r"[0-9a-f]{64}\Z")
AUDIT_SCRIPT = re.compile(r"(?:[0-9a-f]{2}){1,520}")
DECIMAL = re.compile(r"0|[1-9][0-9]{0,159}")
MAX_BODY = 512 * 1024


class WorkConnectionError(RuntimeError):
    pass


class WorkServiceUnavailable(WorkConnectionError):
    pass


class WorkHeadChanged(WorkServiceUnavailable):
    pass


class WorkPlanChanged(WorkServiceUnavailable):
    pass


class WorkPlanInactive(WorkConnectionError):
    pass


class WorkNotAssigned(WorkConnectionError):
    pass


class WorkReceiptRejected(WorkConnectionError):
    pass


def audit_batch_anchor(job, auditor):
    if "batch_anchor" not in job:
        if job.get("owner") == auditor:
            raise WorkConnectionError("The report owner cannot audit its own report without an anchored batch")
        return None
    anchor = job["batch_anchor"]
    if (not isinstance(anchor, str) or not SHA256_HEX.fullmatch(anchor) or anchor == "0" * 64
            or job.get("owner") != auditor or job.get("nonce") is not None or job.get("quotes") is not None):
        raise WorkConnectionError("Invalid batch-backed self-audit assignment")
    return anchor


def _audit_scope(actor, request_id, slot, attempt, head_hash):
    if (not isinstance(actor, str) or re.fullmatch(r"[A-Za-z0-9]{1,128}", actor) is None
            or any(not isinstance(x, str) or SHA256_HEX.fullmatch(x) is None or x == "0" * 64
                   for x in (request_id, head_hash))
            or type(slot) is not int or slot not in (0, 1)
            or type(attempt) is not int or not 0 <= attempt < 1 << 32):
        raise ValueError("Expected the local audit identity and exact current head")
    return {"actor": actor, "request_id": request_id, "slot": slot, "attempt": attempt, "head_hash": head_hash}


def _der_element(data, offset, limit):
    if offset + 2 > limit:
        raise WorkConnectionError("Truncated peer certificate")
    kind, length = data[offset:offset + 2]
    content = offset + 2
    if length & 128:
        count = length & 127
        if not 1 <= count <= 4 or content + count > limit:
            raise WorkConnectionError("Invalid peer certificate length")
        length = int.from_bytes(data[content:content + count], "big")
        content += count
    if content + length > limit:
        raise WorkConnectionError("Truncated peer certificate field")
    return kind, content, content + length


def certificate_key_pin(certificate):
    """Hash the SPKI bytes in a certificate already checked by TLS."""
    kind, certificate_start, certificate_end = _der_element(certificate, 0, len(certificate))
    body_kind, field, body_end = _der_element(certificate, certificate_start, certificate_end)
    if kind != 0x30 or body_kind != 0x30 or certificate_end != len(certificate):
        raise WorkConnectionError("Invalid peer certificate")
    if certificate[field:field + 1] == b"\xa0":
        _, _, field = _der_element(certificate, field, body_end)
    for tag in (0x02, 0x30, 0x30, 0x30, 0x30):
        observed, _, field = _der_element(certificate, field, body_end)
        if observed != tag:
            raise WorkConnectionError("Invalid peer certificate fields")
    kind, _, key_end = _der_element(certificate, field, body_end)
    if kind != 0x30:
        raise WorkConnectionError("Missing peer public key")
    return sha256(certificate[field:key_end]).hexdigest()


class LightWorkClient:
    @staticmethod
    def configured_fallbacks(profile=()):
        configured = json.loads(os.environ.get("PGN_HORIZON_LIGHT_FALLBACKS", "[]"))
        if type(configured) is not list or not isinstance(profile, (tuple, list)):
            raise ValueError("Invalid pinned gateway fallback profile")
        entries = [*configured, *profile]
        if len(entries) > 3 or any(
            type(item) is not dict or set(item) != {"origin", "pin"}
            or any(type(item[key]) is not str for key in ("origin", "pin"))
            for item in entries
        ):
            raise ValueError("Invalid pinned gateway fallback profile")
        return [(item["origin"], item["pin"]) for item in entries]

    @staticmethod
    def _endpoint(origin, pin):
        endpoint = urlsplit(origin)
        if (endpoint.scheme != "https" or not endpoint.hostname or endpoint.username is not None
                or endpoint.password is not None or endpoint.path not in ("", "/")
                or endpoint.query or endpoint.fragment):
            raise ValueError("Expected an HTTPS work-service origin")
        if not SHA256_HEX.fullmatch(pin):
            raise ValueError("Expected a canonical TLS public-key SHA-256 pin")
        return endpoint.hostname, endpoint.port or 443, pin

    def __init__(self, origin, genesis, public_key_pin, *, timeout=5, fallbacks=()):
        if not SHA256_HEX.fullmatch(genesis):
            raise ValueError("Expected a canonical genesis")
        primary = self._endpoint(origin, public_key_pin)
        self._gateways = tuple(dict.fromkeys([primary, *(self._endpoint(*endpoint) for endpoint in fallbacks)]))
        self._preferred = primary
        self.host, self.port, _ = primary
        self.genesis, self.public_key_pin = genesis, public_key_pin
        self.timeout = timeout
        self._tls_context = None
        self._tls_lock = Lock()

    @property
    def preferred_gateway(self):
        return self._preferred

    def _exchange(self, method, route, schema, payload=None):
        response, _ = self._exchange_with_gateway(method, route, schema, payload)
        return response

    def _exchange_with_gateway(self, method, route, schema, payload=None):
        preferred = self._preferred
        held = None
        for endpoint in (preferred, *(gateway for gateway in self._gateways if gateway != preferred)):
            try:
                response = self._exchange_at(endpoint, method, route, schema, payload)
            except WorkServiceUnavailable as error:
                last_error = error
            else:
                if route == "/v1/status" and not response["ready"]:
                    held = response if held is None else held
                    continue
                self._preferred = endpoint
                return response, endpoint
        if held is not None:
            return held, None
        raise last_error

    def _exchange_at(self, endpoint, method, route, schema, payload):
        body = None if payload is None else json.dumps(payload, separators=(",", ":")).encode("utf-8")
        headers = {"Accept": "application/json"}
        if body is not None:
            headers["Content-Type"] = "application/json"
        host, port, pin = endpoint
        with self._tls_lock:
            if self._tls_context is None:
                self._tls_context = ssl.create_default_context()
            context = self._tls_context
        connection = HTTPSConnection(host, port, timeout=self.timeout, context=context)
        try:
            connection.connect()
            certificate = connection.sock.getpeercert(binary_form=True)
            if not certificate or not compare_digest(certificate_key_pin(certificate), pin):
                raise WorkServiceUnavailable("Work-service public-key pin differs")
            connection.request(method, route, body=body, headers=headers)
            with connection.getresponse() as reply:
                if reply.status == 409:
                    raise WorkHeadChanged("The requested Gold head changed")
                if reply.status in (429, 502, 503, 504):
                    # This pinned gateway can provide a fresh head after declining
                    # a request scoped to the previous gateway's head.
                    self._preferred = endpoint
                    raise WorkServiceUnavailable(f"Work service returned HTTP {reply.status}")
                scope_denied = reply.status == 403 and route in ("/v1/planned-work", "/v1/planned-report")
                receipt_rejected = reply.status == 400 and route == "/v1/compact-receipts-stage"
                if reply.status != 200 and not (scope_denied or receipt_rejected):
                    raise WorkConnectionError(f"Work service returned HTTP {reply.status}")
                if (reply.getheader("Content-Type") or "").split(";")[0].strip().lower() != "application/json":
                    raise WorkConnectionError("Unexpected work-service response type")
                response_limit = MAX_BODY
                if route == "/v1/compact-receipts-collect":
                    response_limit += 2 * payload["max_bytes"]
                length = reply.length
                if length is not None and length > response_limit:
                    raise WorkConnectionError("Work-service response exceeded its limit")
                data = reply.read(response_limit + 1)
                if length is not None and len(data) < length:
                    raise WorkServiceUnavailable("Work-service connection ended during the response")
                if len(data) > response_limit:
                    raise WorkConnectionError("Work-service response exceeded its limit")
                response = json.loads(data)
                if receipt_rejected:
                    if response == {"schema": "PGN_LIGHT_ERROR_V1", "error": "invalid_scope"}:
                        raise WorkReceiptRejected("The gateway declined the compact receipt at this head")
                    raise WorkConnectionError("Work service returned HTTP 400")
                if scope_denied:
                    if response == {"schema": "PGN_LIGHT_ERROR_V1", "error": "actor_or_round_not_assigned"}:
                        raise WorkNotAssigned("The Gold plan has no assignment for this wallet and round")
                    if response == {"schema": "PGN_LIGHT_ERROR_V1", "error": "ticket_plan_inactive"}:
                        raise WorkPlanInactive("The ticket plan is unavailable at the requested head")
                    raise WorkConnectionError("Work service returned HTTP 403")
        except (OSError, IncompleteRead) as error:
            raise WorkServiceUnavailable("Work-service connection failed") from error
        except ValueError as error:
            raise WorkConnectionError("Malformed work-service response") from error
        finally:
            connection.close()
        if (not isinstance(response, dict) or response.get("schema") != schema
                or response.get("genesis") != self.genesis
                or not SHA256_HEX.fullmatch(str(response.get("head_hash", "")))
                or type(response.get("head_height")) is not int or response["head_height"] < 0
                or type(response.get("ready")) is not bool):
            raise WorkConnectionError("Unexpected work-service observation")
        return response

    def status(self):
        status = self._exchange("GET", "/v1/status", "PGN_LIGHT_STATUS_V1")
        if "ticket_plan_rounds" in status:
            rounds = status["ticket_plan_rounds"]
            if "ticket_plan" not in status or type(rounds) is not int or not 0 < rounds < 2**32:
                raise WorkConnectionError("Unexpected Gold ticket plan round limit")
        if "ticket_work_rounds" in status:
            limit = status["ticket_work_rounds"]
            rounds = status.get("ticket_plan_rounds")
            if rounds is None or type(limit) is not int or not rounds <= limit < 2**32:
                raise WorkConnectionError("Unexpected Gold ticket reserve limit")
        if "ticket_plan" in status:
            plan = status["ticket_plan"]
            if (status.get("archive_free_gold") is not True or not status["ready"] or type(plan) is not dict
                    or type(plan.get("anchor")) is not str or not SHA256_HEX.fullmatch(plan["anchor"])
                    or plan["anchor"] == "0" * 64 or type(plan.get("anchor_height")) is not int
                    or not 0 <= plan["anchor_height"] <= status["head_height"]
                    or (plan["anchor_height"] == 0) != (plan["anchor"] == self.genesis)):
                raise WorkConnectionError("Unexpected active Gold ticket plan")
        return status

    def planned_audit_ticket(self, auditor, head_hash, after=None, *, pending_only=False, batch_recheck=False):
        _script(auditor)
        _id(head_hash)
        if after is not None and (type(after) is not int or not 0 <= after < 2**64):
            raise ValueError("Expected an exact Gold range cursor")
        if type(batch_recheck) is not bool:
            raise ValueError("Expected a boolean batch recheck capability")
        payload = dict(auditor=auditor, head_hash=head_hash, after=after, pending_only=pending_only)
        if batch_recheck:
            payload["batch_recheck"] = True
        receipt = self._exchange("POST", "/v1/planned-audit-ticket", "PGN_LIGHT_PLANNED_AUDIT_TICKET_V1", payload)
        if not receipt["ready"] or receipt["head_hash"] != head_hash:
            raise WorkServiceUnavailable("The Gold audit queue moved")
        job = receipt["work"]
        if job is None:
            return None
        if (type(job) is not dict or any(not isinstance(job.get(key), str) or not SHA256_HEX.fullmatch(job[key])
                         for key in ("request_id", "ticket_id", "report_root"))
                or type(job.get("slot")) is not int or job["slot"] not in (0, 1)
                or type(job.get("round")) is not int or not 0 <= job["round"] < 2**32
                or not isinstance(job.get("report_signature"), str)
                or not isinstance(job.get("range"), str) or not DECIMAL.fullmatch(job["range"])
                or not (after if after is not None else -1) < int(job["range"]) < 2**64
                or (job.get("nonce") is not None and (not isinstance(job["nonce"], str)
                    or not SHA256_HEX.fullmatch(job["nonce"])))):
            raise WorkConnectionError("Invalid Genesis audit assignment")
        _script(job["owner"])
        if audit_batch_anchor(job, auditor) is not None and not batch_recheck:
            raise WorkConnectionError("The batch recheck capability was not requested")
        request = _tagged_hash("PGN/TICKET-LANE-REQUEST/1",
                               _id(self.genesis) * 2 + struct.pack("<Q", int(job["range"])))
        if job["request_id"] != request or job["ticket_id"] != _tagged_hash("PGN/TICKET-LANE-TICKET/1", _id(request)):
            raise WorkConnectionError("Audit assignment differs from its derived range")
        if job.get("quotes") is not None:
            genesis_audit_seed(self.genesis, request, job["report_root"], job["quotes"])
            if job.get("nonce") is None:
                raise WorkConnectionError("Audit assignment is missing its local slot")
        return job

    def submit_planned_audit_nonce(self, head_hash, request_id, slot, nonce, signature):
        for value in (head_hash, request_id, nonce):
            _id(value)
        if type(slot) is not int or slot not in (0, 1) or type(signature) is not str:
            raise ValueError("Expected a signed Genesis audit nonce")
        fields = dict(request_id=request_id, slot=slot, nonce=nonce)
        result = self._exchange("POST", "/v1/planned-audit-nonce", "PGN_LIGHT_PLANNED_AUDIT_NONCE_V1",
                                dict(head_hash=head_hash, signature=signature, **fields))
        if (not result["ready"] or result["head_hash"] != head_hash
                or any(result.get(field) != value for field, value in fields.items())):
            raise WorkConnectionError("Gateway did not acknowledge the exact audit nonce")
        return result

    def planned_audit_state(self, head_hash, request_id):
        _id(head_hash)
        _id(request_id)
        result = self._exchange("POST", "/v1/planned-audit-state", "PGN_LIGHT_PLANNED_AUDIT_STATE_V1",
                                dict(head_hash=head_hash, request_id=request_id))
        audit = result.get("audit")
        states = ([], [0], [1], [0, 1])
        if (not result["ready"] or result["head_hash"] != head_hash or result.get("request_id") != request_id
                or type(audit) is not dict or audit.get("committed") not in states
                or audit.get("revealed") not in states or type(audit.get("released")) is not bool
                or (audit["committed"] == [0, 1]) != isinstance(audit.get("release_id"), str)
                or isinstance(audit.get("release_id"), str) and not SHA256_HEX.fullmatch(audit["release_id"])
                or audit["released"] and audit["committed"] != [0, 1]
                or audit["revealed"] and not audit["released"]):
            raise WorkConnectionError("Invalid Gold audit dialogue state")
        if "batch_anchor" in audit:
            try:
                _id(audit["batch_anchor"])
            except ValueError as error:
                raise WorkConnectionError("Invalid Gold audit batch anchor") from error
        return audit

    def planned_owner_opening(self, owner, head_hash):
        _script(owner)
        _id(head_hash)
        result = self._exchange("POST", "/v1/planned-owner-opening", "PGN_LIGHT_PLANNED_OWNER_OPENING_V1",
                                dict(head_hash=head_hash, owner=owner))
        if not result["ready"] or result["head_hash"] != head_hash:
            raise WorkServiceUnavailable("The Gold report opening queue moved")
        work = result.get("work")
        fields = {"request_id", "ticket", "report_root"}
        if work is not None and (type(work) is not dict or not fields <= work.keys() <= fields | {"round"}
                or any(not isinstance(work[key], str) or not SHA256_HEX.fullmatch(work[key]) for key in fields)
                or ("round" in work and (type(work["round"]) is not int or not 0 <= work["round"] < 2**32))):
            raise WorkConnectionError("Invalid Gold report opening assignment")
        return work

    def planned_owner_gold(self, owner, head_hash, after, queue):
        _script(owner)
        _id(head_hash)
        if type(after) is not int or not 0 <= after < 2**63:
            raise ValueError("Expected an exact Gold publication cursor")
        if queue is not None:
            _id(queue)
        result = self._exchange("POST", "/v1/planned-owner-gold", "PGN_LIGHT_PLANNED_OWNER_GOLD_V1",
                                dict(head_hash=head_hash, owner=owner, after=after, queue=queue))
        if not result["ready"] or result["head_hash"] != head_hash:
            raise WorkServiceUnavailable("The Gold publication queue moved")
        reported_queue = result.get("queue")
        if not isinstance(reported_queue, str) or not SHA256_HEX.fullmatch(reported_queue):
            raise WorkConnectionError("Invalid Gold publication queue identity")
        work = result.get("work")
        fields = {"request_id", "ticket", "report_root"}
        if (work is not None and (type(work) is not dict or work.keys() != fields | {"cursor"}
                or any(not isinstance(work[key], str) or not SHA256_HEX.fullmatch(work[key]) for key in fields)
                or type(work["cursor"]) is not int
                or not (after if queue == reported_queue else 0) < work["cursor"] < 2**63)):
            raise WorkConnectionError("Invalid Gold publication assignment")
        return reported_queue, work

    def planned_gold_work(self, head_hash, request_id, *, claim=None, scientific_root=None, commitment=None):
        _id(head_hash)
        _id(request_id)
        payload = dict(head_hash=head_hash, request_id=request_id)
        if claim is not None:
            _id(scientific_root)
            _id(commitment)
            if type(claim) is not str or not 0 < len(claim) <= MAX_GOLD_CLAIM_HEX:
                raise ValueError("Expected a bounded compact Gold claim")
            payload.update(claim=claim, scientific_root=scientific_root, commitment=commitment)
        elif scientific_root is not None or commitment is not None:
            raise ValueError("Compact Gold work requires a signed report claim")
        result = self._exchange("POST", "/v1/planned-gold-work", "PGN_LIGHT_GOLD_WORK_V1",
                                payload)
        work = result.get("work")
        settlements = result.get("settlement_count")
        if (not result["ready"] or result["head_hash"] != head_hash or type(work) is not dict
                or work.get("genesis") != self.genesis or work.get("parent") != head_hash
                or work.get("request_id") != request_id or work.get("height") != result["head_height"] + 1
                or work.get("accepted") is not False or not isinstance(result.get("commitment"), str)
                or not SHA256_HEX.fullmatch(result["commitment"])
                or type(settlements) is not int
                or (claim is None and not 1 <= settlements <= 32)
                or (claim is not None and (settlements != 0 or result["commitment"] != commitment
                                           or work.get("report_root") != scientific_root))):
            raise WorkConnectionError("Invalid planned Gold work response")
        return result

    def stage_compact_report(self, anchor, head_hash, report, signature, *, early_ack=None):
        _id(anchor)
        _id(head_hash)
        if report.chain != self.genesis:
            raise ValueError("Compact report belongs to another network")
        payload = dict(anchor=anchor, head_hash=head_hash, actor_script=report.owner, round=report.round_index,
                       count_root=report.count_root, scientific_root=report.scientific_root, signature=signature)
        if report.assigned_ticket is not None:
            payload["assigned_ticket"] = report.assigned_ticket
        if early_ack is not None:
            payload["early_ack"] = early_ack
        result = self._exchange("POST", "/v1/planned-report", "PGN_LIGHT_PLANNED_WORK_V1", payload)
        assignment = result.get("work")
        if (not result["ready"] or result["head_hash"] != head_hash or result.get("report_staged") is not True
                or type(assignment) is not dict or assignment.get("anchor") != anchor
                or assignment.get("request_id") != report.request or assignment.get("range") != str(report.range_number)
                or result.get("count_root") != report.count_root or result.get("scientific_root") != report.scientific_root):
            raise WorkConnectionError("Compact report confirmation differs from the signed commitment")
        if early_ack is not None:
            opening = result.get("early_audit")
            if (type(opening) is not dict or opening.keys() != {"anchor", "challenger", "nonce", "report"}
                    or opening["report"] != report.identity[::-1].hex()
                    or any(type(opening[key]) is not str or not SHA256_HEX.fullmatch(opening[key])
                           for key in ("anchor", "nonce"))):
                raise WorkConnectionError("The early audit opening differs from the committed report")
            try:
                _script(opening["challenger"])
            except (TypeError, ValueError) as error:
                raise WorkConnectionError("The early audit challenger is invalid") from error
        return result

    def stage_early_audit(self, head_hash, report, acknowledgement, opening, answers):
        _id(head_hash)
        if report.chain != self.genesis or len(opening) != 161:
            raise ValueError("Expected a compact early Gold audit on this network")
        proof = dict(request_id=report.request, report_id=report.identity[::-1].hex(),
                     claim=report.claim(acknowledgement), opening=opening.hex(), answers=answers)
        result = self._exchange("POST", "/v1/compact-receipts-stage", "PGN_LIGHT_COMPACT_RECEIPTS_V1",
                                {"head_hash": head_hash, "early_audit": proof})
        if not result["ready"] or result["head_hash"] != head_hash or result.get("staged") != [report.request]:
            raise WorkConnectionError("Early audit receipt has a different report or verified head")
        return result

    def planned_gold_batch(self, head_hash, report):
        _id(head_hash)
        if report.chain != self.genesis:
            raise ValueError("Compact Gold report belongs to a different chain")
        result = self._exchange("POST", "/v1/planned-gold-batch", "PGN_LIGHT_COMPACT_BATCH_V1",
                                dict(head_hash=head_hash, request_id=report.request))
        if not result["ready"] or result["head_hash"] != head_hash or result.get("request_id") != report.request:
            raise WorkConnectionError("Gold report batch moved during publication")
        self._verify_compact_report_path(report,result)
        return result

    def exchange_compact_audit(self, head_hash, action, payload):
        _id(head_hash)
        if action not in ("offer","take","reply"):
            raise ValueError("Unknown compact audit operation")
        result = self._exchange("POST",f"/v1/compact-audit-{action}","PGN_LIGHT_COMPACT_AUDIT_V1",
                                dict(payload,head_hash=head_hash))
        if not result["ready"] or result["head_hash"] != head_hash:
            raise WorkConnectionError("Compact audit reply differs from its requested head")
        return result

    def mirror_early_audit(self, scope, nonce, pledge=None, *, report=None, owner_signature=None, attestation=None,
                           ticket=None):
        payload = dict(chain=scope.chain, anchor=scope.head, request=scope.request,
                       owner=scope.owner, challenger=scope.challenger, nonce=nonce)
        if report is None:
            payload.update(pledge=pledge)
            if ticket is not None:
                payload["ticket"] = ticket
        else:
            payload.update(report=report, owner_signature=owner_signature, attestation=attestation)
        reply = self._exchange("POST", "/v1/early-audit-replica", "PGN_EARLY_AUDIT_REPLICA_V1", payload)
        if reply.get("request_id") != scope.request or reply.get("retained") is not True:
            raise WorkConnectionError("Replica acknowledgement differs from the active audit")

    def mirror_early_receipt(self, head_hash, proof):
        reply = self._exchange("POST", "/v1/early-audit-replica", "PGN_EARLY_AUDIT_REPLICA_V1",
                               {"head_hash": head_hash, "early_audit": proof})
        if (reply.get("request_id") != proof["request_id"] or reply.get("retained") is not True
                or reply["head_hash"] != head_hash or not reply["ready"]):
            raise WorkConnectionError("Replica acknowledgement differs from the verified receipt")

    def stage_compact_receipts(self, head_hash, receipt, *, include_gateway=False):
        _id(head_hash)
        result, gateway = self._exchange_with_gateway("POST","/v1/compact-receipts-stage","PGN_LIGHT_COMPACT_RECEIPTS_V1",
                                                      dict(head_hash=head_hash,receipt=receipt))
        staged = result.get("staged")
        if (not result["ready"] or result["head_hash"] != head_hash or type(staged) is not list
                or not staged or any(type(req) is not str or not SHA256_HEX.fullmatch(req) for req in staged)):
            raise WorkConnectionError("Compact receipt staging differs from its Gold head")
        return (staged, gateway) if include_gateway else staged

    def gold_plan_for_approval(self, head_hash):
        _id(head_hash)
        result = self._exchange("POST", "/v1/gold-plan-approval-scope", "PGN_LIGHT_GOLD_PLAN_SCOPE_V1",
                                {"head_hash": head_hash})
        if (not result["ready"] or result["head_hash"] != head_hash
                or type(result.get("anchor")) is not str or not SHA256_HEX.fullmatch(result["anchor"])
                or type(result.get("anchor_height")) is not int
                or not 0 <= result["anchor_height"] <= result["head_height"]
                or type(result.get("plan")) is not str):
            raise WorkConnectionError("Gold plan scope differs from its requested head")
        return result

    def stage_gold_plan_approval(self, head_hash, actor, signature):
        _id(head_hash)
        _script(actor)
        payload = dict(head_hash=head_hash, actor_script=actor, signature=signature)
        accepted = 0
        for endpoint in self._gateways:
            try:
                reply = self._exchange_at(endpoint, "POST", "/v1/gold-plan-approval",
                                          "PGN_LIGHT_GOLD_PLAN_APPROVAL_V1", payload)
            except WorkConnectionError:
                continue
            if reply["ready"] and reply["head_hash"] == head_hash and reply.get("accepted") is True:
                accepted += 1
        return accepted

    def collect_compact_receipts(self, head_hash, winner, max_bytes):
        _id(head_hash)
        _id(winner)
        if type(max_bytes) is not int or not 0 < max_bytes <= MAX_GOLD_SCRIPT_BYTES:
            raise ValueError("Expected a native Gold receipt byte budget")
        result = self._exchange("POST","/v1/compact-receipts-collect","PGN_LIGHT_COMPACT_RECEIPTS_V1",
                                dict(head_hash=head_hash,winner=winner,max_bytes=max_bytes))
        receipt = result.get("receipt")
        if (not result["ready"] or result["head_hash"] != head_hash
                or (receipt is not None and (type(receipt) is not str or not 0 < len(receipt) <= 2*max_bytes))):
            raise WorkConnectionError("Shared compact receipt response differs from its Gold head or budget")
        return receipt

    def stage_rosette_claims(self, head_hash, script):
        _id(head_hash)
        if type(script) is not str or not 0 < len(script) <= 2 * MAX_GOLD_SCRIPT_BYTES:
            raise ValueError("Expected a bounded Gold rosette claim")
        from gold_audit_proof import ROSETTE_TAG
        from gold_publication import pushed_payload

        body = pushed_payload(canonical_hex(script), ROSETTE_TAG)
        combined = body.startswith(b"PGN/GOLD-ROSETTE-CLAIMS/2\0")
        result = self._exchange("POST", "/v1/rosette-claims", "PGN_LIGHT_ROSETTE_CLAIMS_V1",
                                dict(head_hash=head_hash, claims=script))
        if (not result["ready"] or result["head_hash"] != head_hash
                or type(result.get("verified")) is not int or result["verified"] <= 0):
            raise WorkConnectionError("Gold rosette acknowledgement differs from the claim tip")
        if combined and result.get("combined_rosettes_retained") is not True:
            raise WorkServiceUnavailable("This Work relay cannot safely retain combined rosette proofs")
        return result["verified"]

    def planned_gold_inclusion(self, head_hash, report):
        return self.observe_compact_report(head_hash, report).get("inclusion")

    def settled_compact_report(self, head_hash, request, owner):
        _id(head_hash)
        _id(request)
        _script(owner)
        result = self._exchange("POST", "/v1/planned-gold-inclusion", "PGN_LIGHT_COMPACT_INCLUSION_V1",
                                dict(head_hash=head_hash, request_id=request))
        if not result["ready"] or result["head_hash"] != head_hash or result.get("request_id") != request:
            raise WorkConnectionError("Gold settlement is outside the requested head")
        confirmed = result.get("confirmed_report")
        if confirmed is not None:
            if type(confirmed) is not dict:
                raise WorkConnectionError("Invalid confirmed Gold report")
            self._verify_confirmed_report(confirmed, result["head_height"], owner,
                                          early_anchor=confirmed.get("challenge_anchor"))
        return confirmed

    def observe_compact_report(self, head_hash, report, *, retained=None, early_anchor=None):
        _id(head_hash)
        if report.chain != self.genesis:
            raise ValueError("Compact Gold report belongs to a different chain")
        payload = dict(head_hash=head_hash,request_id=report.request)
        if retained is not None:
            try:
                self._verify_compact_report_path(report,retained)
                _id(retained["block"])
                if type(retained["height"]) is not int or not 0 < retained["height"] < 1<<31:
                    raise ValueError("Invalid Gold report carrier height")
                claim = report.claim(retained["signature"],retained["position"],retained["path"])
                if len(claim)>MAX_GOLD_CLAIM_HEX:
                    raise ValueError("Retained Gold report claim exceeds its publication budget")
            except (KeyError,TypeError,ValueError) as error:
                raise WorkConnectionError("Invalid retained Gold report claim") from error
            payload["retained"] = dict(block=retained["block"],height=retained["height"],claim=claim)
        result = self._exchange("POST", "/v1/planned-gold-inclusion", "PGN_LIGHT_COMPACT_INCLUSION_V1",
                                payload)
        if not result["ready"] or result["head_hash"] != head_hash or result.get("request_id") != report.request:
            raise WorkConnectionError("Gold report inclusion is outside the requested head")
        if any(key in result and type(result[key]) is not bool for key in ("staged_here","audit_anchor_recovery")):
            raise WorkConnectionError("Invalid Gold report gateway observation")
        inclusion = result.get("inclusion")
        confirmed = result.get("confirmed_report")
        if confirmed is not None:
            self._verify_confirmed_report(confirmed, result["head_height"], report.owner,
                                          report_root=report.identity[::-1].hex(),
                                          details_root=report.scientific_root, early_anchor=early_anchor)
        if inclusion is None:
            return result
        if (type(inclusion) is not dict or inclusion.get("count_root") != report.count_root
                or inclusion.get("scientific_root") != report.scientific_root or inclusion.get("owner") != report.owner
                or inclusion.get("range") != str(report.range_number) or inclusion.get("round") != report.round_index
                or type(inclusion.get("height")) is not int or not 0 < inclusion["height"] <= result["head_height"]
                or type(inclusion.get("signature")) is not str):
            raise WorkConnectionError("Gold report inclusion differs from the signed report")
        try:
            for label in ("anchor","parent","block"):
                _id(inclusion[label])
            if "seed" in inclusion:
                seed=inclusion["seed"]
                if set(seed) != {"block","material"} or result["head_height"] <= inclusion["height"]:
                    raise ValueError("Unexpected shape of confirmed Gold audit seed")
                _id(seed["block"])
                _id(seed["material"])
            if "settlement" in inclusion:
                settlement = inclusion["settlement"]
                if (set(settlement) != {"block", "height"} or type(settlement["height"]) is not int
                        or not inclusion["height"] + 2 <= settlement["height"] <= result["head_height"]):
                    raise ValueError("Invalid confirmed Gold audit settlement")
                _id(settlement["block"])
        except (KeyError,TypeError,ValueError):
            raise WorkConnectionError("Invalid Gold report inclusion anchors") from None
        self._verify_compact_report_path(report,inclusion)
        return result

    @staticmethod
    def _verify_confirmed_report(confirmed, head_height, owner, *,
                                 report_root=None, details_root=None, early_anchor=None):
        try:
            if (confirmed["miner_script"] != owner
                    or report_root is not None and confirmed["report_root"] != report_root
                    or details_root is not None and confirmed["details_root"] != details_root
                    or type(confirmed["commitment_height"]) is not int
                    or type(confirmed["height"]) is not int
                    or not 0 < confirmed["commitment_height"] <= confirmed["height"] <= head_height):
                raise ValueError("Different confirmed Gold report")
            _id(confirmed["report_root"])
            _id(confirmed["details_root"])
            _id(confirmed["block"])
            _id(confirmed["commitment_block"])
            if early_anchor is not None:
                _id(early_anchor)
                if (confirmed.get("challenge_anchor") != early_anchor
                        or confirmed["block"] != confirmed["commitment_block"]
                        or confirmed["height"] != confirmed["commitment_height"]):
                    raise ValueError("Different early challenge or Gold carrier")
            elif confirmed["commitment_height"] > confirmed["height"] - 2:
                raise ValueError("Different confirmed Gold report chronology")
        except (KeyError,TypeError,ValueError):
            raise WorkConnectionError("Confirmed Gold report does not match the signed commitment") from None

    @staticmethod
    def _verify_compact_report_path(report, result):
        try:
            path = result["path"]
            if type(path) is not list or report.batch_root(result["position"],path) != result["commitment"]:
                raise ValueError("Unknown compact report root")
        except (KeyError,TypeError,ValueError):
            raise WorkConnectionError("Gold report path does not match the committed batch") from None

    def submit_planned_gold(self, head_hash, request_id, commitment, proof, height, *, claim=None, audit_receipts=None):
        for identity in (head_hash, request_id, commitment):
            _id(identity)
        if type(proof) is not str or not 0 < len(proof) <= MAX_PROOF_HEX:
            raise ValueError("Expected a bounded signed Gold proof")
        payload = dict(head_hash=head_hash, request_id=request_id, commitment=commitment, proof=proof)
        if claim is not None:
            if type(claim) is not str or not 0 < len(claim) <= MAX_GOLD_CLAIM_HEX:
                raise ValueError("Expected a bounded compact Gold claim")
            if audit_receipts is not None and (type(audit_receipts) is not str
                                               or not 0 < len(audit_receipts) <= 2 * MAX_GOLD_SCRIPT_BYTES):
                raise ValueError("Expected bounded compact Gold audit receipts")
            payload.update(claim=claim, audit_receipts=audit_receipts)
        elif audit_receipts is not None:
            raise ValueError("Embedded audit receipts require a compact Gold claim")
        result = self._exchange("POST", "/v1/planned-gold-submit", "PGN_LIGHT_GOLD_SUBMIT_V1", payload)
        if (result.get("accepted") is not True or result.get("parent") != head_hash
                or result.get("request_id") != request_id or result.get("height") != height
                or result["head_height"] < height or not isinstance(result.get("block"), str)
                or not SHA256_HEX.fullmatch(result["block"])):
            raise WorkConnectionError("Gold admission receipt differs from the signed request")
        return result

    def submit_planned_audit_message(self, head_hash, request_id, phase, slot, message, *, batch_anchor=None):
        _id(head_hash)
        _id(request_id)
        if phase not in ("commit", "release", "reveal") or type(slot) is not int or slot not in (0, 1):
            raise ValueError("Expected a known Gold audit phase")
        identity = dict(request_id=request_id, phase=phase, slot=slot)
        if batch_anchor is not None:
            _id(batch_anchor)
            identity["batch_anchor"] = batch_anchor
        result = self._exchange("POST", "/v1/planned-audit-message", "PGN_LIGHT_PLANNED_AUDIT_MESSAGE_V1",
                                dict(head_hash=head_hash, message=message, **identity))
        if (not result["ready"] or result["head_hash"] != head_hash
                or any(result.get(field) != value for field, value in identity.items())):
            raise WorkConnectionError("Gold audit dialogue acknowledgement differs")

    def observe_planned_work(self, anchor, actor_script, round_index, *, include_head=False,
                             require_active_gold_plan=False, ticket_signer=None, **options):
        def read():
            head = self.status()
            if not head["ready"]:
                raise WorkServiceUnavailable("The pinned gateways are synchronizing")
            if require_active_gold_plan:
                plan = head.get("ticket_plan")
                if plan is None:
                    raise WorkServiceUnavailable("The active Gold ticket plan is unavailable")
                if plan["anchor"] != anchor:
                    raise WorkPlanChanged("The active Gold ticket plan changed")
            authorization = {}
            if ticket_signer is not None and head.get("early_gold_audits") is True:
                challenge = early_ticket_challenge(self.genesis, anchor, round_index, head["head_hash"], actor_script)
                authorization["ticket_authorization"] = ticket_signer(challenge)
            quote = self.planned_work(anchor, actor_script, round_index, head["head_hash"],
                                      **authorization, **options)
            return (head["head_hash"], quote) if include_head else quote

        try:
            return read()
        except WorkPlanChanged:
            raise
        except WorkServiceUnavailable:
            return read()

    def planned_work(self, anchor, actor_script, round_index, head_hash, *, report_root=None, signature=None,
                     stage_report=False, batch_anchor=None, engine_contract=False, genesis_audit_quotes=None,
                     ticket_authorization=None, assigned_ticket=None):
        payload = {"anchor": anchor, "actor_script": actor_script, "round": round_index, "head_hash": head_hash}
        scope = _id(self.genesis) + _id(anchor)
        _script(actor_script)
        if (not isinstance(head_hash, str) or not SHA256_HEX.fullmatch(head_hash)
                or type(round_index) is not int or not 0 <= round_index < 2**32):
            raise ValueError("Expected an exact head and round")
        commitment = None
        if report_root is not None:
            commitment = _id(report_root)
            payload["report_root"] = report_root
        if signature is not None:
            if report_root is None:
                raise ValueError("Expected the report commitment before signing")
            payload["signature"] = signature
        if stage_report and signature is None:
            raise ValueError("Only a locally signed report can be staged")
        if genesis_audit_quotes is not None:
            if anchor != self.genesis or signature is None or stage_report or batch_anchor is not None:
                raise ValueError("Initial audit quotes require a signed genesis-lane report")
            payload["genesis_audit_quotes"] = genesis_audit_quotes
        if engine_contract:
            if commitment is not None and genesis_audit_quotes is None:
                raise ValueError("An engine contract requires a ticket or audit lookup")
            payload["engine_contract"] = True
        if ticket_authorization is not None:
            if not engine_contract or stage_report or batch_anchor is not None or commitment is not None:
                raise ValueError("Ticket authorization requires a new engine assignment")
            payload["ticket_authorization"] = ticket_authorization
        if assigned_ticket is not None:
            if type(assigned_ticket) is not str or not 0 < len(assigned_ticket) <= MAX_GOLD_CLAIM_HEX:
                raise ValueError("Expected a bounded signed ticket assignment")
            canonical_hex(assigned_ticket)
            payload["assigned_ticket"] = assigned_ticket
        if batch_anchor is not None:
            _id(batch_anchor)
            if commitment is not None:
                raise ValueError("Audit layout and report signing are distinct requests")
            payload["batch_anchor"] = batch_anchor
        route = "/v1/planned-report" if stage_report else "/v1/planned-work"
        response = self._exchange("POST", route, "PGN_LIGHT_PLANNED_WORK_V1", payload)
        quote = response.get("work")
        if (not response["ready"] or response["head_hash"] != head_hash or type(quote) is not dict
                or quote.get("genesis") != self.genesis or quote.get("anchor") != anchor
                or (stage_report and response.get("report_staged") is not True)
                or any(not isinstance(quote.get(key), str) or not DECIMAL.fullmatch(quote[key])
                       for key in ("range", "start", "end"))
                or not 0 <= int(quote["range"]) < 2**64 or int(quote["start"]) >= int(quote["end"])):
            raise WorkConnectionError("Unexpected Gold plan observation")
        range_bytes = struct.pack("<Q", int(quote["range"]))
        request = _tagged_hash("PGN/TICKET-LANE-REQUEST/1", scope + range_bytes)
        ticket = _tagged_hash("PGN/TICKET-LANE-TICKET/1", _id(request))
        if quote.get("request_id") != request or quote.get("ticket_id") != ticket or quote.get("ticket") != _id(ticket).hex():
            raise WorkConnectionError("Gold plan returned different work identities")
        if engine_contract and any(not isinstance(quote.get(key), str) or not DECIMAL.fullmatch(quote[key])
                                   or int(quote[key]) < 1 for key in ("target_numerator", "target_denominator")):
            raise WorkConnectionError("Gold plan returned an invalid native target")
        if commitment is not None:
            intent = planned_report_intent(self.genesis, anchor, int(quote["range"]), report_root, actor_script)
            if quote.get("report_id") != intent.report_id:
                raise WorkConnectionError("Gold plan returned a different report identity")
            if (quote.get("challenge") != intent.challenge or
                    (signature is not None and quote.get("signature_verified") is not True)):
                raise WorkConnectionError("Gold plan returned a different signed report challenge")
        if batch_anchor is not None:
            self._check_planned_audit_layout(quote)
        if genesis_audit_quotes is not None:
            expected = genesis_audit_seed(self.genesis, request, report_root, genesis_audit_quotes)
            if quote.get("audit_seed") != expected:
                raise WorkConnectionError("Gateway returned a different initial audit seed")
            self._check_planned_audit_layout(quote, report_root)
            quote = dict(quote, committed_report_root=report_root)
        return quote

    @staticmethod
    def _check_planned_audit_layout(quote, signed_report_root=None):
        from report_commitment import audit_partitions

        root, seed, slots = (quote.get(key) for key in ("committed_report_root", "audit_seed", "audit_slots"))
        if signed_report_root is None:
            if (quote.get("batch_anchor_verified") is not True or not isinstance(root, str)
                    or not SHA256_HEX.fullmatch(root)):
                raise WorkConnectionError("The planned report has no authenticated batch")
            if seed is None and slots is None:
                return
        else:
            root = signed_report_root
        if not isinstance(seed, str) or not SHA256_HEX.fullmatch(seed) or type(slots) is not list or len(slots) != 2:
            raise WorkConnectionError("Invalid planned audit seed")
        start, count = int(quote["start"]), int(quote["end"]) - int(quote["start"])
        for slot, indices in zip(slots, audit_partitions(root, seed)):
            expected = [{"index": part, "start": str(start + count * part // 100),
                         "end": str(start + count * (part + 1) // 100)} for part in indices]
            if slot != expected:
                raise WorkConnectionError("Core returned different planned audit ranges")

    def reconcile(self, actor, request_ids, head_hash):
        if not SHA256_HEX.fullmatch(head_hash):
            raise ValueError("Expected the exact head from status")
        if not isinstance(actor, str) or not actor.isascii() or not 1 <= len(actor) <= 128:
            raise ValueError("Expected the local mining address")
        if (not isinstance(request_ids, list) or len(request_ids) > 8
                or any(not isinstance(item, str) or not SHA256_HEX.fullmatch(item) for item in request_ids)
                or len(set(request_ids)) != len(request_ids)):
            raise ValueError("Expected at most eight distinct request IDs")
        response = self._exchange("POST", "/v1/reconcile", "PGN_LIGHT_RECONCILE_V1",
                                  {"actor": actor, "request_ids": request_ids, "head_hash": head_hash})
        if response["head_hash"] != head_hash or not response["ready"]:
            raise WorkConnectionError("Work service moved before reconciliation")
        items = response.get("items")
        if not isinstance(items, list) or any(not isinstance(item, dict) for item in items):
            raise WorkConnectionError("Invalid work-service reconciliation")
        if [item.get("request_id") for item in items] != request_ids:
            raise WorkConnectionError("Work service returned a different request list")
        return response

    def prepare_ticket(self, *, actor, reward, head_hash, head_height, miner_script, reward_script, timed_lease):
        if not SHA256_HEX.fullmatch(head_hash):
            raise ValueError("Expected the exact head from status")
        for address in (actor, reward):
            if not isinstance(address, str) or not address.isascii() or not 1 <= len(address) <= 128:
                raise ValueError("Expected local mining and payout addresses")
        response = self._exchange("POST", "/v1/prepare", "PGN_LIGHT_PREPARE_V1",
                                  {"kind": "ticket", "actor": actor, "reward": reward, "head_hash": head_hash})
        if (response.get("kind") != "ticket" or response["head_hash"] != head_hash
                or response["head_height"] != head_height or not response["ready"]):
            raise WorkConnectionError("Work service moved before ticket preparation")
        return validate_ticket_challenge(response.get("proposal"), genesis=self.genesis,
                                         anchor=head_hash, anchor_height=head_height, miner_script=miner_script,
                                         reward_script=reward_script, timed_lease=timed_lease)

    def submit_ticket(self, *, actor, reward, head_hash, head_height, intent, signature):
        payload = dict(actor=actor, reward=reward, head_hash=head_hash,
                       request_id=intent.request_id, signature=signature)
        reply = self._exchange("POST", "/v1/submit-ticket", "PGN_LIGHT_TICKET_INCLUSION_V1", payload)
        if (not reply["ready"] or reply.get("request_id") != intent.request_id or reply.get("anchor") != head_hash
                or type(reply.get("inclusion_height")) is not int or reply["inclusion_height"] != head_height + 1
                or reply["head_height"] < reply["inclusion_height"]
                or not isinstance(reply.get("block"), str) or not SHA256_HEX.fullmatch(reply["block"])
                or reply["block"] == "0" * 64):
            raise WorkConnectionError("Work service returned a different ticket receipt")
        return reply

    def ticket_work(self, *, actor, actor_script, request_id, head_hash):
        if (not isinstance(actor, str) or re.fullmatch(r"[A-Za-z0-9]{1,128}", actor) is None
                or not isinstance(actor_script, str) or AUDIT_SCRIPT.fullmatch(actor_script) is None
                or any(not isinstance(value, str) or SHA256_HEX.fullmatch(value) is None or value == "0" * 64
                       for value in (request_id, head_hash))):
            raise ValueError("Expected the local ticket identity and current head")
        response = self._exchange("POST", "/v1/ticket-work", "PGN_LIGHT_TICKET_WORK_V1",
                                  dict(actor=actor, request_id=request_id, head_hash=head_hash))
        work = response.get("assignment")
        if (response["head_hash"] != head_hash or not response["ready"] or type(work) is not dict
                or work.get("state") != "assigned" or work.get("request_id") != request_id
                or work.get("actor") != actor_script
                or any(not isinstance(work.get(key), str) or SHA256_HEX.fullmatch(work[key]) is None
                       or work[key] == "0" * 64 for key in ("ticket", "work_id"))
                or any(not isinstance(work.get(key), str) or DECIMAL.fullmatch(work[key]) is None
                       for key in ("start", "end", "target_numerator", "target_denominator"))
                or int(work["start"]) >= int(work["end"])
                or int(work["target_numerator"]) <= 0 or int(work["target_denominator"]) <= 0):
            raise WorkConnectionError("Work service returned a different assigned ticket")
        return work

    def prepare_report(self, *, head_hash, request_id, ticket, report_root, miner_script):
        if not all(isinstance(value, str) and SHA256_HEX.fullmatch(value) and value != "0" * 64
                   for value in (head_hash, request_id, ticket, report_root)):
            raise ValueError("Expected the exact local ticket, report commitment and chain head")
        response = self._exchange("POST", "/v1/prepare", "PGN_LIGHT_PREPARE_V1",
                                  {"kind": "report_commit", "head_hash": head_hash,
                                   "request_id": request_id, "report_root": report_root})
        if response.get("kind") != "report_commit" or response["head_hash"] != head_hash or not response["ready"]:
            raise WorkConnectionError("Work service moved before report preparation")
        return validate_report_challenge(response.get("proposal"), genesis=self.genesis, parent=head_hash,
                                         request_id=request_id, ticket=ticket, report_root=report_root,
                                         miner_script=miner_script)

    def submit_report(self, *, head_hash, request_id, report_root, intent, signature):
        payload = dict(head_hash=head_hash, request_id=request_id, report_root=report_root,
                       report_id=intent.report_id, signature=signature)
        inclusion = self._exchange("POST", "/v1/submit-report", "PGN_LIGHT_REPORT_INCLUSION_V1", payload)
        if (not inclusion["ready"]
                or any(inclusion.get(key) != payload[key] for key in ("request_id", "report_root", "report_id"))
                or not isinstance(block := inclusion.get("block"), str)
                or not SHA256_HEX.fullmatch(block) or block == "0" * 64):
            raise WorkConnectionError("Work service returned a different or incomplete report receipt")
        return inclusion

    def audit_work(self, *, actor, actor_script, request_id, slot, attempt, head_hash):
        scope = _audit_scope(actor, request_id, slot, attempt, head_hash)
        if not isinstance(actor_script, str) or AUDIT_SCRIPT.fullmatch(actor_script) is None:
            raise ValueError("Expected the local audit actor's script")
        response = self._exchange("POST", "/v1/audit-work", "PGN_LIGHT_AUDIT_WORK_V1", scope)
        work = response.get("assignment")
        if response["head_hash"] != head_hash or not response["ready"] or type(work) is not dict:
            raise WorkConnectionError("Anchor changed or audit assignment is unavailable")
        if (work.get("actor") != actor_script or work.get("request_id") != request_id
                or type(work.get("slot")) is not int or work["slot"] != slot
                or type(work.get("attempt")) is not int or work["attempt"] != attempt
                or any(not isinstance(work.get(key), str) or SHA256_HEX.fullmatch(work[key]) is None
                       or work[key] == "0" * 64 for key in ("ticket", "report_root"))):
            raise WorkConnectionError("Work service returned a different audit identity")
        for key in ("target_numerator", "target_denominator"):
            value = work.get(key)
            if not isinstance(value, str) or DECIMAL.fullmatch(value) is None or value == "0":
                raise WorkConnectionError("Invalid scientific target")
        parts = work.get("ranges")
        if type(parts) is not list or len(parts) != 5:
            raise WorkConnectionError("Expected five audit partitions")
        indices = set()
        for part in parts:
            if (type(part) is not dict or part.keys() != {"index", "start", "end"}
                    or type(part["index"]) is not int or not 0 <= part["index"] < 100
                    or part["index"] in indices
                    or any(not isinstance(part[key], str) or DECIMAL.fullmatch(part[key]) is None
                           for key in ("start", "end"))
                    or int(part["start"]) >= int(part["end"])):
                raise WorkConnectionError("Invalid audit partition")
            indices.add(part["index"])
        return work

    def prepare_audit_commit(self, *, actor, actor_script, request_id, slot, attempt, head_hash, commitment):
        scope = _audit_scope(actor, request_id, slot, attempt, head_hash)
        if (not isinstance(actor_script, str) or AUDIT_SCRIPT.fullmatch(actor_script) is None
                or not isinstance(commitment, str) or SHA256_HEX.fullmatch(commitment) is None
                or commitment == "0" * 64):
            raise ValueError("Expected the local audit script and computed commitment")
        response = self._exchange("POST", "/v1/prepare", "PGN_LIGHT_PREPARE_V1",
                                  dict(scope, kind="audit_commit", commitment=commitment))
        proposal = response.get("proposal")
        if (response.get("kind") != "audit_commit" or response["head_hash"] != head_hash
                or not response["ready"] or type(proposal) is not dict
                or proposal.get("accepted") is not False or proposal.get("available") is not True
                or proposal.get("genesis") != self.genesis or proposal.get("parent") != head_hash
                or proposal.get("actor") != actor_script or proposal.get("request_id") != request_id
                or type(proposal.get("slot")) is not int or proposal["slot"] != slot
                or type(proposal.get("attempt")) is not int or proposal["attempt"] != attempt
                or "envelope" in proposal):
            raise WorkConnectionError("Work service returned a different audit commitment proposal")
        challenge = proposal.get("challenge")
        if not isinstance(challenge, str) or not 0 < len(challenge) <= 4096 or not challenge.isascii():
            raise WorkConnectionError("Invalid unsigned audit challenge")
        # The native signer independently reconstructs the challenge from local work.
        return challenge

    def submit_audit_commit(self, *, actor, request_id, slot, attempt, head_hash, commitment, signature):
        scope = _audit_scope(actor, request_id, slot, attempt, head_hash)
        if (not isinstance(commitment, str) or SHA256_HEX.fullmatch(commitment) is None
                or commitment == "0" * 64 or not isinstance(signature, str) or not 0 < len(signature) <= 2048):
            raise ValueError("Expected the computed audit commitment and local signature")
        receipt = self._exchange("POST", "/v1/submit-audit-commit", "PGN_LIGHT_AUDIT_COMMIT_STAGED_V1",
                                 dict(scope, commitment=commitment, signature=signature))
        if (not receipt["ready"] or receipt["head_hash"] != head_hash or receipt.get("request_id") != request_id
                or type(receipt.get("slot")) is not int or receipt["slot"] != slot
                or type(receipt.get("attempt")) is not int or receipt["attempt"] != attempt
                or receipt.get("commitment") != commitment):
            raise WorkConnectionError("Work service staged a different audit commitment")
        return receipt

    def sign_opening(self, *, actor, actor_script, request_id, slot, attempt, head_hash,
                     action, report_root, commitment, body, sign):
        """Sign a retained answer. Save the returned payload before staging it."""
        scope = _audit_scope(actor, request_id, slot, attempt, head_hash)
        if (type(body) is not bytes or not 0 < len(body) <= 65536
                or sha256(body).hexdigest() != commitment
                or (action == "reveal_report" and commitment != report_root)
                or action not in ("reveal", "reveal_report")):
            raise ValueError("Opening differs from the retained commitment")
        payload = dict(scope, action=action, body=body.hex())
        wanted = audit_challenge(genesis=self.genesis, parent=head_hash, request_id=request_id,
                                 report_root=report_root, actor_script=actor_script,
                                 action=action, slot=slot, attempt=attempt, body_hex=payload["body"])
        expected = dict(head_hash=head_hash, request_id=request_id, actor=actor_script,
                        action=action, slot=slot, attempt=attempt, ready=True)
        proposed = self._exchange("POST", "/v1/prepare-opening", "PGN_LIGHT_OPENING_PREPARE_V1", payload)
        if proposed.get("challenge") != wanted or any(type(proposed.get(key)) is not type(value)
                or proposed[key] != value for key, value in expected.items()):
            raise WorkConnectionError("Opening proposal differs from the retained local answer")
        return dict(payload, signature=sign(wanted))

    def stage_opening(self, payload, *, actor_script):
        """Stage or retry already signed bytes under their exact original head."""
        expected = {key: payload[key] for key in ("head_hash", "request_id", "action", "slot", "attempt")}
        expected.update(actor=actor_script, ready=True)
        receipt = self._exchange("POST", "/v1/submit-opening", "PGN_LIGHT_OPENING_STAGED_V1", payload)
        if any(type(receipt.get(key)) is not type(value) or receipt[key] != value
               for key, value in expected.items()):
            raise WorkConnectionError("Work service staged a different opening")
        return receipt
