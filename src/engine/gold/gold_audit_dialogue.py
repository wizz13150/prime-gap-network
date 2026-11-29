"""Canonical off-chain Gold audit messages consumed by the native verifier."""

from base64 import b64decode
from hashlib import sha256
import struct

from horizon_gold_proof import compact, push
from report_commitment import canonical_bytes
from ticket_intent import _id, _script, audit_challenge, scoped_audit_challenge


ASSIGNMENT = canonical_bytes({"lease_seconds": 86400, "schema": "PGN_AUDIT_ASSIGNMENT_V2"}).hex()


def serialize(data):
    return compact(len(data)) + data


def native_event(request, parent, actor, action, slot, body, proof):
    code = {"assign": 0, "commit": 1, "reveal": 2, "release": 3}[action]
    message = (b"\x01" + _id(request) + _id(parent) + struct.pack("<BBI", code, slot, 0)
               + _script(actor) + serialize(bytes.fromhex(body)) + serialize(b64decode(proof, validate=True)))
    return bytes(8) + serialize(b"\x6a" + push(b"PGNAUDIT-EVENT-1") + push(message))


def commitment_prefix(request, parent, actors, commits):
    out = bytearray()
    for slot, (actor, item) in enumerate(zip(actors, commits, strict=True)):
        out.extend(native_event(request, parent, actor, "assign", slot, ASSIGNMENT, item["assign_signature"]))
        out.extend(native_event(request, parent, actor, "commit", slot, item["body"], item["signature"]))
    return bytes(out)


def release_identity(genesis, parent, root, prefix):
    return sha256(serialize(b"PGN_DETACHED_AUDIT_RELEASE_V1") + _id(genesis)
                  + _id(parent) + _id(root) + prefix).hexdigest()


def sign_report_release(genesis, parent, request, root, actor, report, ordered_auditors, state, sign, verify,
                        *, batch_anchor=None):
    commits = state.get("commitments")
    if state.get("committed") != [0, 1] or type(commits) is not list or len(commits) != 2:
        raise ValueError("Both signed commitments are required to release a report")
    if batch_anchor is not None:
        _id(batch_anchor)
        if state.get("batch_anchor") != batch_anchor or tuple(ordered_auditors) != (actor, actor):
            raise ValueError("Report release needs both owner commitments at the verified batch")
    elif len(ordered_auditors) != 2 or len({actor, *ordered_auditors}) != 3:
        raise ValueError("Report release requires two distinct assigned auditors")
    for slot, (auditor, item) in enumerate(zip(ordered_auditors, commits, strict=True)):
        if (type(item) is not dict or item.keys() != {"actor", "body", "signature", "assign_signature"}
                or item["actor"] != auditor or type(item["body"]) is not str or len(item["body"]) != 64):
            raise ValueError("Audit commitment does not belong to the assigned signer")
        scope = dict(genesis=genesis, parent=parent, request_id=request, report_root=root,
                     actor_script=auditor, slot=slot, attempt=0)
        for action, data, proof in (("assign", ASSIGNMENT, item["assign_signature"]),
                                    ("commit", item["body"], item["signature"])):
            if not verify(auditor, audit_challenge(**scope, action=action, body_hex=data), proof):
                raise ValueError("An assigned auditor has an invalid commitment signature")
    prefix = commitment_prefix(request, parent, ordered_auditors, commits)
    identity = release_identity(genesis, parent, root, prefix)
    if identity != state.get("release_id") or sha256(report).hexdigest() != root:
        raise ValueError("Report release differs from the committed audit prefix or report")
    body = report.hex()
    challenge = audit_challenge(genesis=genesis, parent=parent, request_id=request, report_root=root,
                                actor_script=actor, action="reveal_report", slot=0, attempt=0, body_hex=body)
    return {"body": body, "signature": sign(challenge),
            "release_signature": sign(scoped_audit_challenge(genesis, identity, parent, actor))}
