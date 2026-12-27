"""Stage the shared-memory marker without editing the published inputs."""

from pathlib import Path


GEOMETRY = """namespace pgn_marker {
constexpr unsigned TileSlots = 1u << 18;
constexpr unsigned TileWords = TileSlots / 64;
constexpr unsigned TileBytes = TileSlots / 8;
constexpr unsigned CohortSlots = 1u << 24;
constexpr unsigned TilesPerCohort = CohortSlots / TileSlots;
constexpr unsigned CachedRoots = 7834 - 512;
constexpr unsigned SharedBudget = 64u << 10;
}
"""


WORKER_EDITS = (
    (
        '#include "candidate_extent.h"',
        '#if !defined(PGN_RELEASE_BUILD_ARCH) || (PGN_RELEASE_BUILD_ARCH != 75 && PGN_RELEASE_BUILD_ARCH != 86)\n'
        '#error The compact marker requires a Turing release or Ampere test target\n'
        '#endif\n' + GEOMETRY + '#include "candidate_extent.h"',
    ),
    (
        'static int printDeviceInfo() {',
        'static bool isCompactMarkerDevice(const cudaDeviceProp &property) {\n'
        '    return property.major * 10 + property.minor == PGN_RELEASE_BUILD_ARCH;\n'
        '}\n'
        'static int printDeviceInfo() {',
    ),
    (
        '        const bool supported =\n'
        '            (p.major == 8 && (p.minor == 6 || p.minor == 9)) || (p.major == 12 && p.minor == 0);',
        '        const bool supported = isCompactMarkerDevice(p);',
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
        '    if (!isCompactMarkerDevice(property)) {\n'
        '        std::fprintf(stderr, "The sm%d worker requires CUDA compute capability %d.%d; found %d.%d.\\n",\n'
        '                     PGN_RELEASE_BUILD_ARCH, PGN_RELEASE_BUILD_ARCH / 10, PGN_RELEASE_BUILD_ARCH % 10,\n'
        '                     property.major, property.minor);\n'
        '        return 1;\n'
        '    }',
    ),
    (
        '    if (!property.canMapHostMemory || property.maxThreadsPerBlock < 512 ||\n'
        '        property.sharedMemPerBlockOptin < 99024) {\n'
        '        std::fprintf(stderr, "GPU requires mapped host memory, 512-thread CTAs and >=99024 bytes "\n'
        '                             "opt-in shared memory per CTA.\\n");',
        '    if (!property.canMapHostMemory || property.maxThreadsPerBlock < 512 ||\n'
        '        property.sharedMemPerBlockOptin < pgn_marker::SharedBudget) {\n'
        '        std::fprintf(stderr, "GPU requires mapped host memory, 512-thread CTAs and 65536 bytes "\n'
        '                             "opt-in shared memory per CTA.\\n");',
    ),
    (
        '    CHECK(cudaFuncSetAttribute(pgn_graph_mark, cudaFuncAttributeMaxDynamicSharedMemorySize, 65536));\n',
        '',
    ),
    ('((1ULL << 19) / 8) * 30', '(pgn_marker::TileSlots / 8) * 30'),
    (
        'cohorts_per_bitmap=16 tiles_per_cohort=32 marker_registers=%d walker_registers=%d ',
        'cohorts_per_bitmap=16 tiles_per_cohort=%u marker_registers=%d walker_registers=%d ',
    ),
    ('static_shared=%zu dynamic_shared=65536', 'static_shared=%zu dynamic_shared=%u'),
    (
        'markerSms, 16u * SlotBlocks, markerAttributes.numRegs, walkerAttributes.numRegs,\n'
        '        markerAttributes.sharedSizeBytes);',
        'markerSms, 16u * SlotBlocks, pgn_marker::TilesPerCohort,\n'
        '        markerAttributes.numRegs, walkerAttributes.numRegs,\n'
        '        markerAttributes.sharedSizeBytes, pgn_marker::TileBytes);',
    ),
    (
        'markerAttributes.sharedSizeBytes + 65536 > size_t(sharedBlockLimit)',
        'markerAttributes.sharedSizeBytes + pgn_marker::TileBytes > size_t(sharedBlockLimit) ||\n'
        '        markerAttributes.sharedSizeBytes + pgn_marker::TileBytes > pgn_marker::SharedBudget',
    ),
    (
        '"static=%zu dynamic=65536 block_limit=%d; no launch\\n",\n'
        '                     markerAttributes.sharedSizeBytes, sharedBlockLimit);',
        '"static=%zu dynamic=%u block_limit=%d marker_budget=%u; no launch\\n",\n'
        '                     markerAttributes.sharedSizeBytes, pgn_marker::TileBytes,\n'
        '                     sharedBlockLimit, pgn_marker::SharedBudget);',
    ),
    (
        '    uint32_t *event210Allocation = nullptr;',
        '    CHECK(cudaFuncSetAttribute(pgn_graph_mark, cudaFuncAttributeMaxDynamicSharedMemorySize,\n'
        '                               pgn_marker::TileBytes));\n'
        '    uint32_t *event210Allocation = nullptr;',
    ),
    ('params.kernel.sharedMemBytes = 65536;', 'params.kernel.sharedMemBytes = pgn_marker::TileBytes;'),
)


