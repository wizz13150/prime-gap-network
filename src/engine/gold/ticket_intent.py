"""Verify native ticket and report challenges before local signing."""

from dataclasses import dataclass
from hashlib import sha256
import re
import struct


TICKET_SECONDS = 24 * 60 * 60
HASH = re.compile(r"[0-9a-f]{64}\Z")
HEX = re.compile(r"(?:[0-9a-f]{2})+\Z")
CHALLENGE_TAG = "PGN/UNAPPROVED/SCRIPT-WORK/1"


@dataclass(frozen=True)
class TicketIntent:
    request_id: str
    challenge: str


@dataclass(frozen=True)
class ReportIntent:
    report_id: str
    challenge: str


def _id(value):
    if not isinstance(value, str) or not HASH.fullmatch(value) or value == "0" * 64:
        raise ValueError("Expected a canonical nonzero PGN identity")
    return bytes.fromhex(value)[::-1]


def _script(value):
    if not isinstance(value, str) or len(value) > 2 * 1024 * 1024 or not HEX.fullmatch(value):
        raise ValueError("Expected a canonical local signing or reward script")
    script = bytes.fromhex(value)
    length = len(script)
    if length < 253:
        size = bytes([length])
    elif length <= 0xffff:
        size = b"\xfd" + struct.pack("<H", length)
    else:
        size = b"\xfe" + struct.pack("<I", length)
    return size + script


def _tagged_hash(tag, serialized):
    tag_hash = sha256(tag.encode("ascii")).digest()
    # Core HashWriter::GetHash uses a second SHA-256 and displays uint256 reversed.
    return sha256(sha256(tag_hash + tag_hash + serialized).digest()).digest()[::-1].hex()


def signing_message(tag, serialized):
    """A message the protected Work key accepts to sign: its one prefix, then 64 hexadecimal digits (SignWork in
    native_work_signer.cpp refuses anything else). tag keeps the kinds of messages apart."""
    return CHALLENGE_TAG + ":" + _tagged_hash(tag, serialized)


def planned_report_intent(genesis, anchor, range_number, report_root, actor_script):
    scope = _id(genesis) + _id(anchor)
    domain = b"PGN_TICKET_LANE_REPORT_V1"
    report_id = sha256(bytes([len(domain)]) + domain + scope +
                       struct.pack("<Q", range_number) + _id(report_root)).hexdigest()
    context = _id(genesis) + _id(report_id) + _id(anchor) + _script(actor_script)
    return ReportIntent(report_id, CHALLENGE_TAG + ":" + _tagged_hash(CHALLENGE_TAG, context))


def genesis_audit_seed(genesis, request, report_root, quotes):
    """Derive the native audit seed from two canonical signed nonce quotes."""
    if not isinstance(quotes, str) or not 136 <= len(quotes) <= 2048:
        raise ValueError("Expected bounded signed audit quotes")
    wire = bytes.fromhex(quotes)
    if wire.hex() != quotes:
        raise ValueError("Expected canonical signed audit quotes")
    offset = 0
    nonces = []
    for _ in range(2):
        if offset + 33 >= len(wire):
            raise ValueError("Truncated audit quote")
        nonces.append(wire[offset:offset + 32])
        offset += 32
        size = wire[offset]
        offset += 1
        if size == 253 and offset + 2 <= len(wire):
            size, = struct.unpack_from("<H", wire, offset)
            offset += 2
            if size < 253:
                raise ValueError("Noncanonical audit signature length")
        elif size >= 253:
            raise ValueError("Invalid audit signature length")
        if not size or offset + size > len(wire):
            raise ValueError("Incomplete audit signature")
        offset += size
    if offset != len(wire) or nonces[0] == nonces[1] or any(not any(nonce) for nonce in nonces):
        raise ValueError("Expected exactly two distinct audit nonces")
    return _tagged_hash("PGN/GENESIS-AUDIT-SEED/1",
                        _id(genesis) + _id(request) + _id(report_root) + b"".join(nonces))


def scoped_audit_challenge(genesis, identity, parent, signer):
    payload = _id(genesis) + _id(identity) + _id(parent) + _script(signer)
    return CHALLENGE_TAG + ":" + _tagged_hash(CHALLENGE_TAG, payload)


def worker_ticket_challenge(genesis, plan, head, actor, worker):
    """A miner's signed request for its own ticket on an issuer-free chain, naming the card (voie B).

    Worker 0 is exactly the early ticket challenge of round 0 (unchanged for every existing miner). Another
    worker signs its number too, so the request cannot be replayed for another card (Fable design review, S2)."""
    if type(worker) is not int or not 0 <= worker < 64:
        raise ValueError("Invalid worker number")
    if not worker:
        return early_ticket_challenge(genesis, plan, 0, head, actor)
    identity = _tagged_hash("PGN/GOLD/WORKER-TICKET/1", _id(plan) + struct.pack("<IB", 0, worker))
    return scoped_audit_challenge(genesis, identity, head, actor)


def early_ticket_challenge(genesis, plan, round_index, head, actor, issuer=None):
    fields = _id(plan) + struct.pack("<I", round_index)
    if issuer is None:
        identity = _tagged_hash("PGN/GOLD/EARLY-TICKET/1", fields)
    else:
        identity = _tagged_hash("PGN/GOLD/EARLY-TICKET/2", fields + _script(issuer))
    return scoped_audit_challenge(genesis, identity, head, actor)


