"""Bind a planned scientific claim to the miner's own report before signing."""

from hashlib import sha256
import struct

from horizon_gold_proof import assemble, build, canonical_hex, compact, push
from ticket_intent import _id, scoped_audit_challenge


MAX_PROOF_HEX = 512 * 1024


def pushed_payload(script, tag):
    prefix = b"\x6a" + push(tag)
    if not script.startswith(prefix) or len(script) <= len(prefix):
        raise ValueError("Unexpected Gold envelope")
    offset = len(prefix)
    opcode = script[offset]
    offset += 1
    if opcode > 75:
        widths = {76: 1, 77: 2, 78: 4}
        if opcode not in widths:
            raise ValueError("Unexpected Gold envelope push")
        width = widths[opcode]
        size = int.from_bytes(script[offset:offset + width], "little")
        offset += width
    else:
        size = opcode
    payload = script[offset:]
    if size != len(payload) or prefix + push(payload) != script:
        raise ValueError("Noncanonical Gold envelope push")
    return payload


def integer(value):
    limit = 32
    if type(value) is not str or not value.isascii() or not value.isdecimal() or len(value) > 78:
        raise ValueError("Expected a bounded canonical scientific integer")
    n = int(value)
    if str(n) != value or n.bit_length() > limit * 8:
        raise ValueError("Expected a bounded canonical scientific integer")
    data = n.to_bytes((n.bit_length() + 7) // 8, "big")
    return compact(len(data)) + data


def verified_challenge(work, genesis, parent, actor, report):
    computed = report["computed"]
    start, end = computed["start"], computed["end"]
    length = str(int(end) - int(start))
    expected = {"genesis": genesis, "parent": parent, "ticket": report["ticket"], "start": start,
                "length": length, "request_id": report["request_id"], "miner_script": actor,
                "reward_script": actor, "segments": 100, "accepted": False}
    if any(work.get(key) != value for key, value in expected.items()):
        raise ValueError("Scientific work differs from the owned report and reward scope")
    policy = pushed_payload(canonical_hex(work["science_policy_script"]), b"PGNSCIENCE-POLICY-UNAPPROVED-1")
    policy_prefix = b"PGN/SCIENCE-POLICY/1\0" + struct.pack("<I", 100)
    if not policy.startswith(policy_prefix):
        raise ValueError("Unexpected native Gold policy")
    parameters = policy[len(policy_prefix):]
    target = integer(work["target_numerator"]) + integer(work["target_denominator"])
    if len(parameters) != 88 + len(target) or parameters[88:] != target:
        raise ValueError("Scientific target differs from its native policy")
    context = (b"PGN/UNAPPROVED/SCIENTIFIC-WORK/1\0" + _id(genesis) + canonical_hex(report["ticket"], 32)
               + integer(start) + integer(length) + struct.pack("<I", 100)
               + canonical_hex(work["report_root"], 32) + parameters)
    identity = sha256(context).digest()[::-1].hex()
    challenge = scoped_audit_challenge(genesis, identity, parent, actor)
    if work["work_id"] != identity or work["challenge"] != challenge:
        raise ValueError("Gateway scientific challenge differs from the native preimage")
    return challenge


def sign_publication(work, genesis, parent, actor, report, lower, builder, sign, *, evidence=None):
    challenge = verified_challenge(work, genesis, parent, actor, report)
    if evidence is None:
        evidence = build(builder, work, report["computed"], lower)
    if evidence["lower_prime"] != str(lower) or evidence["details_root"] != work["report_root"]:
        raise ValueError("Built evidence differs from the signed Gold report")
    return assemble(work, evidence, sign(challenge))
