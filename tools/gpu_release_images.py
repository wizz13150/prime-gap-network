"""Validate and stage the optional, already qualified GPU release images."""

import hashlib
import os
from pathlib import Path
import re
import shutil
import sys
import tempfile

from stage_component_bundle import MAX_FILE, _plain_chain, _primary_format, gpu_worker_groups

RUNTIME_SOURCE = Path(__file__).resolve().parents[1] / 'src/engine/runtime_host'
if str(RUNTIME_SOURCE) not in sys.path:
    sys.path.insert(0, str(RUNTIME_SOURCE))

from pgn_native_contract import (OPENCL_IMAGES, TURING_IMAGES, TURING_PROOF_MANIFESTS,
                                 verify_exact_proof_runtime)

PLATFORMS = {'windows': 'windows-x86_64', 'linux': 'linux-x86_64'}
GPU_IMAGE_NAME = re.compile(r'prime-gap-worker-(?:opencl(?:-k[0-9]+)?|sm75-k[0-9]+)(?:\.exe)?\Z')


def image_name(platform, family):
    suffix = '.exe' if PLATFORMS[platform] == 'windows-x86_64' else ''
    return f'prime-gap-worker-{family}{suffix}'


def artifact_sha256(path, max_bytes):
    path = _plain_chain(path)
    if not path.is_file() or not 0 < path.stat().st_size <= max_bytes:
        raise ValueError(f'Missing or oversized release artifact: {path.name}')
    with path.open('rb') as stream:
        before = os.fstat(stream.fileno())
        digest = hashlib.file_digest(stream, 'sha256').hexdigest()
        after = path.stat()
    if (before.st_size, before.st_mtime_ns, before.st_ino) != (after.st_size, after.st_mtime_ns, after.st_ino):
        raise ValueError(f'Release artifact changed while hashing: {path.name}')
    return digest


def executable_sha256(path, platform):
    digest = artifact_sha256(path, MAX_FILE)
    _primary_format(Path(path), PLATFORMS[platform])
    return digest


def _families(runtime, platform):
    if platform not in PLATFORMS:
        raise ValueError('Choose Windows or Linux x86_64')
    opencl = OPENCL_IMAGES[platform]
    turing, proof = TURING_IMAGES[platform], TURING_PROOF_MANIFESTS[platform]
    if bool(turing) != bool(proof):
        raise ValueError('Turing image and proof runtime pins must be declared together')
    families = []
    groups = gpu_worker_groups(PLATFORMS[platform])
    if opencl:
        families.append((groups['opencl'], {image.lower() for image in opencl}))
    if turing:
        verify_exact_proof_runtime(runtime / 'lib/proof' / platform, proof, resolve_file=_plain_chain)
        families.append((groups['turing'], {turing.lower()}))
    target = _plain_chain(runtime / 'bin')
    allowed = {name for names, _ in families for name in names}
    if target.is_dir():
        for path in target.iterdir():
            if GPU_IMAGE_NAME.fullmatch(path.name.lower()) and f'bin/{path.name}' not in allowed:
                raise ValueError(f'Unexpected GPU release image: {path.name}')
    return families


def _checked_image(path, platform, expected):
    digest = executable_sha256(path, platform)
    if digest not in expected:
        raise ValueError(f'Unqualified GPU release image: {path.name}')
    return digest


def qualified_gpu_files(root, platform):
    """Return EngineRuntime-relative paths and exact hashes for enabled GPU families."""
    runtime = Path(root)
    result = {}
    for (primary, *aliases), allowed in _families(runtime, platform):
        digest = _checked_image(runtime / primary, platform, allowed)
        result[primary] = digest
        for alias in aliases:
            result[alias] = _checked_image(runtime / alias, platform, {digest})
    return result


def stage_gpu_release_images(runtime, platform, artifact_dir=None):
    """Copy explicit release executables into an isolated runtime and verify every alias."""
    if artifact_dir is None:
        return qualified_gpu_files(runtime, platform)
    runtime, artifact_dir = Path(runtime), Path(artifact_dir)
    target = runtime / 'bin'
    plans = []
    for names, allowed in _families(runtime, platform):
        source = artifact_dir / Path(names[0]).name
        digest = _checked_image(source, platform, allowed)
        missing = []
        for name in names:
            path = runtime / name
            if path.exists() or path.is_symlink():
                _checked_image(path, platform, {digest})
            else:
                missing.append(path)
        if missing:
            plans.append((source, digest, missing))
    if not plans:
        return qualified_gpu_files(runtime, platform)
    target.mkdir(parents=True, exist_ok=True)
    installed = []
    with tempfile.TemporaryDirectory(prefix='.pgn-gpu-release-', dir=target) as folder:
        try:
            for source, digest, missing in plans:
                staged = Path(folder) / source.name
                shutil.copyfile(source, staged)
                _checked_image(staged, platform, {digest})
                staged.chmod(0o755)
                for path in missing:
                    os.link(staged, path)
                    installed.append(path)
            return qualified_gpu_files(runtime, platform)
        except BaseException:
            for path in installed:
                path.unlink()
            raise
