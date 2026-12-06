"""Signed messages for the active Gold audit exchange."""

from hashlib import sha256

from report_commitment import canonical_bytes
from ticket_intent import scoped_audit_challenge

AUDIT_SLOTS_PER_TICKET = 3
MAX_PENDING_REPORTS = 4

def audit_draw_key(head, actor, request, slot):
    return sha256(bytes.fromhex(head + actor + request) + bytes((slot,))).digest()


def job_id(job):
    return sha256(b"PGN/GOLD/AUDIT-JOB/1\0" + canonical_bytes(job)).hexdigest()


def dialogue_challenge(chain, head, actor, action, body):
    domain = b"PGN/GOLD/AUDIT-DIALOGUE/1\0"
    message = sha256(domain + canonical_bytes({"action":action,"body":body})).hexdigest()
    return scoped_audit_challenge(chain,message,head,actor)
