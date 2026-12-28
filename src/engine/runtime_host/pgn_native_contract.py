"""Release67..95 Python/Native threshold and checkpoint contract.
No Driver import. Native observations are bound by query_plan after execution.
Logical ranges are lazy; each native child stays within one high word and policy interval.
"""

from pathlib import Path
import os
import json, re, struct
from pgn_threshold_policy import pin_range, verify_pin, at_position
from pgn_artifact_lease import file_digest, program_file
from pgn_gpu_release_pins import OPENCL_IMAGES, TURING_IMAGES, TURING_PROOF_MANIFESTS

PROTOCOL = "PGN_NATIVE_GAP_RUNTIME_V1"
MODULE_SCHEMA = "PGN_NATIVE_MODULE_METADATA_V1"
LOW = 1 << 66
HIGH = 1 << 95
MAX_GAP = 2147483647
from pgn_threshold_pointwise import MINIMUM_GAP as MINIMUM_POLICY_GAP


def encode_target_q16(work):
    """Encode the native header/display ID; the proof keeps its exact fraction.

    Decimal hourly targets (e.g.138/5) are not binary fixed-point fractions.
    Native encodes their identifier by ceiling, without changing the signed
    numerator/denominator used for scientific proof verification.
    """
    values=[]
    for field in ('target_numerator','target_denominator'):
        value=work[field]
        if type(value)is int:
            number=value
        elif (type(value)is str and 0<len(value)<=64 and value.isascii()
              and value.isdecimal() and (value=='0'or value[0]!='0')):
            number=int(value)
        else:
            raise ValueError('Canonical positive scientific target fraction required')
        if number<=0 or number.bit_length()>256:
            raise ValueError('Canonical positive scientific target fraction required')
        values.append(number)
    numerator,denominator=values
    if numerator>64*denominator:raise ValueError('Scientific target exceeds native header range')
    return (numerator*65536+denominator-1)//denominator


def logical_range(start, end):
    start, end = int(start), int(end)
    if not LOW <= start < end <= HIGH:
        raise ValueError("Require2^66 <= START < END <=2^95 (67..95-bit range)")
    return start, end


def admitted_range(start, end):
    start, end = logical_range(start, end)
    if start >> 64 != (end - 1) >> 64:
        raise ValueError("A native child must stay within one high word")
    return start, end


def requested_gap(value):
    if str(value).strip().lower() == "auto":
        return "auto"
    if isinstance(value, bool):
        raise ValueError(f"MIN_GAP is Auto or integer{MINIMUM_POLICY_GAP}..2147483647")
    text = str(value).strip()
    if not text.isdecimal() or not MINIMUM_POLICY_GAP <= int(text) <= MAX_GAP:
        raise ValueError(f"MIN_GAP is Auto or integer{MINIMUM_POLICY_GAP}..2147483647")
    return int(text)


def override_gap(value):
    if value is None or value == "":
        return None
    gap = requested_gap(value)
    if gap == "auto":
        raise ValueError(
            f"COUNT_GAP/DETAIL_GAP are blank or integer{MINIMUM_POLICY_GAP}..2147483647"
        )
    return gap


def fields(start, end, minimum="auto", count=None, detail=None, pin=None, *,
           retention_policy="POINTWISE_RETAINED_MERIT_20_5"):
    start, end = logical_range(start, end)
    if pin is None:
        pin = pin_range(
            start,
            end,
            requested_gap(minimum),
            override_gap(count),
            override_gap(detail),
            policy_id=retention_policy,
        )
    else:
        verify_pin(pin, start, end)
    for segment in pin["segments"]:
        if any(
            not 30 <= int(segment[key]) <= MAX_GAP
            for key in ("base_gap", "count_gap", "detail_gap", "effective_gap_min")
        ):
            raise ValueError("Pinned threshold exceeds native integer domain")
    result = _fields_for_segment(pin, at_position(pin, start))
    result["emit_min_gap"] = min(
        min(int(s["count_gap"]), int(s["detail_gap"])) for s in pin["segments"]
    )
    return result


def _fields_for_segment(pin, s):
    return {
        "native_protocol": PROTOCOL,
        "threshold_policy": pin,
        "min_gap_requested": pin["requested"],
        "count_gap_requested": pin["count_override"],
        "detail_gap_requested": pin["detail_override"],
        "min_gap": int(s["base_gap"]),
        "count_gap": int(s["count_gap"]),
        "detail_gap": int(s["detail_gap"]),
        "effective_gap_min": int(s["effective_gap_min"]),
        "emit_min_gap": min(int(s["count_gap"]), int(s["detail_gap"])),
    }