SIEVE_EDITS = (
    (
        'namespace segmented_sieve {',
        'namespace segmented_sieve {\n'
        'template <unsigned Period, unsigned Step>\n'
        '__device__ __forceinline__ uint32_t advanceMarkerPhase(uint32_t phase) {\n'
        '    phase += Step % Period;\n'
        '    return phase >= Period ? phase - Period : phase;\n'
        '}',
    ),
    (
        'tileSlots != (1ULL << 19) || blockDim.x != 512',
        'tileSlots != pgn_marker::TileSlots || tileWords != pgn_marker::TileWords || blockDim.x != 512',
    ),
    (
        '// One residue per prime, reused by all chunks and subsequent CTA tiles.\n'
        '    __shared__ uint32_t originResidues[CacheRoots ? 7834 : 1];',
        '// Recompute the final prime tranche from each tile origin.\n'
        '    static_assert(pgn_event210::DenseEnd <= pgn_marker::CachedRoots);\n'
        '    __shared__ uint32_t originResidues[pgn_marker::CachedRoots];',
    ),
    ('pi < 7834; pi += blockDim.x', 'pi < pgn_marker::CachedRoots; pi += blockDim.x'),
    ('pgn_tinywheel::advance(tinyPhase)', 'advanceMarkerPhase<1001, pgn_marker::TileSlots / 8>(tinyPhase)'),
    *((f'pgn_lowwords::nextPhase<{prime}>', f'advanceMarkerPhase<{prime}, pgn_marker::TileWords>')
      for prime in (29, 31, 37, 41, 43, 47, 53)),
    (
        'if (sieveGridX == 1 && cur_p > 4096 && tile != sieveX) {',
        'if (sieveGridX == 1 && cur_p > 4096 && tile != sieveX &&\n'
        '                            unsigned(pi) < pgn_marker::CachedRoots) {',
    ),
    (
        '                            if constexpr (CacheRoots)\n'
        '                                vm = originResidues[pi];',
        '                            if (unsigned(pi) < pgn_marker::CachedRoots)\n'
        '                                vm = originResidues[pi];',
    ),
    (
        '                        if (sieveGridX == 1 && cur_p > 4096)\n'
        '                            originResidues[pi] = ((p32 - uint32_t(tileSlots)) << 3) | phase_base;',
        '                        if (sieveGridX == 1 && cur_p > 4096 && unsigned(pi) < pgn_marker::CachedRoots)\n'
        '                            originResidues[pi] = ((p32 - uint32_t(tileSlots)) << 3) | phase_base;',
    ),
    (
        '                    if (sieveGridX == 1 && cur_p > 4096) {\n'
        '                        // 32 complete wheel cycles advance256*p > tileSlots;',
        '                    if (sieveGridX == 1 && cur_p > 4096 && unsigned(pi) < pgn_marker::CachedRoots) {\n'
        '                        // 32 complete wheel cycles advance256*p > tileSlots;',
    ),
)


PIPELINE_EDITS = (
    (
        'Repartition eachbitmap into16 contiguous32-tile cohorts; stride1 root reuse.',
        'Keep 16 contiguous cohorts with stride-one root reuse.',
    ),
    (
        '        const uint64_t displacement = uint64_t(cohort) * 32u * ((1ULL << 19) / 8) * 30u;',
        '        const uint64_t cohortSlot = uint64_t(cohort) * pgn_marker::CohortSlots;\n'
        '        const uint64_t displacement = (cohortSlot / 8) * 30u;',
    ),
    (
        'Contiguous32-tile ownership; all16cohorts cover exactly512tiles.',
        'Each cohort still owns the same contiguous bitmap region.',
    ),
    (
        '            buffers.item_count, low, high, 1ULL << 19, 32, bitmap + uint64_t(cohort) * 32u * 8192u,\n'
        '            8192, buffers.wheel_primes, 1, buffers.root_steps, 0, logicalY, 1);',
        '            buffers.item_count, low, high, pgn_marker::TileSlots, pgn_marker::TilesPerCohort,\n'
        '            bitmap + cohortSlot / 64, pgn_marker::TileWords,\n'
        '            buffers.wheel_primes, 1, buffers.root_steps, 0, logicalY, 1);',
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
    edits = {
        staging / "search_worker.cu": WORKER_EDITS,
        staging / "segmented_sieve.cuh": SIEVE_EDITS,
        staging / "search_pipeline.cuh": PIPELINE_EDITS,
    }
    patched = {path: _edit_source(path, changes) for path, changes in edits.items()}
    for path, contents in patched.items():
        path.write_bytes(contents)
