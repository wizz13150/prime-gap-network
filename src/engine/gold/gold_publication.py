"""Bind a planned scientific claim to the miner's own report before signing."""

from hashlib import sha256
import struct

from horizon_gold_proof import assemble, build, canonical_hex, compact, push
from ticket_intent import _id, scoped_audit_challenge


MAX_PROOF_HEX = 512 * 1024
SCIENCE_BLOCK = b"PGN/SCIENCE-BLOCK/1\0"
AUDITED_GOLD_BLOCK = b"PGN/SCIENCE-BLOCK/2\0"


def validate_gold_publication_quote(quote):
    """Validate the optional header-time target independently of the ticket target."""
    if (type(quote) is not dict or quote.keys() != {"target_numerator", "target_denominator", "header_time"}
            or type(quote["header_time"]) is not int or not 0 < quote["header_time"] < 2**63):
        raise ValueError("Malformed Gold publication quote")
    raw = (quote["target_numerator"], quote["target_denominator"])
    if any(type(value) is not str or not 0 < len(value) <= 8 or not value.isascii()
           or not value.isdecimal() or value[0] == "0" for value in raw):
        raise ValueError("Malformed Gold publication target")
    numerator, denominator = map(int, raw)
    if numerator > 64 * denominator or numerator * 65536 % denominator:
        raise ValueError("Gold publication target is outside the native Q16 contract")
    return quote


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


def validate_gold_candidate(candidate):
    if type(candidate) is not dict or set(candidate) != {"lower_prime", "gap"}:
        raise ValueError("Expected one exact Gold candidate")
    for value in candidate.values():
        integer(value)
        if value == "0":
            raise ValueError("Gold candidate integers must be positive")


def verified_challenge(work, genesis, parent, actor, report, *, gold_candidate=None):
    computed = report["computed"]
    start, end = computed["start"], computed["end"]
    length = str(int(end) - int(start))
    expected = {"genesis": genesis, "parent": parent, "ticket": report["ticket"], "start": start,
                "length": length, "request_id": report["request_id"], "miner_script": actor,
                "reward_script": actor, "segments": 100, "accepted": False}
    if (any(work.get(key) != value for key, value in expected.items())
            or work.get("gold_candidate") != gold_candidate):
        raise ValueError("Scientific work differs from the owned report and reward scope")
    if "header_time" in work and (type(work["header_time"]) is not int or not 0 < work["header_time"] < 1 << 63):
        raise ValueError("Scientific work has an invalid candidate timestamp")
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
    identity = sha256(context).digest()
    if gold_candidate is not None:
        validate_gold_candidate(gold_candidate)
        lower, gap = (gold_candidate[key] for key in ("lower_prime", "gap"))
        encoded = integer(lower) + integer(gap)
        if not int(start) <= int(lower) < int(end) or int(gap) <= 0:
            raise ValueError("Gold candidate is outside the owned work")
        identity = sha256(b"PGN/AUDITED-GOLD-WORK/1\0" + identity + encoded).digest()
    identity = identity[::-1].hex()
    challenge = scoped_audit_challenge(genesis, identity, parent, actor)
    if work["work_id"] != identity or work["challenge"] != challenge:
        raise ValueError("Gateway scientific challenge differs from the native preimage")
    return challenge


def catalogue_evidence_input(computed, candidate):
    """Use exactly one selected pair for its native certificate, independent of the later claim."""
    validate_gold_candidate(candidate)
    lower, gap = int(candidate["lower_prime"]), int(candidate["gap"])
    return {**computed, "best": [{**candidate, "gap": gap, "upper_prime": str(lower + gap)}]}


def sign_publication(work, genesis, parent, actor, report, lower, builder, sign, *, evidence=None,
                     membership=None, gold_candidate=None):
    if membership is not None and gold_candidate is None:
        raise ValueError("Individual Gold signing requires its exact membership")
    challenge = verified_challenge(work, genesis, parent, actor, report, gold_candidate=gold_candidate)
    if gold_candidate is not None and gold_candidate["lower_prime"] != str(lower):
        raise ValueError("Gold candidate differs from the selected gap")
    if membership is not None:
        from horizon_gold_candidates import combined_scientific_root

        if combined_scientific_root(membership["legacy_root"], membership["root"]) != work["report_root"]:
            raise ValueError("Gold membership differs from the owned report commitment")
        if evidence is None:
            # Reuse the native certificate builder. Only its mathematical
            # certificate is used. The submitted inclusion proof comes from
            # the complete pre-audit catalogue, independently checked by Core.
            evidence = build(builder, work, catalogue_evidence_input(report["computed"], gold_candidate), lower)
        if evidence["lower_prime"] != str(lower):
            raise ValueError("Built certificate differs from the selected Gold")
        return assemble(work, evidence, sign(challenge), membership=membership)
    if evidence is None:
        evidence = build(builder, work, report["computed"], lower)
    if evidence["lower_prime"] != str(lower) or evidence["details_root"] != work["report_root"]:
        raise ValueError("Built evidence differs from the signed Gold report")
    return assemble(work, evidence, sign(challenge))