def piece_fields(pin, start, end):
    """Bind one physical word/threshold interval to its immutable logical policy."""
    start, end = admitted_range(start, end)
    verify_pin(pin)
    if not int(pin["start"]) <= start < end <= int(pin["end"]):
        raise ValueError("Physical work is outside its logical range")
    segment = at_position(pin, start)
    if end > int(segment["end"]):
        raise ValueError("Physical work crosses a retained-gap transition")
    if (start & ((1 << 64) - 1)) < start % 30:
        raise ValueError(
            "The initial short fragment requires an exact prefix certificate"
        )
    if any(
        not 30 <= int(segment[key]) <= MAX_GAP
        for key in ("base_gap", "count_gap", "detail_gap", "effective_gap_min")
    ):
        raise ValueError("Physical threshold is outside the native integer domain")
    return _fields_for_segment(pin, segment)


def require_new_configuration(config):
    if config.get("native_protocol") != PROTOCOL or not isinstance(
        config.get("threshold_policy"), dict
    ):
        raise ValueError(
            "Legacy session/checkpoint is preserved as read-only history. It cannot resume on the new dynamic-threshold worker; an explicit compatible migration is required."
        )
    f = fields(int(config["start"]), int(config["end"]), pin=config["threshold_policy"])
    for key in ("min_gap", "count_gap", "detail_gap"):
        if int(config[key]) != f[key]:
            raise ValueError(
                "Saved scalar threshold differs from its frozen policy: " + key
            )
    for key in ("min_gap_requested", "count_gap_requested", "detail_gap_requested"):
        if config.get(key) != f[key]:
            raise ValueError("Saved raw threshold request changed: " + key)
    return f


def magic(gap):
    gap = int(gap)
    if not 30 <= gap <= MAX_GAP:
        raise ValueError("Invalid Native checkpoint gap")
    return b"PGNS" + struct.pack("<I", gap)


def checked_checkpoint(data, identity, position=None, tests=None):
    if len(data) != 64:
        raise ValueError("Native checkpoint must be exactly64 bytes")
    if identity.get("native_protocol") != PROTOCOL:
        raise ValueError(
            "Legacy checkpoint is history-only, not a dynamic-worker resume"
        )
    m, low, high, length, p, t, last_low, last_high = struct.unpack("<8s7Q", data)
    start = int(identity["start"])
    if (m, low, high, length) != (
        magic(identity["gap_min"]),
        start & ((1 << 64) - 1),
        start >> 64,
        int(identity["length"]),
    ):
        raise ValueError("Checkpoint/input/effective-gap identity mismatch")
    if (
        not 0 <= p <= length
        or (position is not None and p != int(position))
        or (tests is not None and t != int(tests))
    ):
        raise ValueError("Checkpoint/progress identity mismatch")
    return p, t


def file_sha(path):
    return file_digest(path)


def _digest(value):
    text = str(value).upper()
    if not re.fullmatch("[0-9A-F]{64}", text) or len(set(text)) < 2:
        raise ValueError("Missing/unpaid module fingerprint")
    return text


# RTX 40 (Ada, compute capability 8.9) has images of its own, so the sm86 images stay as published.
# Their GPU code is sm_86 (hence build_arch 86); only the device admission in search_worker.cu differs.
# The installed updaters refuse any new *.module.json name: these images ship without that file and
# their metadata is here. An empty SHA-256 means that the image is not qualified yet. The Windows one
# is also in src/mining/prime_gap_engine.cpp. K32 is for the 8 GB cards, where K64 does not fit.
ADA_ARCHITECTURE = 89
ADA_PROFILES = (64, 32)
ADA_IMAGES = {
    "windows": "E7741D5189C017D40DEA7E12809A482E906B4C09E78B8D036D038244EA5CD2E5",
    "linux": "F011935EAEAC6CCF83D4EB8FAAA3010F852D6835E946DC25CCE5BB70A9B2AED4",
}
ADA_PROOF_MANIFESTS = {
    "windows": "644757BFD0525FA65E5F2D479E4D0F734A5A714CAFB3097C9EBAC47467832F19",
    "linux": "493948691171CBAEA3FAA7F3D9E156BA41F3CBDA7B2E768EB7AB0AA60C46B8E0",
}

OPENCL_ARCHITECTURE = 0
OPENCL_PROFILES = (64, 32, 16, 8)
OPENCL_HIGH_WORD_END = 128
OPENCL_DEVICE_ID = re.compile(
    r"OPENCL-(?:UUID-[0-9a-f]{8}(?:-[0-9a-f]{4}){3}-[0-9a-f]{12}"
    r"|PCI-[0-9a-f]{4}:[0-9a-f]{2}:[01][0-9a-f]\.[0-7])"
)


def opencl_identity(value):
    return isinstance(value, str) and OPENCL_DEVICE_ID.fullmatch(value) is not None


def opencl_file_id(value):
    if not opencl_identity(value):
        raise ValueError("An exact OpenCL device identity is required")
    return value.replace(":", "-").replace(".", "-")