def assigned_ticket_challenge(genesis, anchor, request, range_number, owner, issuer, generation, expires):
    if not isinstance(generation, str) or not re.fullmatch(r"[0-9a-f]{32}", generation):
        raise ValueError("Expected the exact reservation generation")
    fields = _id(request) + struct.pack("<QQ", range_number, expires) + _script(owner) + bytes.fromhex(generation)
    identity = _tagged_hash("PGN/GOLD/TICKET-ASSIGNMENT/1", fields)
    return scoped_audit_challenge(genesis, identity, anchor, issuer)


def genesis_audit_nonce_challenge(genesis, request, report_root, slot, nonce, auditor):
    if type(slot) is not int or slot not in (0, 1):
        raise ValueError("Expected one of the two audit slots")
    chain = _id(genesis)
    identity = _tagged_hash("PGN/GENESIS-AUDIT-NONCE/1",
                            chain + _id(request) + _id(report_root) + struct.pack("<I", slot) + _id(nonce))
    return scoped_audit_challenge(genesis, identity, genesis, auditor)


def validate_ticket_challenge(proposal, *, genesis, anchor, anchor_height,
                              miner_script, reward_script, timed_lease):
    """Bind an unsigned remote proposal to locally selected ticket parameters."""
    if type(anchor_height) is not int or not 0 <= anchor_height <= 0x7fff_ffff:
        raise ValueError("Invalid ticket anchor height")
    if type(timed_lease) is not bool:
        raise ValueError("Expected the known ticket lease policy")
    version = 2 if timed_lease else 1
    lease = TICKET_SECONDS if timed_lease else 0
    expected = {
        "schema": "PGN_TICKET_REQUEST_RPC_V2",
        "genesis": genesis,
        "anchor": anchor,
        "anchor_height": anchor_height,
        "miner_script": miner_script,
        "reward_script": reward_script,
        "request_body_version": version,
        "deadline_clock": "median_chain_time" if timed_lease else "ledger_height",
        "lease_seconds": lease,
    }
    if not isinstance(proposal, dict) or "envelope" in proposal:
        raise ValueError("Expected an unsigned ticket proposal")
    for field, value in expected.items():
        if type(proposal.get(field)) is not type(value) or proposal[field] != value:
            raise ValueError(f"Ticket proposal differs from the local {field}")

    chain_bytes, anchor_bytes = _id(genesis), _id(anchor)
    mining_script = _script(miner_script)
    payload = chain_bytes + anchor_bytes + struct.pack("<i", anchor_height) + mining_script + _script(reward_script)
    if timed_lease:
        payload += struct.pack("<I", lease)
    request_id = _tagged_hash(f"PGN/UNAPPROVED/TICKET-REQUEST/{version}", payload)
    challenge = CHALLENGE_TAG + ":" + _tagged_hash(CHALLENGE_TAG, chain_bytes + _id(request_id) + anchor_bytes + mining_script)
    if proposal.get("request_id") != request_id or proposal.get("challenge") != challenge:
        raise ValueError("Ticket challenge does not match the native preimage")
    return TicketIntent(request_id, challenge)


def validate_report_challenge(proposal, *, genesis, parent, request_id, ticket, report_root, miner_script):
    """Bind a report proposal to the locally computed result and assigned ticket."""
    expected = {"genesis": genesis, "parent": parent, "request_id": request_id,
                "ticket": ticket, "report_root": report_root}
    if (type(proposal) is not dict or "envelope" in proposal or proposal.get("accepted") is not False
            or any(proposal.get(field) != value for field, value in expected.items())):
        raise ValueError("Report proposal differs from the local assignment or result")
    chain_bytes = _id(genesis)
    report_id = _tagged_hash("PGN/REPORT-COMMITMENT/1",
                             chain_bytes + _id(request_id) + _id(ticket)[::-1] + _id(report_root))
    payload = chain_bytes + _id(report_id) + _id(parent) + _script(miner_script)
    challenge = CHALLENGE_TAG + ":" + _tagged_hash(CHALLENGE_TAG, payload)
    if proposal.get("report_id") != report_id or proposal.get("challenge") != challenge:
        raise ValueError("Report challenge does not match the native preimage")
    return ReportIntent(report_id, challenge)


def audit_challenge(*, genesis, parent, request_id, report_root, actor_script, action, slot, attempt, body_hex):
    """Reconstruct the native audit event and signature scope from the local answer."""
    actions = {"assign": 0, "commit": 1, "reveal": 2, "reveal_report": 3}
    if (action not in actions or type(slot) is not int or slot not in (0, 1)
            or type(attempt) is not int or not 0 <= attempt < 1 << 32
            or action == "reveal_report" and (slot != 0 or attempt != 0)
            or not isinstance(body_hex, str) or not 0 < len(body_hex) <= 131072
            or action == "commit" and len(body_hex) != 64):
        raise ValueError("Expected a bounded native audit event scope")
    chain = _id(genesis)
    actor = _script(actor_script)
    event = _tagged_hash("PGN/AUDIT-EVENT/1", chain + _id(report_root) + _id(request_id)
                         + struct.pack("<BBI", actions[action], slot, attempt) + actor + _script(body_hex))
    return CHALLENGE_TAG + ":" + _tagged_hash(CHALLENGE_TAG, chain + _id(event) + _id(parent) + actor)
