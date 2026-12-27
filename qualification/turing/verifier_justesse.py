"""Compare the published sm86 results with the compact marker on sm75 or sm86."""

import argparse
import json
import os
from pathlib import Path
import re
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from qualification.rtx40.verifier_justesse import (
    ACTUELLE, ESSAIS, TICKET, T, calculer, empreinte, mineurs_en_marche, occupation, question,
)


SCHEMA = "PGN_TURING_CORRECTNESS_V1"
PUBLISHED = {
    "windows": ACTUELLE,
    "linux": "E0BC348BE993D53BDFED414A65125C8449492CB2A02C817483B24097D62DC55C",
}
ARCHITECTURES = {"reference": (8, 6), "candidate": (7, 5), "test-sm86": (8, 6)}
PROFILES = {"reference": (64,), "candidate": (8, 16, 32, 64), "test-sm86": (8, 16, 32, 64)}
UUID = re.compile(r"GPU-[0-9a-f]{8}-(?:[0-9a-f]{4}-){3}[0-9a-f]{12}", re.I)
CASES = [("64-trillion" if name == "k32" else name, start, length, gap)
         for name, _, start, length, gap in ESSAIS]


def capture(role, worker, card, output):
    platform = "windows" if os.name == "nt" else "linux"
    suffix = ".exe" if platform == "windows" else ""
    major, minor = ARCHITECTURES[role]
    variant = "-turing-test" if role == "test-sm86" else ""
    name = re.fullmatch(rf"prime-gap-worker-sm{major}{minor}{variant}-k(\d+){re.escape(suffix)}", worker.name)
    if not name or int(name[1]) not in PROFILES[role]:
        raise ValueError(f"Unexpected {role} image name: {worker.name}")
    if not UUID.fullmatch(card):
        raise ValueError("A full GPU UUID is required")
    profile = int(name[1])
    digest = empreinte(worker)
    if role == "reference" and digest != PUBLISHED[platform]:
        raise ValueError("The reference is not the published sm86 image")
    if role != "reference" and digest in PUBLISHED.values():
        raise ValueError("The candidate is a renamed sm86 image")
    if platform == "windows":
        busy = bool(mineurs_en_marche())
    else:
        names = subprocess.run(["ps", "-eo", "comm="], capture_output=True, text=True,
                               check=True, timeout=30).stdout.splitlines()
        busy = any(name.startswith("prime-gap-worke") for name in names)
    if busy or occupation(card) > 20:
        raise ValueError("Stop mining before the qualification run")

    output.mkdir(parents=True)
    environment = dict(os.environ, CUDA_VISIBLE_DEVICES=card, CUDA_DEVICE_ORDER="PCI_BUS_ID",
                       CUDA_DISABLE_PTX_JIT="1", CUDA_CACHE_DISABLE="1")
    for variable in ("CUDA_FORCE_PTX_JIT", "CUDA_FORCE_JIT"):
        environment.pop(variable, None)

    devices = json.loads(question(worker, environment, "--device-info"))["devices"]
    if len(devices) != 1 or devices[0]["uuid"].lower() != card.lower():
        raise ValueError("The worker must see exactly the requested GPU")
    device = devices[0]
    if (device["cc_major"], device["cc_minor"]) != (major, minor):
        raise ValueError(f"This run needs a compute capability {major}.{minor} GPU")
    plan = json.loads(question(worker, environment, "--plan", "--start", str(TICKET), "--length",
                               str(250 * T), "--device", "0", "--gap-min", "954"))
    if (plan["build_arch"], plan["profile_k"]) != (10 * major + minor, profile):
        raise ValueError("The worker reported a different build architecture or profile")
    if not plan["fits"]:
        raise ValueError(f"The full ticket does not fit: {plan['reason']}")
    question(worker, environment, "--self-test", "--output-directory", str(output / "self-test"))

    results = []
    for label, start, length, gap in CASES:
        run = calculer(worker, output / label, environment, start, length, gap)
        if not run["ecarts"]:
            raise ValueError(f"Expected a nonempty result for {label}")
        results.append({"case": [label, start, length, gap], "gaps": run["ecarts"],
                        "tests": run["tests"], "seconds": run["secondes"]})
        print(f"{label}: {len(run['ecarts'])} gaps", flush=True)
    if empreinte(worker) != digest:
        raise ValueError("The image changed during qualification")
    receipt = {"schema": SCHEMA, "role": role, "platform": platform, "image_sha256": digest,
               "device": device, "profile": profile, "plan": plan, "results": results}
    path = output / "resultat.json"
    path.write_text(json.dumps(receipt, indent=2) + "\n", encoding="utf-8")
    print(f"Capture complete: {path}")


def read_receipt(path, role):
    data = json.loads(path.read_text(encoding="utf-8"))
    major, minor = ARCHITECTURES[role]
    if (data["schema"] != SCHEMA or data["role"] != role
            or (data["device"]["cc_major"], data["device"]["cc_minor"]) != (major, minor)
            or data["profile"] not in PROFILES[role]):
        raise ValueError(f"Wrong qualification role, GPU or profile: {path}")
    digest = data["image_sha256"]
    if (not re.fullmatch(r"[0-9A-F]{64}", digest)
            or (role == "reference" and digest != PUBLISHED[data["platform"]])
            or (role != "reference" and digest in PUBLISHED.values())):
        raise ValueError(f"Invalid image fingerprint: {path}")
    if [row["case"] for row in data["results"]] != [list(case) for case in CASES]:
        raise ValueError(f"Incomplete or unexpected ranges: {path}")
    for row in data["results"]:
        gaps = row["gaps"]
        if not gaps or gaps != sorted(gaps) or any(
            len(gap) != 3 or any(type(value) is not int for value in gap) or gap[1] - gap[0] != gap[2]
            for gap in gaps
        ):
            raise ValueError(f"Invalid gap results: {path}")
    return data


def compare(reference, candidate, candidate_role="candidate"):
    reference = read_receipt(reference, "reference")
    candidate = read_receipt(candidate, candidate_role)
    different = [before["case"][0] for before, after in zip(reference["results"], candidate["results"])
                 if before["gaps"] != after["gaps"]]
    if different:
        raise ValueError("Different gap results: " + ", ".join(different))
    major, minor = ARCHITECTURES[candidate_role]
    print(f"Exact match in {len(CASES)} ranges for K{candidate['profile']} "
          f"{candidate['platform']} sm{major}{minor} {candidate_role} {candidate['image_sha256']}")


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="action", required=True)
    record = commands.add_parser("capture", help="Run on the selected GPU and save a receipt")
    record.add_argument("role", choices=ARCHITECTURES)
    record.add_argument("--worker", required=True, type=Path)
    record.add_argument("--gpu", required=True)
    record.add_argument("--output", required=True, type=Path)
    verify = commands.add_parser("compare", help="Compare receipts without using a GPU")
    verify.add_argument("reference", type=Path)
    verify.add_argument("candidate", type=Path)
    verify.add_argument("--candidate-role", choices=("candidate", "test-sm86"), default="candidate")
    args = parser.parse_args(argv)
    try:
        if args.action == "capture":
            capture(args.role, args.worker.absolute(), args.gpu, args.output.absolute())
        else:
            compare(args.reference, args.candidate, args.candidate_role)
    except (OSError, ValueError, RuntimeError, TypeError, KeyError, subprocess.SubprocessError, KeyboardInterrupt) as error:
        print(f"QUALIFICATION FAILED: {error or type(error).__name__}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
