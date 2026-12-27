"""Adapt the authenticated worker in an isolated sm75 build directory."""

from pathlib import Path


WORKER_EDITS = (
    (
        '#include "candidate_extent.h"',
        '#if !defined(PGN_RELEASE_BUILD_ARCH) || PGN_RELEASE_BUILD_ARCH != 75\n'
        '#error This source is specific to the sm75 worker\n'
        '#endif\n'
        '#include "candidate_extent.h"',
    ),
    (
        'static int printDeviceInfo() {',
        'static bool isTuringWorkerDevice(const cudaDeviceProp &property) {\n'
        '    return property.major == 7 && property.minor == 5;\n'
        '}\n'
        'static int printDeviceInfo() {',
    ),
    (
        '        const bool supported =\n'
        '            (p.major == 8 && (p.minor == 6 || p.minor == 9)) || (p.major == 12 && p.minor == 0);',
        '        const bool supported = isTuringWorkerDevice(p);',
    ),
    (
        '    // RTX 40 (8.9) runs the sm86 image: same major version, and its compiled code is identical.\n'
        '    const bool supported = (property.major == 8 && (property.minor == 6 || property.minor == 9)) ||\n'
        '                           (property.major == 12 && property.minor == 0);\n'
        '    if (!supported) {\n'
        '        std::fprintf(stderr,\n'
        '                     "Unsupported CUDA compute capability %d.%d; this release supports sm86 and "\n'
        '                     "sm120 only.\\n",\n'
        '                     property.major, property.minor);\n'
        '        return 1;\n'
        '    }\n'
        '#ifdef PGN_RELEASE_BUILD_ARCH\n'
        '    if (PGN_RELEASE_BUILD_ARCH != 0 &&\n'
        '        property.major * 10 + property.minor != PGN_RELEASE_BUILD_ARCH &&\n'
        '        !(PGN_RELEASE_BUILD_ARCH == 86 && property.major == 8 && property.minor == 9)) {\n'
        '        std::fprintf(stderr, "Worker architecture sm%d does not match GPU sm%d%d.\\n",\n'
        '                     PGN_RELEASE_BUILD_ARCH, property.major, property.minor);\n'
        '        return 1;\n'
        '    }\n'
        '#endif',
        '    if (!isTuringWorkerDevice(property)) {\n'
        '        std::fprintf(stderr, "The sm75 worker requires CUDA compute capability 7.5; found %d.%d.\\n",\n'
        '                     property.major, property.minor);\n'
        '        return 1;\n'
        '    }',
    ),
    (
        '    if (!property.canMapHostMemory || property.maxThreadsPerBlock < 512 ||\n'
        '        property.sharedMemPerBlockOptin < 99024) {\n'
        '        std::fprintf(stderr, "GPU requires mapped host memory, 512-thread CTAs and >=99024 bytes "\n'
        '                             "opt-in shared memory per CTA.\\n");',
        '    if (!property.canMapHostMemory || property.maxThreadsPerBlock < 512) {\n'
        '        std::fprintf(stderr, "The sm75 worker requires mapped host memory and 512-thread blocks.\\n");',
    ),
    (
        '    CHECK(cudaFuncSetAttribute(pgn_graph_mark, cudaFuncAttributeMaxDynamicSharedMemorySize, 65536));\n',
        '',
    ),
    (
        'cudaDevAttrMaxSharedMemoryPerBlockOptin,',
        'cudaDevAttrMaxSharedMemoryPerBlock,',
    ),
    (
        'markerAttributes.sharedSizeBytes + 65536 > size_t(sharedBlockLimit)',
        'markerAttributes.sharedSizeBytes > size_t(sharedBlockLimit)',
    ),
    ('dynamic_shared=65536', 'dynamic_shared=0'),
    ('dynamic=65536 block_limit', 'dynamic=0 block_limit'),
    ('            params.kernel.sharedMemBytes = 65536;\n', ''),
)


SIEVE_EDITS = (
    ('    extern __shared__ uint64_t sh[];\n', ''),
    (
        '    for (uint64_t tile = sieveX; tile < ntiles; tile += sieveGridX) {\n',
        '    for (uint64_t tile = sieveX; tile < ntiles; tile += sieveGridX) {\n'
        '        // This block owns the output tile throughout marking.\n'
        '        uint64_t *const sh = g_bm + tile * tileWords;\n',
    ),
    (
        '        uint64_t *out = g_bm + tile * tileWords;\n'
        '        for (uint32_t w = threadIdx.x; w < tileWords; w += blockDim.x)\n'
        '            out[w] = sh[w];\n',
        '',
    ),
)


def _edit_source(path: Path, edits: tuple) -> bytes:
    source = path.read_bytes()
    newline = b"\r\n" if b"\r\n" in source else b"\n"
    for before, after in edits:
        anchor = before.encode("ascii").replace(b"\n", newline)
        if source.count(anchor) != 1:
            raise ValueError(f"Turing source anchor must appear once in {path.name}: {before.splitlines()[0]}")
        source = source.replace(anchor, after.encode("ascii").replace(b"\n", newline), 1)
    return source


def apply_turing_source(staging: Path) -> None:
    worker = staging / "search_worker.cu"
    sieve = staging / "segmented_sieve.cuh"
    worker_bytes = _edit_source(worker, WORKER_EDITS)
    sieve_bytes = _edit_source(sieve, SIEVE_EDITS)
    worker.write_bytes(worker_bytes)
    sieve.write_bytes(sieve_bytes)
