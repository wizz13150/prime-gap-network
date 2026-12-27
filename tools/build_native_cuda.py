"""Build Horizon's authenticated optimized CUDA inputs without a Scout frontend.

Outputs remain unqualified until correctness and performance checks establish
their hashes. This tool never edits the runtime image allowlist.
"""

from pathlib import Path
import argparse
from contextlib import nullcontext
import hashlib
import json
import os
import runpy
import shutil
import subprocess
import tempfile


SOURCE_ID = "a29ff18ac59229af3ad577236dd8d127cbd6f6489649cf13fc295873de20c887"

# 89 = RTX 40 (compute capability 8.9): an image of its own, made of sm_86 code. The same file then also
# runs on an RTX 30, where its results can be compared with those of the published sm86 image.
CODE = {89: 86}


def digest(path):
    value = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            value.update(block)
    return value.hexdigest()


def authenticate_native_source(source):
    manifest = source / "SCIENTIFIC-SOURCE-INPUTS.json"
    if digest(manifest) != SOURCE_ID:
        raise ValueError("Native input manifest differs from the qualified source")
    for name, entry in json.loads(manifest.read_text(encoding="utf-8")).items():
        path = source / name
        if path.resolve().parent != source.resolve():
            raise ValueError("Native input must be an immediate source file")
        if path.stat().st_size != entry["bytes"] or digest(path) != entry["sha256"].lower():
            raise ValueError("Native input authentication failed: " + name)

    return SOURCE_ID


