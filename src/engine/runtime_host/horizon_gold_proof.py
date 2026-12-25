"""Canonical native Gold proof assembly; Core alone verifies and accepts payment."""
import base64
import json
import os
from pathlib import Path
from horizon_bounded_child import run as bounded_child

def compact(number):
    if not 0 <= number < 1 << 64:
        raise ValueError("Invalid compact size")
    if number < 253:
        return bytes([number])
    size, prefix = (2, 253) if number <= 65535 else (4, 254) if number <= 0xffffffff else (8, 255)
    return bytes([prefix]) + number.to_bytes(size, "little")

def canonical_hex(text, length=None):
    value = bytes.fromhex(text)
    if value.hex() != text or (length is not None and len(value) != length):
        raise ValueError("Canonical bounded hex required")
    return value

def push(value):
    size = len(value)
    if size <= 75:
        return bytes([size]) + value
    if size <= 255:
        return b"\x4c" + bytes([size]) + value
    if size <= 65535:
        return b"\x4d" + size.to_bytes(2, "little") + value
    if size <= 4 * 1024 * 1024:
        return b"\x4e" + size.to_bytes(4, "little") + value
    raise ValueError("Proof script exceeds budget")

def proof_builder_for(bundle):
    bundle = Path(bundle)
    suffix = ".exe" if os.name == "nt" else ""
    entry = bundle / "bin" / ("pgn-gap-evidence" + suffix)
    native = bundle.parent / ("pgn-native-gap-evidence" + suffix)
    return native if native.is_file() else entry

def assemble(work, evidence, signature, *, membership=None):
    if evidence.get("verified") is not True or evidence.get("network_accepted") is not False:
        raise ValueError("Exact local gap evidence is required")
    root = canonical_hex(work["report_root"], 32)
    signed = base64.b64decode(signature, validate=True)
    if base64.b64encode(signed).decode() != signature or not 0 < len(signed) <= 10000:
        raise ValueError("Canonical bounded BIP322 signature required")
    scientific = canonical_hex(evidence["scientific_bytes"])
    def field(value):
        return compact(len(value)) + value
    request = canonical_hex(work["request_id"], 32)[::-1]
    if membership is not None:
        from horizon_gold_candidates import combined_scientific_root

        legacy = canonical_hex(membership["legacy_root"], 32)
        if combined_scientific_root(legacy.hex(), membership["root"]) != root.hex():
            raise ValueError("Gold membership differs from the audited details commitment")
        count, index = membership["count"], membership["index"]
        siblings = [canonical_hex(s, 32) for s in membership["siblings"]]
        if (type(count) is not int or type(index) is not int or not 0 <= index < count < 1 << 64
                or len(siblings) > 64 or not scientific):
            raise ValueError("Invalid retained Gold position")
        payload = (b"PGN/SCIENCE-BLOCK/2\0" + request + root + field(signed) + legacy
                   + count.to_bytes(8, "little") + index.to_bytes(8, "little")
                   + compact(len(siblings)) + b"".join(siblings) + field(scientific))
        return (b"\x6a" + push(b"PGNPROOF-UNAPPROVED-1") + push(payload)).hex()
    if canonical_hex(evidence["details_root"], 32) != root:
        raise ValueError("Evidence root differs from the audited details commitment")
    segment = canonical_hex(evidence["segment_bytes"])
    siblings = [canonical_hex(s, 32) for s in evidence["siblings"]]
    if not 0 <= evidence["segment_index"] < 100 or len(siblings) > 32 or not 0 <= evidence["record_index"] < 100:
        raise ValueError("Invalid committed gap position")
    payload = (b"PGN/SCIENCE-BLOCK/1\0" + request + root + field(signed) + field(segment) + evidence["segment_index"].to_bytes(4, "little") + compact(len(siblings)) + b"".join(siblings) + evidence["record_index"].to_bytes(8, "little") + field(scientific))
    return (b"\x6a" + push(b"PGNPROOF-UNAPPROVED-1") + push(payload)).hex()

def _builder_reply(builder, request, timeout=40):
    builder = Path(builder)
    if not builder.is_file():
        raise RuntimeError("The native exact evidence builder is unavailable")
    result = bounded_child([str(builder)], json.dumps(request,allow_nan=False).encode(), timeout=timeout)
    try:
        evidence = json.loads(result.stdout)
    except (ValueError,UnicodeError) as error:
        raise RuntimeError("The native proof helper returned no valid evidence") from error
    if not isinstance(evidence,dict):
        raise ValueError("Native proof evidence must be an object")
    if result.returncode:
        raise RuntimeError(evidence.get("error", "Exact gap proof was not produced"))
    return evidence


def build(builder, work, computed, lower, *, timeout=40):
    evidence = _builder_reply(builder, dict(work=work, computed=computed, lower_prime=str(lower)), timeout)
    if evidence.get("verified") is not True:
        raise RuntimeError(evidence.get("error", "Exact gap proof was not produced"))
    return evidence


def scientific_commitment(builder, work, computed):
    evidence = _builder_reply(builder, dict(work=work, computed=computed, commit_only=True))
    if (evidence.get("schema") != "PGN_NATIVE_GAP_COMMITMENT_V1" or evidence.get("network_accepted") is not False
            or evidence.get("ticket") != work["ticket"]):
        raise ValueError("Native scientific commitment belongs to another report")
    root = evidence.get("details_root")
    if type(root) is not str or not any(canonical_hex(root, 32)):
        raise ValueError("Invalid native scientific commitment")
    return root