def opencl_identity_from_file_id(value):
    if not isinstance(value, str):
        return None
    identity = value
    if value.startswith("OPENCL-PCI-"):
        parts = value.removeprefix("OPENCL-PCI-").split("-", 3)
        if len(parts) != 4:
            return None
        identity = "OPENCL-PCI-" + ":".join(parts[:3]) + "." + parts[3]
    return identity if opencl_identity(identity) and opencl_file_id(identity) == value else None


def opencl_image(worker):
    images = OPENCL_IMAGES["windows" if os.name == "nt" else "linux"]
    if images:
        try:
            image = file_digest(worker, release_artifact=True)
        except FileNotFoundError:
            image = None
        if image in images:
            return image, _digest(images[image])
    raise ValueError("No qualified OpenCL engine is available for this card.")


TURING_ARCHITECTURE = 75
TURING_PROFILES = (64, 32, 16, 8)
TURING_SOURCE_MANIFEST = "FD2AB9628DD4EA8C8FB7762FFD4A9BE63543DB9FFE621CEF8EE6250B7F03BAA7"
ADA_SOURCE_MANIFEST = "96C600D3486DED57B400FCD4428E904F6A3743E49F587DC85E93847D9FFDDE13"


def dedicated_metadata(worker):
    """Authenticate an image whose metadata is part of the controller."""
    name = re.fullmatch(r"prime-gap-worker-sm(75|89)-k(\d+)(?:\.exe)?", worker.name)
    if name is None:
        return None
    architecture, profile = map(int, name.groups())
    images = {
        ADA_ARCHITECTURE: ("RTX 40", 86, ADA_PROFILES, ADA_IMAGES, ADA_PROOF_MANIFESTS,
                           ADA_SOURCE_MANIFEST),
        TURING_ARCHITECTURE: ("Turing (RTX 20 / GTX 16)", 75, TURING_PROFILES,
                              TURING_IMAGES, TURING_PROOF_MANIFESTS, TURING_SOURCE_MANIFEST),
    }
    label, build_arch, profiles, digests, proof_manifests, source = images[architecture]
    platform = "windows" if os.name == "nt" else "linux"
    digest, proof = digests[platform], proof_manifests[platform]
    if profile not in profiles or not (digest and proof and source):
        raise ValueError(f"This version has no qualified engine for {label} cards")
    if not program_file(worker).is_file():
        raise ValueError(f"The {label} engine file is missing, please reinstall PGN Horizon: " + worker.name)
    if file_digest(worker, release_artifact=True) != digest:
        raise ValueError(f"The {label} engine file is damaged, please reinstall PGN Horizon: " + worker.name)
    return dict(
        schema=MODULE_SCHEMA,
        resident_job_schema="SCOUT_RESIDENT_JOB_V1",
        image_sha256=digest,
        source_manifest_sha256=source,
        gap_runtime_schema=PROTOCOL,
        profile_k=profile,
        build_arch=build_arch,
        exact_proof_manifest_sha256=proof,
    )


def ada_metadata(worker):
    """Built-in metadata of an RTX 40 image, or None for any other worker."""
    if not worker.name.startswith("prime-gap-worker-sm89-"):
        return None
    return dedicated_metadata(worker)


def verify_exact_proof_runtime(proof_root, expected_sha256, *, resolve_file=Path):
    manifest = resolve_file(proof_root / "manifest.json")
    if (
        not manifest.is_file()
        or manifest.stat().st_size > 32768
        or file_digest(manifest, release_artifact=True) != _digest(expected_sha256)
    ):
        raise ValueError("Exact proof runtime manifest is missing or changed")
    proof = json.loads(manifest.read_text(encoding="utf-8"))
    if (
        proof.get("schema") != "SCOUT_EXACT_PROOF_RUNTIME_V1"
        or not isinstance(proof.get("libraries"), list)
        or not 1 <= len(proof["libraries"]) <= 16
    ):
        raise ValueError("Invalid exact proof runtime manifest")
    for item in proof["libraries"]:
        name = item.get("file", "")
        if not name or Path(name).name != name:
            raise ValueError("Bundled exact proof library is missing or changed")
        path = resolve_file(proof_root / name)
        if (
            not path.is_file()
            or path.stat().st_size != item["bytes"]
            or file_digest(path, release_artifact=True) != _digest(item["sha256"])
        ):
            raise ValueError("Bundled exact proof library is missing or changed")