def stage_turing_source(source, stage):
    """Keep the published input bytes and manifest out of Turing's build changes."""
    manifest_name = "SCIENTIFIC-SOURCE-INPUTS.json"
    manifest = (source / manifest_name).read_bytes()
    if hashlib.sha256(manifest).hexdigest() != SOURCE_ID:
        raise ValueError("Native input manifest differs from the qualified source")
    inputs = json.loads(manifest)
    for name in inputs:
        shutil.copyfile(source / name, stage / name)
    (stage / manifest_name).write_bytes(manifest)
    authenticate_native_source(stage)
    overlay = Path(__file__).resolve().parents[1] / "qualification/turing/native_source.py"
    runpy.run_path(str(overlay))["apply_turing_source"](stage)
    for name in inputs:
        path = stage / name
        inputs[name] = {"bytes": path.stat().st_size, "sha256": digest(path)}
    manifest = json.dumps(inputs, sort_keys=True, indent=2).encode("utf-8") + b"\n"
    (stage / manifest_name).write_bytes(manifest)
    return hashlib.sha256(manifest).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--proof-runtime", required=True, type=Path)
    targets = parser.add_mutually_exclusive_group()
    targets.add_argument("--architectures", nargs="+", type=int, choices=(75, 86, 89, 120))
    targets.add_argument("--turing-test-sm86", action="store_true",
                         help="build the compact marker as an isolated RTX 30 test image")
    parser.add_argument("--nvcc", default="nvcc")
    parser.add_argument("--host-compiler")
    parser.add_argument("--dry-run", action="store_true")
    arguments = parser.parse_args()
    architectures = [86] if arguments.turing_test_sm86 else arguments.architectures or [86, 120]
    source = Path(__file__).resolve().parents[1] / "src/engine/prime_gap_native"
    authenticate_native_source(source)

    proof = arguments.proof_runtime.resolve()
    proof_manifest = proof / "manifest.json"
    proof_data = json.loads(proof_manifest.read_text(encoding="utf-8"))
    for entry in proof_data["libraries"]:
        if Path(entry["file"]).name != entry["file"]:
            raise ValueError("Proof library must be a direct child")
        path = proof / entry["file"]
        if path.stat().st_size != entry["bytes"] or digest(path) != entry["sha256"].lower():
            raise ValueError("Exact proof library authentication failed")

    compiler = shutil.which(arguments.nvcc)
    if not compiler and not arguments.dry_run:
        raise ValueError("CUDA Toolkit nvcc was not found")
    compiler = compiler or arguments.nvcc
    if not arguments.dry_run:
        supported = subprocess.run(
            [compiler, "--list-gpu-code"], check=True, capture_output=True, text=True, timeout=30
        ).stdout.split()
        for architecture in architectures:
            if "sm_" + str(CODE.get(architecture, architecture)) not in supported:
                raise ValueError("Requested architecture is unsupported by this nvcc")

    output = arguments.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    flags = [
        "-O3", "-DNDEBUG", "--std=c++17", "--threads", "1",
        "-lineinfo", "-dlto", "-rdc=true", "--cudart", "shared", "-lcudadevrt",
        "-DPGN_RELEASE_ENABLE_PUBLIC_PERIG=0", "-DPGN_DESCRIPTOR_LANES=2",
        "-DPGN_DESCRIPTOR_BLOCKS=64", "-DPGN_EULER96_LAZY", "-DPGN_EULER96",
        "-DPGN_PRESIEVE_GROUPS=1", "-DPGN_MARK_FULL_FAST",
        "-DPGN_MARK_BANK_ROTATE", "-DPGN_FUSED_SIEVE", "-DPGN_VERIFY_GAPS",
    ]
    if os.name == "nt":
        flags += ["-Xcompiler=/MT", "-Xcompiler=/utf-8", "-Xlinker=/MANIFEST:EMBED",
                  "-Xlinker=/MANIFESTINPUT:worker.manifest"]
    else:
        flags += ["-Xlinker=-rpath", "-Xlinker=$ORIGIN/../lib", "-ldl"]
    if arguments.host_compiler:
        flags += ["-ccbin", arguments.host_compiler]

    completed = []
    for architecture in dict.fromkeys(architectures):
        suffix = ".exe" if os.name == "nt" else ""
        variant = "-turing-test" if arguments.turing_test_sm86 else ""
        image = output / f"prime-gap-worker-sm{architecture}{variant}-k64{suffix}"
        code = CODE.get(architecture, architecture)
        compact_marker = architecture == 75 or arguments.turing_test_sm86
        if compact_marker:
            # nvcc rejects -dlto with explicit -gencode at compile time.
            target_flags = [flag for flag in flags if flag != "-dlto"]
            target_flags.append(f"-gencode=arch=compute_{code},code=sm_{code}")
        else:
            target_flags = [*flags, "-arch=sm_" + str(code)]
        command = [compiler, *target_flags,
                   "-DPGN_RELEASE_BUILD_ARCH=" + str(code), "search_worker.cu", "-o", str(image)]
        result = {"architecture": architecture}
        if arguments.turing_test_sm86:
            result["test_only"] = True
        staging = (tempfile.TemporaryDirectory(prefix="compact-marker-source-", dir=output)
                   if compact_marker else nullcontext())
        with staging as temporary:
            build_source = source
            if temporary is not None:
                build_source = Path(temporary)
                result["source_manifest_sha256"] = stage_turing_source(source, build_source).upper()
            if arguments.dry_run:
                result["command"] = command
                completed.append(result)
                continue
            subprocess.run(command, cwd=build_source, check=True)
        image_digest = digest(image)
        result["image_sha256"] = image_digest
        completed.append(result)
        if compact_marker or architecture == 89:
            # Dedicated images have built-in metadata. Lower K profiles use the
            # same bytes; the invoked filename selects K.
            continue
        metadata = {
            "schema": "PGN_NATIVE_MODULE_METADATA_V1",
            "resident_job_schema": "SCOUT_RESIDENT_JOB_V1",
            "image_sha256": image_digest.upper(),
            "source_manifest_sha256": SOURCE_ID.upper(),
            "gap_runtime_schema": "PGN_NATIVE_GAP_RUNTIME_V1",
            "profile_k": 64,
            "build_arch": architecture,
            "exact_proof_manifest_sha256": digest(proof_manifest).upper(),
        }
        image.with_name(image.name + ".module.json").write_text(json.dumps(metadata, indent=2) + "\n")
    print(json.dumps({"schema": "PGN_NATIVE_BUILD_V1", "qualified": False,
                      "dry_run": arguments.dry_run, "outputs": completed}, indent=2))


if __name__ == "__main__":
    main()
