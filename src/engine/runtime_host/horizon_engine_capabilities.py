"""Qualified immutable optimized module identities, shared by startup and execution."""
import os
import re
from pathlib import Path
from pgn_native_contract import (
    module_metadata, ADA_ARCHITECTURE, ADA_IMAGES, ADA_PROFILES,
    OPENCL_ARCHITECTURE, OPENCL_IMAGES, OPENCL_PROFILES, PROTOCOL, opencl_image,
    TURING_ARCHITECTURE, TURING_IMAGES, TURING_PROFILES, TURING_PROOF_MANIFESTS,
    TURING_SOURCE_MANIFEST,
)

NATIVE_SOURCE = "96C600D3486DED57B400FCD4428E904F6A3743E49F587DC85E93847D9FFDDE13"
IMAGES = {
    ("windows", 86): "F0B9F81B3F8B8316BEADAB8F04E90A85C412D6DABE2793548F05D66D1AF80DD5",
    ("windows", 120): "23D8396FCBABE2955CF947BE399FFD8B707D8734BCF3BB11F97F1FC356339CED",
    ("linux", 86): "E0BC348BE993D53BDFED414A65125C8449492CB2A02C817483B24097D62DC55C",
    ("linux", 120): "80996328BEDBE84DD9DD25D5AB82EDE53897E83B21540F9A7B35378C37350859",
}
IMAGES.update({(platform, ADA_ARCHITECTURE): image for platform, image in ADA_IMAGES.items() if image})


def opencl_probe_path(bundle):
    suffix = ".exe" if os.name == "nt" else ""
    return Path(bundle) / "bin" / f"prime-gap-worker-opencl{suffix}"


def opencl_memory_profile(device):
    try:
        total, allocation, local, lanes = (device[key] for key in
            ("memory_total_bytes", "max_allocation_bytes", "local_memory_bytes", "max_work_group_size"))
    except KeyError:
        raise ValueError("OpenCL GPU memory and work-group limits could not be measured") from None
    if any(type(size) is not int or size <= 0 for size in (total, allocation, local, lanes)):
        raise ValueError("OpenCL GPU memory and work-group limits could not be measured")
    if local < 16 * 1024 or lanes < 256:
        raise ValueError("OpenCL requires 16 KiB of local memory and 256 work-items per group")
    for profile in OPENCL_PROFILES:
        # Descriptor bitmap, one halo block, alignment, and memory for other clients.
        bitmap = (((profile + 1) * (30 << 25) + 838) // 420) * 12
        if bitmap <= allocation and bitmap + (520 << 20) <= total:
            return profile
    raise ValueError("Insufficient GPU memory for the smallest OpenCL profile (k8)")


def turing_release_image(platform):
    if TURING_SOURCE_MANIFEST and TURING_PROOF_MANIFESTS.get(platform):
        return TURING_IMAGES.get(platform) or None
    return None


IMAGES.update({(platform, TURING_ARCHITECTURE): image for platform in TURING_IMAGES
               if (image := turing_release_image(platform))})


def qualified_presentation_identity(configuration, identity):
    """Read-only presentation binding; never engine or scientific admission.

    Explicit complementary sessions carry a different, qualified artifact.
    Checking just the legacy image set hides otherwise durable results. Keep
    the exact new image/source/profile and bound-feed identity together.
    """
    if (type(identity.get('worker_sha256'))is str
            and identity['worker_sha256'] in set(IMAGES.values())):
        return True
    image = identity.get("worker_sha256")
    platform = "windows" if os.name == "nt" else "linux"
    if (isinstance(image, str) and (source := OPENCL_IMAGES[platform].get(image))
            and identity.get("worker_source_sha256") == source
            and type(identity.get("profile_k")) is int and identity["profile_k"] in OPENCL_PROFILES
            and identity.get("native_protocol") == PROTOCOL):
        return True
    from horizon_scientific_identity import qualified_complement_pair,TABLE_SHA
    feed = configuration.get('complement_feed_sha256')
    try:
        a,b=int(configuration['start']),int(configuration['end'])
    except (KeyError,TypeError,ValueError):
        return False
    prepared=(type(feed)is str and re.fullmatch(r'[0-9a-f]{64}',feed)is not None)
    deferred=(configuration.get('complement_source_mode')=='DEFERRED_RESIDUAL_PRESEAL_V1'
              and configuration.get('complement_primary_image_sha256')==identity.get('worker_sha256')
              and configuration.get('complement_primary_source_sha256')==identity.get('worker_source_sha256')
              and configuration.get('complement_canonical_table_sha256')==TABLE_SHA)
    return (os.name=='nt' and qualified_complement_pair(
                identity.get('worker_sha256'),identity.get('worker_source_sha256'))
            and type(identity.get('profile_k'))is int and identity['profile_k']==64
            and identity.get('native_protocol')==PROTOCOL
            and (prepared or deferred)
            and configuration.get('preseal_required')is True
            and 1<<66<=a<b<=10**21)

def qualified_workers(bundle, architecture, *, max_profile_k=None):
    platform = "windows" if os.name == "nt" else "linux"
    if architecture == OPENCL_ARCHITECTURE:
        if type(max_profile_k) is not int or max_profile_k not in OPENCL_PROFILES:
            raise ValueError("An explicit OpenCL memory profile is required")
        probe = opencl_probe_path(bundle)
        image, source = opencl_image(probe)
        worker = probe.with_name(f"{probe.stem}-k{max_profile_k}{probe.suffix}")
        metadata = module_metadata(worker)
        if (metadata["image_sha256"], metadata["source_manifest_sha256"]) != (image, source):
            raise ValueError("The OpenCL profile and inventory image differ")
        return [(max_profile_k, worker)]
    ada = architecture == ADA_ARCHITECTURE
    turing = architecture == TURING_ARCHITECTURE
    expected = turing_release_image(platform) if turing else IMAGES.get((platform, architecture))
    if expected is None and not ada:
        if turing:
            raise ValueError("This version has no qualified engine for Turing (RTX 20 / GTX 16) cards")
        raise ValueError("No qualified optimized engine for this architecture")
    source = TURING_SOURCE_MANIFEST if turing else NATIVE_SOURCE
    build_arch = 86 if ada else architecture
    profiles = ADA_PROFILES if ada else TURING_PROFILES if turing else (64, 32, 16, 8)
    if max_profile_k is not None:
        if not turing or type(max_profile_k) is not int or max_profile_k not in profiles:
            raise ValueError("Invalid Turing memory profile ceiling")
        profiles = tuple(profile for profile in profiles if profile <= max_profile_k)
    suffix = ".exe" if os.name == "nt" else ""
    result = []
    for profile in profiles:
        path = Path(bundle) / "bin" / f"prime-gap-worker-sm{architecture}-k{profile}{suffix}"
        metadata = module_metadata(path)
        if (metadata["image_sha256"] != expected or metadata["source_manifest_sha256"] != source
                or metadata["profile_k"] != profile or metadata["build_arch"] != build_arch
                or metadata.get("resident_job_schema") != "SCOUT_RESIDENT_JOB_V1"):
            raise ValueError("Unqualified engine artifact; no alternate backend is admitted")
        result.append((profile, path))
    return result