def module_metadata(worker):
    worker = Path(worker).resolve()
    opencl = re.fullmatch(r"prime-gap-worker-opencl-k(8|16|32|64)(?:\.exe)?", worker.name)
    if opencl:
        image, source = opencl_image(worker)
        return dict(schema=MODULE_SCHEMA, gap_runtime_schema=PROTOCOL,
                    resident_job_schema="SCOUT_RESIDENT_JOB_V1",
                    image_sha256=image, source_manifest_sha256=source,
                    profile_k=int(opencl[1]), build_arch=OPENCL_ARCHITECTURE)
    m = dedicated_metadata(worker)
    allowed_build_arches = (86, 120) if m is None else (m["build_arch"],)
    if m is None:
        sidecar = worker.with_name(worker.name + ".module.json")
        if not sidecar.is_file() or sidecar.stat().st_size > 32768:
            raise ValueError("Missing/oversized portable module metadata: " + str(sidecar))
        file_digest(sidecar, release_artifact=True)
        m = json.loads(sidecar.read_text(encoding="utf-8"))
    if m.get("schema") != MODULE_SCHEMA or m.get("gap_runtime_schema") != PROTOCOL:
        raise ValueError("Unbound Native module metadata schema")
    m["image_sha256"] = _digest(m.get("image_sha256"))
    m["source_manifest_sha256"] = _digest(m.get("source_manifest_sha256"))
    if int(m.get("profile_k", 0)) not in (8, 16, 32, 64) or int(
        m.get("build_arch", 0)
    ) not in allowed_build_arches:
        raise ValueError("Invalid module profile/architecture metadata")
    if file_digest(worker, release_artifact=True) != m["image_sha256"]:
        raise ValueError("Native image differs from module metadata")
    if "exact_proof_manifest_sha256" in m:
        proof_root = (
            worker.parent.parent
            / "lib"
            / "proof"
            / ("windows" if os.name == "nt" else "linux")
        )
        verify_exact_proof_runtime(proof_root, m["exact_proof_manifest_sha256"])
    return m


def bind_plan(raw, metadata, observed_sha, start, length, gap, pin=None):
    gap = int(gap)
    admitted_range(start, int(start) + int(length))
    opencl = metadata["build_arch"] == OPENCL_ARCHITECTURE
    high_word_end = OPENCL_HIGH_WORD_END if opencl else 1 << 31
    if (
        raw.get("optimized_domain_schema") != "SCOUT_WORD_DOMAINS_V1"
        or raw.get("optimized_high_begin") != 4
        or raw.get("optimized_high_end") != high_word_end
        or raw.get("word_tail_clipping") is not True
        or raw.get("minimum_gap_floor") != 30
        or raw.get("bounded_scan") is not True
    ):
        raise ValueError(
            "Search engine is out of date; use the engine bundled with this version"
        )
    if (
        raw.get("schema") != "pgn-memory-plan-1"
        or raw.get("gap_runtime_schema") != PROTOCOL
    ):
        raise ValueError(
            "Native plan lacks the actual dynamic-gap echo/schema; old worker plans are not admitted"
        )
    if type(raw.get("gap_min")) is not int or raw["gap_min"] != gap:
        raise ValueError("Native actual gap_min echo mismatch")
    if int(raw.get("start", -1)) != int(start) or int(raw.get("length", -1)) != int(
        length
    ):
        raise ValueError("Native plan input echo mismatch")
    if int(raw.get("profile_k", 0)) != int(metadata["profile_k"]) or int(
        raw.get("build_arch", 0)
    ) != int(metadata["build_arch"]):
        raise ValueError("Native plan/image profile or architecture mismatch")
    if opencl and (type(raw.get("build_arch")) is not int or type(raw.get("profile_k")) is not int
                   or (raw.get("range_valid") is True
                       and int(start) + int(length) > OPENCL_HIGH_WORD_END << 64)):
        raise ValueError("OpenCL plan differs from its admitted domain or profile")
    if observed_sha != metadata["image_sha256"]:
        raise ValueError("Native image changed around plan execution")
    if type(raw.get("range_valid")) is not bool or type(raw.get("fits")) is not bool:
        raise ValueError("Native plan admission flags must be actual booleans")
    result = dict(raw)
    result.update(
        observed_worker_sha256=observed_sha,
        worker_source_sha256=metadata["source_manifest_sha256"],
    )
    if pin is not None:
        segment = at_position(pin, start)
        if (
            int(start) + int(length) > int(segment["end"])
            or gap != segment["effective_gap_min"]
        ):
            raise ValueError(
                "Native plan crosses or changes a pinned threshold segment"
            )
        if not raw["range_valid"] or not raw["fits"]:
            return result
        result.update(
            threshold_schema="PGN_THRESHOLD_BINDING_V1",
            threshold_policy_sha256=pin["sha256"],
        )
        from pgn_threshold_policy import require_backend_binding

        binding = require_backend_binding(result, pin, start)
        binding.update(
            image_sha256=observed_sha,
            source_manifest_sha256=metadata["source_manifest_sha256"],
            native_protocol=PROTOCOL,
            profile_k=raw["profile_k"],
            build_arch=raw["build_arch"],
        )
        result["threshold_binding"] = binding
    return result
