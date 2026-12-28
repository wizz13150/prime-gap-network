#include "opencl_runtime.h"
#include "opencl_kernel_source.h"
#include "dispatch_batch.h"
#include "../../../tests/opencl_cpu_compat.h"
#include "../prime_gap_native/memory_plan.h"
#include "../prime_gap_native/portable_platform.h"
#include "../prime_gap_native/resident_protocol.h"
#include "../prime_gap_native/scout_version.h"

#define __host__
#define __device__
#define __forceinline__ inline
#include "../prime_gap_native/pgn_mr96.cuh"
#undef __forceinline__
#undef __device__
#undef __host__

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <memory>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#ifdef __linux__
#include <csignal>
#include <sys/prctl.h>
#endif
#ifdef _WIN32
#include <shellapi.h>
#endif

namespace {
using namespace pgn_opencl;
using Number = pgn_cpu::PgnNumber;
using Clock = std::chrono::steady_clock;

constexpr uint32_t sieveLimit = pgn_cpu::PGN_SIEVE_LIMIT;
constexpr uint32_t tileWords = pgn_cpu::PGN_TILE_WORDS;
constexpr uint32_t tileSpan = pgn_cpu::PGN_TILE_SPAN;
constexpr uint32_t sieveChunk = 128u * tileSpan;
constexpr uint32_t gapCapacity = 4095;
constexpr uint32_t localSieveLimit = 20000;
constexpr uint32_t defaultAuditSm = 82;
constexpr uint64_t fixtureLimit = 1048576;
constexpr size_t lanes = 64;
constexpr uint32_t highWordEnd = 128;
constexpr uint64_t localMemoryRequired = 16u * 1024u;

uint64_t low64(Number n) {
    return (uint64_t(n.word[1]) << 32) | n.word[0];
}

Number withOffset(Number base, uint64_t offset) {
    return pgn_cpu::pgn_add(base, pgn_cpu::pgn_number(uint32_t(offset), uint32_t(offset >> 32), 0));
}

Number parseNumber(std::string_view text) {
    if (text.empty())
        throw std::runtime_error("Expected a decimal start");
    Number value{};
    for (const char digit : text) {
        if (digit < '0' || digit > '9')
            throw std::runtime_error("Expected a decimal start");
        uint64_t carry = unsigned(digit - '0');
        for (auto &word : value.word) {
            carry += uint64_t(word) * 10;
            word = uint32_t(carry);
            carry >>= 32;
        }
        if (carry != 0)
            throw std::runtime_error("Start overflows 96 bits");
    }
    return value;
}

std::string decimal(Number n) {
    std::string result;
    do {
        uint64_t rem = 0;
        for (int i = 2; i >= 0; --i) {
            const uint64_t value = (rem << 32) | n.word[i];
            n.word[i] = uint32_t(value / 10);
            rem = value % 10;
        }
        result.push_back(char('0' + rem));
    } while (n.word[0] || n.word[1] || n.word[2]);
    std::reverse(result.begin(), result.end());
    return result;
}

struct NativeJob {
    bool plan = false;
    std::string stopFile, stateFile, logFile, driver;
    double stateEvery = 30.0;
};

struct StopRequested {};

void checkStop(const std::string &path) {
    if (pgn_platform::exists(path))
        throw StopRequested{};
}

uint64_t parseU64(std::string_view text) {
    uint64_t value = 0;
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
    if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size())
        throw std::runtime_error("Expected an unsigned decimal integer");
    return value;
}

struct Range {
    Number start;
    uint64_t length;
};

constexpr std::array<std::array<uint32_t, 4>, pgn_cpu::PGN_EXPANDED_PATTERN_COUNT> patternPrimes{{
    {{11, 13, 17, 0}}, {{19, 23, 0, 0}}, {{29, 31, 0, 0}},
    {{37, 41, 0, 0}}, {{43, 47, 0, 0}},
    {{53, 59, 0, 0}}, {{61, 67, 0, 0}}, {{71, 73, 0, 0}}, {{79, 83, 0, 0}},
    {{89, 97, 0, 0}}, {{101, 103, 0, 0}}, {{107, 109, 0, 0}}, {{113, 127, 0, 0}},
    {{131, 137, 0, 0}}, {{139, 149, 0, 0}}, {{151, 157, 0, 0}}, {{163, 167, 0, 0}},
    {{173, 179, 0, 0}}, {{181, 191, 0, 0}}, {{193, 197, 0, 0}}, {{199, 211, 0, 0}},
    {{223, 227, 0, 0}}, {{229, 233, 0, 0}}, {{239, 241, 0, 0}}, {{251, 257, 0, 0}}
}};

uint32_t ceilDiv(uint32_t n, uint32_t unit) {
    return n / unit + (n % unit != 0u);
}

struct Tables {
    std::vector<uint32_t> primes, patterns;
    uint32_t medium = 0;
    bool expanded;
    uint32_t patternCount;

    Tables(uint32_t localLimit, bool expandPatterns)
        : expanded(expandPatterns && localLimit >= pgn_cpu::PGN_EXPANDED_SMALL_LIMIT),
          patternCount(expanded ? pgn_cpu::PGN_EXPANDED_PATTERN_COUNT : pgn_cpu::PGN_PATTERN_COUNT) {
        const uint32_t last = patternCount - 1u;
        patterns.reserve(pgn_cpu::pgn_pattern_offset[last] + 3u * pgn_cpu::pgn_period[last]);
        std::vector<bool> composite(sieveLimit + 1u);
        for (uint32_t p = 2; p <= sieveLimit; ++p) {
            if (composite[p])
                continue;
            if (p <= sieveLimit / p) {
                for (uint32_t multiple = p * p; multiple <= sieveLimit; multiple += p)
                    composite[multiple] = true;
            }
            if (p <= pgn_cpu::PGN_SMALL_LIMIT)
                continue;
            uint32_t inverse = 1u;
            while ((p * inverse) % 210u != 1u)
                ++inverse;
            primes.insert(primes.end(), {p, uint32_t((uint64_t(1) << 32) / p), inverse});
            medium += p <= localLimit;
        }
        for (uint32_t i = 0; i < patternCount; ++i) {
            if (i == pgn_cpu::PGN_PATTERN_COUNT) {
                for (const uint32_t residue : pgn_cpu::pgn_wheel) {
                    for (uint32_t phase = 0; phase < pgn_cpu::PGN_WHEEL_SIZE; ++phase) {
                        const uint32_t at = residue * pgn_cpu::pgn_wheel[phase] % 210u;
                        const uint32_t step = pgn_cpu::pgn_step[phase];
                        const uint32_t correction = pgn_cpu::pgn_slot(at + residue * step)
                                                  - pgn_cpu::pgn_rank[at];
                        patterns.push_back(correction * 16u + step);
                    }
                }
            }
            const auto &group = patternPrimes[i];
            uint32_t period = 1u;
            for (const auto p : group) {
                if (p)
                    period *= p;
            }
            const auto base = patterns.size();
            if (period != pgn_cpu::pgn_period[i] || base != pgn_cpu::pgn_pattern_offset[i])
                throw std::runtime_error("Presieve table geometry disagrees with the kernels");
            patterns.resize(base + 3u * period);
            for (const uint32_t p : group) {
                if (!p)
                    continue;
                for (uint32_t value = p; value < 420u * period; value += p) {
                    const uint32_t residue = value % 210u;
                    const uint32_t rank = pgn_cpu::pgn_rank[residue];
                    if (pgn_cpu::pgn_wheel[rank] == residue) {
                        const uint32_t slot = value / 210u * pgn_cpu::PGN_WHEEL_SIZE + rank;
                        patterns[base + slot / 32u] |= 1u << (slot % 32u);
                    }
                }
            }
        }
    }

    uint32_t primeCount() const { return uint32_t(primes.size() / 3u); }

    void seedRoots(Number origin, uint64_t span, std::vector<uint32_t> &seeds) const {
        const uint32_t count = primeCount();
        seeds.resize(((span >> 32) + 1u) * count);
        for (uint32_t i = 0; i < count; ++i) {
            const uint32_t p = primes[3u * i];
            const uint32_t reciprocal = primes[3u * i + 1u];
            // Each bank moves the origin forward by one low word.
            const uint32_t radix = 0u - p * reciprocal;
            uint32_t seed = pgn_cpu::pgn_root(origin, p, reciprocal);
            for (size_t idx = i; idx < seeds.size(); idx += count) {
                seeds[idx] = seed;
                seed += radix;
                if (seed >= p)
                    seed -= p;
            }
        }
    }
};

using Gap = std::array<uint64_t, 2>;
using DeviceStats = std::array<uint32_t, 5>;
constexpr uint32_t walkCounterCount = 3;
struct Result {
    std::vector<uint32_t> sieve, primes;
    std::vector<Gap> gaps;
    uint64_t tests = 0, jumps = 0, bitmapReads = 0;
    uint64_t localMarks = 0, globalMarks = 0, squares = 0, patternLoads = 0;
};

struct Batch {
    Number origin;
    uint64_t offset, classOrigin, ownedEnd, requestedEnd, searchEnd;

    uint64_t span() const { return (searchEnd + 419u) / 420u * 420u; }
    size_t words() const { return size_t(span() / 420u * 3u); }

    pgn_cpu::PgnWalk geometry(uint32_t threshold, uint32_t owners) const {
        const auto slots = pgn_cpu::pgn_class_count(requestedEnd - classOrigin);
        return {classOrigin, slots, pgn_cpu::pgn_lower_slot(searchEnd), threshold,
                uint32_t(std::min<uint64_t>(owners, slots))};
    }
};

bool cpuPrime(Number n) {
    return pgn_mr96::prime12(low64(n), n.word[2]) == 1;
}

bool euler(Number n, uint32_t radix) {
    if (radix == 24)
        return pgn_cpu24::pgn_euler(pgn_cpu24::pgn_number(n.word[0], n.word[1], n.word[2]));
    return pgn_cpu::pgn_euler(n);
}

void acceptDescriptor(const Range &range, const Batch &batch, std::vector<Gap> &rows, Result &out) {
    // CUDA verifies every raw row before applying piece ownership and range clipping.
    for (const auto &row : rows) {
        const auto lower = withOffset(batch.origin, row[0]);
        const auto upper = withOffset(batch.origin, row[1]);
        if (row[0] >= row[1] || lower.word[2] != upper.word[2] ||
            !cpuPrime(lower) || !cpuPrime(upper))
            throw std::runtime_error("Descriptor proof rejected a candidate endpoint");
        for (auto low = low64(lower) + 2u; low < low64(upper); low += 2u) {
            if ((low % 3u + lower.word[2] % 3u) % 3u == 0 ||
                (low % 5u + lower.word[2] % 5u) % 5u == 0)
                continue;
            const auto inner = pgn_cpu::pgn_number(uint32_t(low), uint32_t(low >> 32), lower.word[2]);
            if (pgn_cpu::pgn_euler(inner) && pgn_mr96::screen13(low, lower.word[2]) != 0)
                throw std::runtime_error("Descriptor proof rejected a candidate interior");
        }
    }
    std::sort(rows.begin(), rows.end());
    for (const auto &row : rows) {
        const uint64_t lower = batch.offset + row[0];
        const uint64_t upper = batch.offset + row[1];
        if (row[0] >= batch.classOrigin && row[0] < batch.ownedEnd &&
            lower < range.length && upper < range.length)
            out.gaps.push_back({lower, upper});
    }
}

class CpuScan {
    Tables tables;
    uint32_t radix;

public:
    CpuScan(uint32_t sieveLocal, uint32_t wordRadix) : tables(sieveLocal, true), radix(wordRadix) {}

    std::vector<Gap> scan(const Batch &b, pgn_cpu::PgnWalk walk, uint64_t rangeLength, Result &out,
                          const Batch *) {
        using namespace pgn_cpu;
        std::vector<uint> bitmap(b.words());
        std::vector<Gap> rows;
        std::array<uint, tileWords> tile{};
        local_size = lanes;
        pgn_local_marks = pgn_global_marks = pgn_squares = 0;
        const auto span = uint32_t(b.span());
        std::vector<uint32_t> roots;
        if (tables.expanded)
            tables.seedRoots(b.origin, span, roots);
        const uint32_t *seeds = tables.expanded ? roots.data() : nullptr;
        for (group_id = 0; group_id * tileSpan < span; ++group_id)
            pgn_sieve(b.origin.word[0], b.origin.word[1], b.origin.word[2], span,
                      tables.primes.data(), tables.medium, tables.patterns.data(),
                      bitmap.data(), 0u, tile.data(), seeds, tables.primeCount(), tables.expanded);
        for (group_id = 0; group_id * PGN_SEGMENT_SPAN < span; ++group_id)
            pgn_large(b.origin.word[0], b.origin.word[1], b.origin.word[2], span,
                      tables.primes.data(), tables.medium, tables.primeCount(), bitmap.data(), 0u);
        for (uint id = 0; id < walk.jobs; ++id) {
            auto job = pgn_job(walk, id);
            for (auto slot = pgn_request(bitmap.data(), walk, &job); slot != pgn_no_position;
                 slot = pgn_request(bitmap.data(), walk, &job)) {
                ++job.tests;
                const auto upper = pgn_walk_value(slot);
                if (euler(withOffset(b.origin, upper), radix)) {
                    const auto lower = pgn_accept(walk, &job, slot);
                    if (lower != pgn_no_position)
                        rows.push_back({lower, lower + uint32_t(upper - lower)});
                }
            }
            out.tests += job.tests;
            out.jumps += job.jumps;
        }
        if (rows.size() > gapCapacity)
            throw std::runtime_error("CUDA descriptor result capacity exceeded");
        out.localMarks += pgn_local_marks;
        out.globalMarks += pgn_global_marks;
        out.squares += pgn_squares;
        out.patternLoads += uint64_t(b.words()) * tables.patternCount;

        // The independent exact bitmap is a CPU diagnostic only.
        const auto first = b.offset > rangeLength ? uint32_t(0u - b.offset) : uint32_t(b.classOrigin);
        auto slot = pgn_lower_slot(first);
        const auto end = std::min(b.ownedEnd, b.requestedEnd);
        for (uint value = first; value < end; ++value) {
            const auto index = uint32_t(b.offset + value);
            const uint bit = 1u << (index % 32u);
            const bool represented = pgn_walk_value(slot) == value;
            const bool marked = !represented || ((bitmap[slot / 32u] >> (slot % 32u)) & 1u);
            slot += represented;
            if (marked)
                out.sieve[index / 32u] |= bit;
            else if (cpuPrime(withOffset(b.origin, value)))
                out.primes[index / 32u] |= bit;
        }
        return rows;
    }
};

struct KernelTiming {
    double total = 0, longest = 0;
};

struct DispatchTrace {
    const char *name;
    size_t groups, lanes;
    double ms, idle;
    uint32_t tests = 0;
};

struct Timing {
    std::vector<DispatchTrace> trace;
    uint64_t sieveSpan = 0;
    uint64_t subgroupTests = 0, subgroupSlots = 0;
    uint64_t sievePrefetches = 0;
    double readOverlap = 0;
    double table = 0, transfer = 0, proof = 0;
    KernelTiming local, large, walk;
    double longest = 0, launchOverhead = 0;
    uint64_t sent = 0, received = 0, launches = 0;
};

double elapsedMs(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

struct GpuOptions {
    bool trace = false, guard = false, countBitmap = false, partWalk = false;
    bool traceLanes = false;
    uint32_t fixedGroups = 0, queueDepth = 0;
};

bool isIrisXe(const Device &device) {
    return device.vendor.find("Intel") != std::string::npos &&
           device.name.find("Iris(R) Xe Graphics") != std::string::npos;
}

bool isRadeon(const Device &device) {
    return device.vendor_id == 0x1002;
}

std::string kernelOptions(bool radeon, bool irisXe, const GpuOptions &config,
                          uint32_t sieveDivisor, bool expandedSieve, bool partialWalk) {
    std::string options = radeon ? "-cl-std=CL1.2 -DPGN_RADIX=24" : "-cl-std=CL1.2 -DPGN_RADIX=32";
    if (irisXe)
        options += " -DPGN_IRIS_XE=1";
    if (config.countBitmap)
        options += " -DPGN_COUNT_BITMAP=1";
    if (irisXe && config.traceLanes)
        options += " -DPGN_TRACE_LANES=1";
    if (sieveDivisor != 1)
        options += " -DPGN_TILE_DIVISOR=" + std::to_string(sieveDivisor);
    if (expandedSieve)
        options += " -DPGN_EXPANDED_SIEVE=1";
    if (partialWalk)
        options += " -DPGN_PART_WALK=1";
    return options;
}

class GpuScan {
    Tables tables;
    size_t local, sieveWidth;
    bool irisXe, radeon, trace, guard, forceParts, traceLanes;
    uint32_t fixedGroups, queueDepth, sieveDivisor;
    std::string stopFile;
    uint64_t previousEnd = 0;
    Queue queue;
    Program program;
    Kernel sieve, large, walk, walkTail;
    std::optional<Kernel> walkPart;
    Buffer primeTable, patternTable, bitmap, rows, stats, tailState;
    std::optional<Buffer> rootTable;
    std::vector<uint32_t> rootSeeds;
    struct SievePrefix {
        Event event;
        uint32_t groups, span;
        EventProfile stats{}, rows{};
    };
    std::optional<SievePrefix> sievePrefix;
    Timing timing;
    DispatchBatch sieveBatch, largeBatch, walkBatch;
    RadeonWalkDispatch radeonWalk;

    double record(EventProfile event, size_t groups, size_t width, KernelTiming &stage,
                  const char *name) {
        const double ms = event.milliseconds();
        if (guard && ms >= 50.0)
            throw std::runtime_error(std::string(name) + " dispatch reached 50 ms: " + std::to_string(ms));
        if (trace) {
            const double idle = previousEnd && event.start >= previousEnd
                                ? double(event.start - previousEnd) / 1'000'000.0 : 0.0;
            timing.trace.push_back({name, groups, groups * width, ms, idle});
            previousEnd = event.end;
        }
        stage.total += ms;
        stage.longest = std::max(stage.longest, ms);
        timing.longest = std::max(timing.longest, ms);
        ++timing.launches;
        return ms;
    }

    template <typename Prepare>
    void dispatchStage(const Kernel &kernel, KernelTiming &stage, const char *name,
                       DispatchBatch &batch, uint32_t units, uint32_t groupSpan, uint32_t budget,
                       uint32_t fixed, double growth, Prepare prepare) {
        const size_t width = &kernel == &sieve ? sieveWidth : local;
        struct Pending {
            Event event;
            uint32_t groups;
            bool full;
        };
        std::vector<Pending> pending;
        pending.reserve(queueDepth);
        for (uint32_t offset = 0, dispatch = 0; offset < units;) {
            checkStop(stopFile);
            const auto start = Clock::now();
            const uint32_t ceiling = std::min(budget, ceilDiv(units, groupSpan));
            const uint32_t depth = fixed || batch.settled || batch.limit >= ceiling ? queueDepth : 1u;
            for (uint32_t i = 0; i < depth && offset < units; ++i) {
                const uint32_t remaining = units - offset;
                const uint32_t available = ceilDiv(remaining, groupSpan);
                const uint32_t groups = fixed ? std::min(fixed, available)
                                              : batch.take(std::min(budget, available));
                const bool full = prepare(offset, groups, remaining, dispatch++);
                pending.push_back({queue.enqueue(kernel, groups * width, width), groups, full});
                offset += groups * groupSpan;
            }
            if (pending.size() > 1)
                queue.flush();
            double elapsed = 0.0;
            for (auto &entry : pending) {
                const double ms = record(entry.event.wait(), entry.groups, width, stage, name);
                if (!fixed)
                    batch.update(entry.groups, ms, entry.full, growth);
                elapsed += ms;
            }
            timing.launchOverhead += std::max(0.0, elapsedMs(start) - elapsed);
            pending.clear();
        }
    }

    void upload(const Buffer &target, const void *data, size_t bytes, size_t offset = 0) {
        const auto start = Clock::now();
        queue.write(target, data, bytes, offset);
        timing.table += elapsedMs(start);
        timing.sent += bytes;
    }

    void download(const Buffer &source, void *data, size_t bytes, size_t offset = 0,
                  EventProfile *independent = nullptr) {
        const auto start = Clock::now();
        if (independent)
            *independent = queue.readIndependent(source, data, bytes, offset);
        else
            queue.read(source, data, bytes, offset);
        timing.transfer += elapsedMs(start);
        timing.received += bytes;
    }

    static void setOrigin(const Kernel &k, Number n) {
        for (unsigned i = 0; i < 3; ++i)
            k.scalar(i, n.word[i]);
    }

    static void setWalk(const Kernel &k, Number origin, const pgn_cpu::PgnWalk &geometry) {
        setOrigin(k, origin);
        k.scalar(3, geometry.class_origin);
        k.scalar(4, geometry.slots);
        k.scalar(5, geometry.search_end);
        k.scalar(6, geometry.threshold);
        k.scalar(7, geometry.jobs);
    }

    static void setSieveRange(const Kernel &kernel, const Batch &batch, uint64_t offset, uint32_t span) {
        setOrigin(kernel, withOffset(batch.origin, offset));
        kernel.scalar(3, span);
        kernel.scalar(8, offset / 420u * 3u);
    }

    void seedSieve(const Batch &batch) {
        if (rootTable) {
            tables.seedRoots(batch.origin, batch.span(), rootSeeds);
            upload(*rootTable, rootSeeds.data(), rootSeeds.size() * sizeof(uint32_t));
        }
    }

    void sieveStage(const Kernel &kernel, const Batch &batch, uint64_t cursor, uint32_t span,
                    uint32_t groupSpan, DispatchBatch &dispatch, KernelTiming &timing, const char *name) {
        dispatchStage(kernel, timing, name, dispatch, span, groupSpan, dispatch.ceiling, 0, 8.0,
                      [&](uint32_t offset, uint32_t groups, uint32_t remaining, uint32_t) {
            const uint32_t covered = groups * groupSpan;
            setSieveRange(kernel, batch, cursor + offset, std::min(remaining, covered));
            return covered <= remaining;
        });
    }

    void prefetchSieve(const Batch &next) {
        seedSieve(next);
        const uint32_t groupSpan = tileSpan / sieveDivisor;
        const uint32_t firstChunk = uint32_t(std::min<uint64_t>(next.span(), sieveChunk));
        const uint32_t groups = sieveBatch.take(ceilDiv(firstChunk, groupSpan));
        const uint32_t span = std::min(firstChunk, groups * groupSpan);
        setSieveRange(sieve, next, 0, span);
        sievePrefix.emplace(SievePrefix{queue.enqueue(sieve, groups * sieveWidth, sieveWidth), groups, span});
        queue.flush();
    }

    uint32_t finishSievePrefix(uint32_t groupSpan) {
        if (!sievePrefix)
            return 0;
        const auto &prefix = *sievePrefix;
        const auto event = prefix.event.wait();
        const double ms = record(event, prefix.groups, sieveWidth, timing.local, "local");
        sieveBatch.update(prefix.groups, ms, prefix.span == prefix.groups * groupSpan, 8.0);
        for (const auto &read : {prefix.stats, prefix.rows}) {
            const auto start = std::max(event.start, read.start);
            const auto end = std::min(event.end, read.end);
            if (end > start)
                timing.readOverlap += double(end - start) / 1'000'000.0;
        }
        ++timing.sievePrefetches;
        const auto span = prefix.span;
        sievePrefix.reset();
        return span;
    }

    std::vector<Gap> collectRows(Result &out, const Batch *next) {
        // The current walk has completed. The next local sieve only writes the bitmap.
        if (next && !radeon)
            prefetchSieve(*next);
        DeviceStats counters{};
        download(stats, counters.data(), sizeof(counters), 0, sievePrefix ? &sievePrefix->stats : nullptr);
        if (counters[2] > gapCapacity)
            throw std::runtime_error("CUDA descriptor result capacity exceeded");
        std::vector<Gap> result(counters[2]);
        if (!result.empty())
            download(rows, result.data(), result.size() * sizeof(Gap), 0,
                     sievePrefix ? &sievePrefix->rows : nullptr);
        out.tests += counters[0];
        out.jumps += counters[1];
        out.bitmapReads += counters[4];
        return result;
    }

    std::vector<Gap> scanParts(const Batch &b, const pgn_cpu::PgnWalk &geometry, Result &out,
                               const Batch *next) {
        auto &part = *walkPart;
        const auto states = queue.buffer(size_t(geometry.jobs) * sizeof(pgn_cpu::PgnJob));
        using Progress = std::array<uint32_t, 5>;
        const auto progressBytes = sizeof(uint32_t) * (traceLanes ? 5u : 4u);
        const auto progress = queue.buffer(progressBytes);
        const DeviceStats counters{};
        upload(stats, counters.data(), sizeof(counters));
        setWalk(part, b.origin, geometry);
        part.buffer(13, states);
        part.scalar(14, geometry.jobs);
        part.buffer(17, progress);
        const uint32_t count = ceilDiv(geometry.jobs, uint32_t(local));
        const auto scan = [&](uint32_t first, uint32_t groups, uint32_t resume, uint32_t candidates) {
            checkStop(stopFile);
            Progress partial{};
            upload(progress, partial.data(), progressBytes);
            part.scalar(8, first);
            part.scalar(15, resume);
            part.scalar(16, candidates);
            const auto start = Clock::now();
            const double ms = record(queue.enqueue(part, local * groups, local).wait(),
                                     groups, local, timing.walk, "walk");
            timing.launchOverhead += std::max(0.0, elapsedMs(start) - ms);
            download(progress, partial.data(), progressBytes);
            if (trace)
                timing.trace.back().tests = partial[0];
            if (traceLanes) {
                timing.subgroupTests += partial[0];
                timing.subgroupSlots += partial[4];
            }
            out.tests += partial[0];
            out.jumps += partial[1];
            out.bitmapReads += partial[2];
            return std::pair{partial, ms};
        };
        if (radeon) {
            radeonWalk.beginDescriptor();
            while (!radeonWalk.done(count)) {
                const auto slice = radeonWalk.next(count);
                const auto [partial, ms] = scan(slice.first, slice.groups, slice.resume, slice.candidates);
                radeonWalk.completed(slice, ms, partial[0], uint32_t(local), partial[3] != 0);
            }
            return collectRows(out, next);
        }
        DispatchBatch window{512u, 22};
        for (uint32_t first = 0; first < count;) {
            const uint32_t groups = window.take(count - first);
            uint32_t resume = 0;
            double longest = 0;
            do {
                const auto [partial, ms] = scan(first, groups, resume, 32u);
                longest = std::max(longest, ms);
                resume = partial[3];
            } while (resume);
            first += groups;
            window.update(groups, longest, first < count, 4.0);
        }
        return collectRows(out, next);
    }

public:
    GpuScan(const Runtime &runtime, const Device &device, size_t words, uint32_t sieveLocal,
            const GpuOptions &config, std::string stop = {})
        : tables(sieveLocal, isIrisXe(device)),
          local(device.vendor.find("Intel") != std::string::npos ? 32u : lanes),
          sieveWidth(tables.expanded ? 64u : local),
          irisXe(isIrisXe(device)), radeon(isRadeon(device)),
          trace(config.trace), guard(config.guard || trace || config.partWalk), forceParts(radeon || config.partWalk),
          traceLanes(irisXe && config.traceLanes),
          fixedGroups(config.fixedGroups),
          queueDepth(radeon ? 1u : (config.queueDepth ? config.queueDepth : (irisXe ? 4u : 1u))),
          sieveDivisor(irisXe && !tables.expanded ? 5u : 1u),
          stopFile(std::move(stop)),
          queue(runtime, device),
          program(queue.build(openclKernelSource,
                              kernelOptions(radeon, irisXe, config, sieveDivisor, tables.expanded,
                                            irisXe || forceParts).c_str())),
          sieve(program.kernel("pgn_sieve")), large(program.kernel("pgn_large")),
          walk(program.kernel("pgn_walk")), walkTail(program.kernel("pgn_walk_tail")),
          primeTable(queue.buffer(tables.primes.size() * sizeof(uint32_t))),
          patternTable(queue.buffer(tables.patterns.size() * sizeof(uint32_t))),
          bitmap(queue.buffer(words * sizeof(uint32_t))), rows(queue.buffer(gapCapacity * sizeof(Gap))),
          stats(queue.buffer(sizeof(DeviceStats) + (trace ? walkCounterCount *
                             ceilDiv(1024u * 1024u, local) * sizeof(uint32_t) : 0))),
          tailState(queue.buffer(sizeof(pgn_cpu::PgnJob))),
          sieveBatch{128u * sieveDivisor, 12, radeon}, largeBatch{128u, 12, radeon},
          walkBatch{irisXe ? 128u : 8192u, 24} {
        if (device.local_mem_bytes < localMemoryRequired || device.max_work_group_size < std::max(local, sieveWidth))
            throw std::runtime_error("OpenCL requires 16 KiB of local memory and a full work group");
        upload(primeTable, tables.primes.data(), tables.primes.size() * sizeof(uint32_t));
        upload(patternTable, tables.patterns.data(), tables.patterns.size() * sizeof(uint32_t));
        sieve.buffer(4, primeTable);
        sieve.scalar(5, tables.medium);
        sieve.buffer(6, patternTable);
        sieve.buffer(7, bitmap);
        sieve.local(9, sieveDivisor == 1 ? localMemoryRequired : tileWords / sieveDivisor * sizeof(uint32_t));
        if (tables.expanded) {
            const uint64_t span = uint64_t(words / 3u) * 420u;
            const size_t count = ((span >> 32) + 1u) * tables.primeCount();
            rootTable.emplace(queue.buffer(count * sizeof(uint32_t)));
            sieve.buffer(10, *rootTable);
            sieve.scalar(11, tables.primeCount());
        }
        large.buffer(4, primeTable);
        large.scalar(5, tables.medium);
        large.scalar(6, tables.primeCount());
        large.buffer(7, bitmap);
        walk.scalar(9, gapCapacity);
        walk.buffer(10, bitmap);
        walk.buffer(11, rows);
        walk.buffer(12, stats);
        walk.local(13, sizeof(uint32_t));
        walkTail.scalar(9, gapCapacity);
        walkTail.buffer(10, bitmap);
        walkTail.buffer(11, rows);
        walkTail.buffer(12, stats);
        walkTail.buffer(13, tailState);
        if (irisXe || forceParts) {
            walkPart.emplace(program.kernel("pgn_walk_part"));
            walkPart->scalar(9, gapCapacity);
            walkPart->buffer(10, bitmap);
            walkPart->buffer(11, rows);
            walkPart->buffer(12, stats);
        }
    }

    std::vector<Gap> scan(const Batch &b, pgn_cpu::PgnWalk geometry, uint64_t, Result &out,
                          const Batch *next) {
        const uint64_t slotsPerJob = geometry.jobs ? geometry.slots / geometry.jobs + 1u : 0;
        if (fixedGroups && slotsPerJob > 512u)
            throw std::runtime_error("Fixed groups require at most 512 class-30 slots per job");
        timing.sieveSpan += b.span();
        const uint32_t groupSpan = tileSpan / sieveDivisor;
        if (!sievePrefix)
            seedSieve(b);
        const uint32_t prefix = finishSievePrefix(groupSpan);
        for (uint64_t cursor = 0; cursor < b.span(); cursor += sieveChunk) {
            const uint32_t span = uint32_t(std::min<uint64_t>(sieveChunk, b.span() - cursor));
            const uint32_t ready = cursor ? 0u : prefix;
            if (ready < span)
                sieveStage(sieve, b, cursor + ready, span - ready, groupSpan, sieveBatch, timing.local, "local");
            if (tables.medium < tables.primeCount())
                sieveStage(large, b, cursor, span, pgn_cpu::PGN_SEGMENT_SPAN, largeBatch, timing.large, "large");
        }
        if (!geometry.jobs)
            return {};
        if (walkPart && !fixedGroups && (forceParts || slotsPerJob > 8192u))
            return scanParts(b, geometry, out, next);
        DeviceStats counters{};
        upload(stats, counters.data(), sizeof(counters));
        setWalk(walk, b.origin, geometry);
        // The last CUDA slice owns the division remainder.
        const bool splitTail = geometry.slots % geometry.jobs > 8192u;
        const uint32_t activeJobs = geometry.jobs - splitTail;
        walk.scalar(15, activeJobs);
        // Spread long audit slices over more groups without changing their boundaries.
        const uint32_t jobsPerLane = fixedGroups || (irisXe && slotsPerJob > 2048u)
                                      ? 1u : pgn_cpu::PGN_JOBS_PER_LANE;
        walk.scalar(14, jobsPerLane);
        const uint32_t jobsPerGroup = uint32_t(local * jobsPerLane);
        const uint32_t groups = ceilDiv(activeJobs, jobsPerGroup);
        // Bound the estimated work even when adding groups initially costs little.
        const uint32_t groupBudget = irisXe
            ? uint32_t(std::max<uint64_t>(1u, 67'200'000u / (slotsPerJob * jobsPerGroup)))
            : groups;
        std::vector<uint32_t> dispatchCounts(trace ? walkCounterCount * groups : 0);
        if (trace)
            upload(stats, dispatchCounts.data(), dispatchCounts.size() * sizeof(uint32_t), sizeof(counters));
        const size_t firstTrace = timing.trace.size();
        uint32_t dispatches = 0;
        dispatchStage(walk, timing.walk, "walk", walkBatch, groups, 1, groupBudget, fixedGroups, 2.0,
                      [&](uint32_t first, uint32_t step, uint32_t, uint32_t index) {
            walk.scalar(8, first);
            walk.scalar(16, trace ? uint32_t(counters.size()) + walkCounterCount * index : 0u);
            dispatches = index + 1u;
            return (first + step) * jobsPerGroup <= activeJobs;
        });
        if (trace) {
            download(stats, dispatchCounts.data(), walkCounterCount * dispatches * sizeof(uint32_t),
                     sizeof(counters));
            for (uint32_t i = 0; i < dispatches; ++i) {
                const uint32_t offset = walkCounterCount * i;
                timing.trace[firstTrace + i].tests = dispatchCounts[offset];
                out.tests += dispatchCounts[offset];
                out.jumps += dispatchCounts[offset + 1];
                out.bitmapReads += dispatchCounts[offset + 2];
            }
        }
        if (splitTail) {
            setWalk(walkTail, b.origin, geometry);
            uint32_t resume = 0, previousTests = 0;
            do {
                checkStop(stopFile);
                walkTail.scalar(8, resume);
                const auto start = Clock::now();
                const double ms = record(queue.enqueue(walkTail, 1, 1).wait(), 1, 1, timing.walk, "tail");
                timing.launchOverhead += std::max(0.0, elapsedMs(start) - ms);
                if (trace) {
                    download(stats, counters.data(), sizeof(counters));
                    resume = counters[3];
                    timing.trace.back().tests = counters[0] - previousTests;
                    previousTests = counters[0];
                } else {
                    download(stats, &resume, sizeof(resume), 3 * sizeof(resume));
                }
            } while (resume);
        }
        return collectRows(out, next);
    }

    Timing &times() { return timing; }
};

struct Plan {
    uint64_t block, blocks, remainder;
    uint32_t descriptorBlocks, auditSm;
    bool clipped;

    Batch batch(const Range &range, uint64_t firstBlock) const {
        const auto cursor = firstBlock * block;
        const auto owned = std::min<uint64_t>(descriptorBlocks, blocks - firstBlock);
        const auto physical = (owned + (firstBlock + owned < blocks)) * block;
        const auto requested = std::min(physical, range.length + remainder - cursor);
        const auto fromBase = withOffset(pgn_cpu::pgn_sub(range.start,
                                            pgn_cpu::pgn_number(uint32_t(remainder), 0u, 0u)), cursor);
        const auto lead = pgn_cpu::pgn_root(fromBase, 420u, uint32_t((uint64_t(1) << 32) / 420u));
        const auto origin = pgn_cpu::pgn_sub(fromBase, pgn_cpu::pgn_number(lead, 0u, 0u));
        return {origin, cursor - remainder - lead, lead, lead + owned * block, lead + requested,
                lead + (clipped ? requested : physical)};
    }
};

Plan makePlan(const Range &range, bool cpu, uint32_t cut, uint32_t auditSm, uint32_t descriptorBlocks) {
    if (range.start.word[2] >= highWordEnd)
        throw std::runtime_error("Range starts at or above 2^71");
    const auto native = pgn_release_plan::range(low64(range.start), range.start.word[2],
                                                range.length, descriptorBlocks);
    if (!native.valid)
        throw std::runtime_error(std::string("Invalid CUDA source range: ") + native.reason);
    if (!cpu)
        return {pgn_release_plan::BlockNumbers, native.blocks, native.remainder, descriptorBlocks,
                auditSm, native.tailClipped};
    const uint64_t block = cut ? ceilDiv(cut, 30u) * 30u : pgn_release_plan::BlockNumbers;
    const auto length = range.length + native.remainder;
    return {block, (length + block - 1u) / block, native.remainder, cut ? 1u : descriptorBlocks,
            auditSm, true};
}

template <typename Scanner>
double scanDescriptor(Scanner &scanner, const Range &range, const Plan &plan, uint32_t threshold,
                      uint64_t first, Result &out, bool prefetch) {
    const auto batch = plan.batch(range, first);
    const uint64_t nextBlock = first + plan.descriptorBlocks;
    const auto next = prefetch && nextBlock < plan.blocks
                        ? std::optional{plan.batch(range, nextBlock)} : std::nullopt;
    const uint32_t owners = plan.auditSm ? plan.auditSm * 1024u
                            : uint32_t(std::max<uint64_t>(1u, batch.requestedEnd / 14700u));
    auto rows = scanner.scan(batch, batch.geometry(threshold, owners), range.length, out,
                             next ? &*next : nullptr);
    const auto start = Clock::now();
    acceptDescriptor(range, batch, rows, out);
    return elapsedMs(start);
}

template <typename Scanner>
double scanRange(Scanner &scanner, const Range &range, const Plan &plan, uint32_t threshold, Result &out) {
    double proof = 0;
    for (uint64_t first = 0; first < plan.blocks; first += plan.descriptorBlocks)
        proof += scanDescriptor(scanner, range, plan, threshold, first, out, true);
    return proof;
}

void printWords(const std::vector<uint32_t> &words) {
    std::cout << '[';
    for (size_t i = 0; i < words.size(); ++i) {
        if (i)
            std::cout << ',';
        std::cout << words[i];
    }
    std::cout << ']';
}

void printResult(const Range &range, uint32_t threshold, uint32_t emit,
                 const Result &result, uint32_t sieveLocal) {
    std::cout << "{\"schema\":\"PGN_OPENCL_V2\",\"start\":\"" << decimal(range.start)
              << "\",\"length\":" << range.length << ",\"positions\":" << range.length
              << ",\"threshold\":" << threshold << ",\"emit_threshold\":" << emit
              << ",\"sieve_limit\":" << sieveLimit << ",\"gap_count\":" << result.gaps.size()
              << ",\"base2_tests\":" << result.tests << ",\"extra_base_tests\":0"
              << ",\"jumps\":" << result.jumps << ",\"sieve_local_limit\":" << sieveLocal;
    if (!result.primes.empty()) {
        std::cout << ",\"bitmap\":";
        printWords(result.primes);
        std::cout << ",\"sieve\":";
        printWords(result.sieve);
        std::cout << ",\"operations\":{\"pattern_loads\":" << result.patternLoads
                  << ",\"local_marks\":" << result.localMarks
                  << ",\"global_marks\":" << result.globalMarks
                  << ",\"montgomery_squares\":" << result.squares << '}';
    }
    std::cout << ",\"gaps\":[";
    bool first = true;
    for (const auto &gap : result.gaps) {
        if (gap[1] - gap[0] < emit)
            continue;
        if (!first)
            std::cout << ',';
        first = false;
        std::cout << "[\"" << decimal(withOffset(range.start, gap[0])) << "\",\""
                  << decimal(withOffset(range.start, gap[1])) << "\"]";
    }
    std::cout << "]}\n";
}

void printCudaGaps(const Range &range, uint32_t emit, const Result &result, std::ostream &output = std::cout) {
    output << std::fixed << std::setprecision(4);
    for (const auto &gap : result.gaps) {
        const uint64_t length = gap[1] - gap[0];
        if (length < emit)
            continue;
        const auto lower = withOffset(range.start, gap[0]);
        const auto upper = withOffset(range.start, gap[1]);
        const double magnitude = std::ldexp(double(lower.word[2]), 64) + double(low64(lower));
        output << "[phase0-gpu] GAP merit=" << double(length) / std::log(magnitude)
                  << " gap=" << length << " lower=" << decimal(lower)
                  << " upper=" << decimal(upper)
                  << " verified=1 proof=EXACT_ENDPOINTS_EULER_COMPOSITE record=off table=unknown\n";
    }
}

void printTime(const Timing &time, double wall, uint64_t count, const Result &result) {
    const auto stage = [count](const char *name, double ms, uint64_t bytes = 0) {
        const double rate = ms > 0 ? double(count) / (ms * 1.0e6) : 0.0;
        std::cerr << name << ' ' << ms << " ms " << rate << " G integers/s "
                  << bytes << " transfer bytes\n";
    };
    std::cerr << std::fixed << std::setprecision(3);
    stage("Table upload", time.table, time.sent);
    stage("Pattern and local sieve", time.local.total);
    stage("Large-prime sieve", time.large.total);
    stage("Prime walk", time.walk.total);
    stage("Result download", time.transfer, time.received);
    stage("CUDA descriptor proof", time.proof);
    stage("Wall", wall, time.sent + time.received);
    std::cerr << "Dispatches " << time.launches << ", longest " << time.longest << " ms"
              << ", host dispatch and wait overhead " << time.launchOverhead << " ms\n"
              << "Longest by stage: local " << time.local.longest << " ms, large "
              << time.large.longest << " ms, walk " << time.walk.longest << " ms\n"
              << "Base-2 walk tests " << result.tests << ", jumps " << result.jumps
              << ", qualifying gaps " << result.gaps.size() << '\n';
    std::cerr << "Physical sieve span " << time.sieveSpan << " integers\n";
    if (time.sievePrefetches)
        std::cerr << "Sieve lookahead " << time.sievePrefetches << " dispatches, "
                  << time.readOverlap << " ms overlapping result reads\n";
    if (time.subgroupSlots)
        std::cerr << "Resumed walk SIMD8 fill " << time.subgroupTests << " / " << time.subgroupSlots
                  << " test slots (" << 100.0 * double(time.subgroupTests) / double(time.subgroupSlots)
                  << "%)\n";
    if (result.bitmapReads && result.tests)
        std::cerr << "Bitmap loads " << result.bitmapReads << ", "
                  << double(result.bitmapReads) / double(result.tests) << " words per test\n";
    if (!time.trace.empty()) {
        std::ostringstream trace;
        trace << "stage,groups,lanes,ms,idle_ms,tests\n" << std::fixed << std::setprecision(6);
        for (const auto &row : time.trace)
            trace << row.name << ',' << row.groups << ',' << row.lanes << ',' << row.ms
                  << ',' << row.idle << ',' << row.tests << '\n';
        std::cerr << trace.str();
    }
}

std::string jsonText(std::string_view text) {
    std::string quoted = "\"";
    for (const unsigned char one : text) {
        if (one == '"' || one == '\\')
            quoted += '\\';
        quoted += one < 0x20 || one > 0x7e ? '?' : char(one);
    }
    return quoted + '"';
}

size_t bitmapWords(const Range &range, const Plan &plan) {
    return size_t((plan.batch(range, 0).searchEnd + 838u) / 420u * 3u);
}

struct NativeMemory {
    uint64_t bitmap = 0, results = 0, other = 0, free = 0, total = 0, maxLength = 0;
    const char *reason = "insufficient_free_device_memory";

    uint64_t allocation() const { return bitmap + results + other; }
    bool fits() const { return std::strcmp(reason, "ok") == 0; }
};

NativeMemory nativeMemory(const Device &device, const Range &range, const Plan &plan,
                          uint32_t sieveLocal, const GpuOptions &gpu) {
    const bool iris = isIrisXe(device);
    const Tables tables(sieveLocal, iris);
    const uint64_t words = bitmapWords(range, plan);
    const uint64_t tableBytes = (tables.primes.size() + tables.patterns.size()) * sizeof(uint32_t);
    const uint64_t seedBytes = tables.expanded
        ? (((words / 3u * 420u) >> 32) + 1u) * tables.primeCount() * sizeof(uint32_t) : 0;
    const uint64_t statsBytes = sizeof(DeviceStats) + (gpu.trace ? walkCounterCount *
        ceilDiv(1024u * 1024u, device.vendor.find("Intel") != std::string::npos ? 32u : lanes) *
        sizeof(uint32_t) : 0);
    const uint64_t partBytes = (iris || isRadeon(device) || gpu.partWalk)
        ? plan.auditSm * 1024u * sizeof(pgn_cpu::PgnJob) : 0;
    NativeMemory memory{words * sizeof(uint32_t), gapCapacity * sizeof(Gap),
        tableBytes + seedBytes + statsBytes + partBytes + sizeof(pgn_cpu::PgnJob) +
            (partBytes ? 5u * sizeof(uint32_t) : 0),
        device.global_mem_bytes, device.global_mem_bytes};
    if (device.local_mem_bytes < localMemoryRequired ||
        device.max_work_group_size < (device.vendor.find("Intel") != std::string::npos &&
                                     !tables.expanded ? 32u : lanes)) {
        memory.reason = "insufficient_opencl_local_resources";
    } else if (std::max({memory.bitmap, memory.results, tableBytes, seedBytes, statsBytes, partBytes}) >
               device.max_alloc_bytes) {
        memory.reason = "insufficient_opencl_max_allocation";
    } else if (memory.allocation() + pgn_release_plan::Margin <= memory.total) {
        memory.reason = "ok";
        const uint64_t unlimited = pgn_release_plan::MaxBlocks * plan.block - plan.remainder;
        const uint64_t tail = UINT64_MAX - low64(range.start);
        memory.maxLength = tail < unlimited ? tail + 1 : unlimited;
        // A short final descriptor does not establish that a full descriptor fits.
        if (plan.blocks <= plan.descriptorBlocks)
            memory.maxLength = std::min(memory.maxLength, range.length);
    }
    return memory;
}

void printPlan(const Range &range, uint32_t threshold, uint32_t profile,
               const pgn_release_plan::Range &native, const NativeMemory &memory) {
    const char *reason = native.valid ? memory.reason : native.reason;
    std::cout << "{\"schema\":\"pgn-memory-plan-1\",\"gap_runtime_schema\":\"PGN_NATIVE_GAP_RUNTIME_V1\""
              << ",\"optimized_domain_schema\":\"SCOUT_WORD_DOMAINS_V1\",\"optimized_high_begin\":4"
              << ",\"optimized_high_end\":" << highWordEnd
              << ",\"word_tail_clipping\":true,\"minimum_gap_floor\":30,\"bounded_scan\":true"
              << ",\"gap_min\":" << threshold << ",\"arithmetic_backend\":\"opencl\""
              << ",\"profile_k\":" << profile << ",\"build_arch\":0"
              << ",\"range_valid\":" << (native.valid ? "true" : "false")
              << ",\"fits\":" << (native.valid && memory.fits() ? "true" : "false")
              << ",\"reason\":" << jsonText(reason)
              << ",\"start\":" << jsonText(decimal(range.start))
              << ",\"length\":" << jsonText(std::to_string(range.length))
              << ",\"high_word\":" << range.start.word[2] << ",\"base_low\":" << native.base
              << ",\"floor_remainder\":" << native.remainder << ",\"blocks\":" << native.blocks
              << ",\"descriptor_count\":" << native.count
              << ",\"bitmap_bytes\":" << memory.bitmap << ",\"result_bytes\":" << memory.results
              << ",\"proofs_bytes\":0,\"descriptor_bytes\":0,\"other_device_bytes\":" << memory.other
              << ",\"device_allocation_bytes\":" << memory.allocation()
              << ",\"margin_bytes\":" << pgn_release_plan::Margin
              << ",\"required_device_bytes\":" << memory.allocation() + pgn_release_plan::Margin
              << ",\"free_device_bytes\":" << memory.free << ",\"total_device_bytes\":" << memory.total
              << ",\"mapped_host_bytes\":0,\"max_descriptor_count_fit\":"
              << (memory.maxLength ? (memory.maxLength + native.remainder - 1) /
                  (profile * pgn_release_plan::BlockNumbers) + 1 : 0)
              << ",\"max_length_fit\":" << memory.maxLength << "}\n";
}

struct Checkpoint {
    char magic[8];
    uint64_t low, high, length, positions, tests, gaps, batches;
};
static_assert(sizeof(Checkpoint) == 64, "PGNS_GAP32 exact byte contract");

Checkpoint readCheckpoint(const Range &range, uint32_t gap, const std::string &path) {
    Checkpoint saved{{'P', 'G', 'N', 'S', char(gap), char(gap >> 8), char(gap >> 16), char(gap >> 24)},
                     low64(range.start), range.start.word[2], range.length, 0, 0, 0, 0};
    if (!pgn_platform::exists(path))
        return saved;
    std::ifstream input(std::filesystem::u8path(path), std::ios::binary);
    Checkpoint prior{};
    if (!input.read(reinterpret_cast<char *>(&prior), sizeof(prior)) ||
        input.peek() != std::char_traits<char>::eof() || std::memcmp(prior.magic, saved.magic, 8) ||
        prior.low != saved.low || prior.high != saved.high || prior.length != saved.length ||
        prior.positions >= saved.length)
        throw std::invalid_argument("Checkpoint identity incompatible; preserved, no restart");
    return prior;
}

bool publishCheckpoint(const std::string &path, const Checkpoint &checkpoint) {
    const auto result = pgn_checkpoint::publish(path, &checkpoint, sizeof(checkpoint));
    pgn_checkpoint::report(result);
    return result.ok;
}

template <typename Scanner>
int searchCheckpointed(Scanner &scanner, const Range &range, const Plan &plan, const NativeJob &job,
                       Checkpoint saved, uint32_t threshold, uint32_t emit) {
    std::ofstream log;
    if (!job.logFile.empty()) {
        log.open(std::filesystem::u8path(job.logFile), std::ios::binary | std::ios::app);
        if (!log)
            throw std::runtime_error("Cannot open gap log");
    }
    const auto started = Clock::now();
    auto lastSaved = started;
    const uint64_t resumed = saved.positions;
    uint64_t emitted = 0;
    try {
        for (uint64_t first = 0; first < plan.blocks; first += plan.descriptorBlocks) {
            checkStop(job.stopFile);
            Result result;
            scanDescriptor(scanner, range, plan, threshold, first, result, false);
            std::ostringstream lines;
            printCudaGaps(range, emit, result, lines);
            const auto payload = lines.str();
            if (log.is_open() && !(log << payload << std::flush))
                throw std::runtime_error("Cannot write gap log");
            std::cout << payload;
            emitted += std::count_if(result.gaps.begin(), result.gaps.end(), [emit](const Gap &gap) {
                return gap[1] - gap[0] >= emit;
            });
            saved.tests += result.tests;
            saved.gaps += result.gaps.size();
            ++saved.batches;
            saved.positions = resumed + std::min(range.length,
                (first + plan.descriptorBlocks) * plan.block - plan.remainder);
            std::cout << "[pgn-counters] time_ns=" << pgn_platform::observedNs()
                      << " positions=" << saved.positions << " gaps=" << saved.gaps
                      << " tests=" << saved.tests << " batches=" << saved.batches
                      << " processed_gaps=" << saved.gaps << " emitted_gaps=" << emitted << '\n';
            const auto now = Clock::now();
            if (saved.positions < saved.length && now - lastSaved > std::chrono::duration<double>(job.stateEvery)) {
                if (!publishCheckpoint(job.stateFile, saved))
                    return 5;
                lastSaved = now;
            }
        }
    } catch (const StopRequested &) {
        if (!publishCheckpoint(job.stateFile, saved))
            return 5;
        std::cout << "[phase0-gpu] stopped positions=" << saved.positions
                  << " checkpoint=" << job.stateFile << '\n';
        return 0;
    }
    if (saved.positions != saved.length)
        return 7;
    const auto archived = pgn_checkpoint::archive(job.stateFile);
    pgn_checkpoint::report(archived);
    if (!archived.ok)
        return 5;
    std::cout << "[phase0-gpu] gaps reported=" << saved.gaps
              << " verification_failures=0 records_new=0\n[phase0-gpu] --- end ---\n";
    return 0;
}

// What Horizon reads to name the cards: horizon_hardware_probe.parse_opencl_inventory.
void listJson(const std::vector<Device> &devices) {
    std::cout << "{\"schema\":\"PGN_OPENCL_HARDWARE_V1\",\"devices\":[";
    for (size_t i = 0; i < devices.size(); ++i) {
        const auto &device = devices[i];
        const auto orNull = [](const std::string &text) { return text.empty() ? std::string("null") : jsonText(text); };
        std::cout << (i ? "," : "") << "{\"vendor_id\":" << device.vendor_id << ",\"name\":" << jsonText(device.name)
                  << ",\"driver_version\":" << jsonText(device.driver) << ",\"discrete\":"
                  << (device.discrete ? "true" : "false") << ",\"uuid\":" << orNull(device.uuid)
                  << ",\"pci_bus\":" << orNull(device.pci_bus)
                  << ",\"compute_capability\":" << orNull(device.compute_capability)
                  << ",\"memory_total_bytes\":" << device.global_mem_bytes
                  << ",\"max_allocation_bytes\":" << device.max_alloc_bytes
                  << ",\"local_memory_bytes\":" << device.local_mem_bytes
                  << ",\"max_work_group_size\":" << device.max_work_group_size << '}';
    }
    std::cout << "]}\n";
}

void usage() {
    std::cout << "prime-gap-worker-opencl --list | --list-json | --self-test | --range <start> <length>\n"
                 "  --device <index, exact name or card id> --gap-min <n> --emit-min-gap <n> --time\n"
                 "  --audit-sm <CUDA SM count> --descriptor-blocks <8|16|32|64>\n"
                 "  --sieve-local-limit <n>\n"
                 "  --guard-dispatch | --trace-dispatch [--walk-groups <1..256>]\n"
                 "  --trace-lanes (resumed walk on Iris Xe)\n"
                 "  --queue-depth <1..4>\n"
                 "  --count-bitmap | --walk-parts\n"
                 "  [--plan] --start <decimal> --length <decimal> --profile-k <8|16|32|64>\n"
                 "  --self-test --range <start> <length> [--fixture-cut <integers>] [--radix <24|32>]\n";
}

int run(int argc, char **argv) {
    bool list = false, json = false, cpu = false, time = false;
    GpuOptions gpu;
    std::string_view deviceSelector = "0";
    uint32_t threshold = 960;
    uint32_t fixtureCut = 0, auditSm = 0, descriptorBlocks = 64, sieveLocal = 0;
    uint32_t radix = 0;
    std::optional<uint32_t> emit;
    std::optional<Range> requested;
    std::optional<Number> nativeStart;
    std::optional<uint64_t> nativeLength;
    NativeJob native;
    bool nativeMode = false;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        const auto next = [&]() -> std::string_view {
            if (++i == argc)
                throw std::runtime_error("Missing argument value");
            return argv[i];
        };
        if (arg == "--help" || arg == "-h") {
            usage();
            return 0;
        } else if (arg == "--version") {
            std::cout << "prime-gap-worker-opencl " SCOUT_VERSION "\n";
            return 0;
        } else if (arg == "--capabilities") {
            std::cout << "{\"schema\":\"pgn-engine-module-1\",\"id\":\"opencl-continuous-source-v1\","
                         "\"protocol\":\"phase0-source-1\",\"memory_plan\":true,"
                         "\"gap_min_dynamic\":true,\"checkpoint_schema\":\"PGNS_GAP32_64B\","
                         "\"resident_schema\":\"SCOUT_RESIDENT_JOB_V1\"}\n";
            return 0;
        } else if (arg == "--plan") {
            nativeMode = native.plan = true;
        } else if (arg == "--start") {
            nativeMode = true;
            nativeStart = parseNumber(next());
        } else if (arg == "--length") {
            nativeMode = true;
            nativeLength = parseU64(next());
        } else if (arg == "--state" || arg == "--log" || arg == "--stop-file") {
            nativeMode = true;
            auto &path = arg == "--state" ? native.stateFile : arg == "--log" ? native.logFile : native.stopFile;
            path = next();
        } else if (arg == "--state-every" || arg == "--progress") {
            const std::string interval(next());
            size_t consumed = 0;
            const double seconds = std::stod(interval, &consumed);
            if (consumed != interval.size() || !std::isfinite(seconds) || seconds <= 0)
                throw std::invalid_argument("Invalid interval");
            if (arg == "--state-every")
                native.stateEvery = seconds;
        } else if (arg == "--engine") {
            if (next() != "walk")
                throw std::invalid_argument("Unsupported engine");
        } else if (arg == "--no-records") {
            continue;
        } else if (arg == "--driver-version") {
            native.driver = next();
#ifdef __linux__
        } else if (arg == "--owner-pid") {
            const auto pid = parseU64(next());
            if (pid != 0 && (pid <= 1 || pid > INT32_MAX ||
                std::signal(SIGTERM, SIG_DFL) == SIG_ERR ||
                ::prctl(PR_SET_PDEATHSIG, SIGTERM, 0UL, 0UL, 0UL) != 0 ||
                uint64_t(::getppid()) != pid))
                throw std::invalid_argument("Invalid private owner PID; no GPU touched");
#endif
        } else if (arg == "--list") {
            list = true;
        } else if (arg == "--list-json") {
            list = json = true;
        } else if (arg == "--self-test") {
            cpu = true;
        } else if (arg == "--time") {
            time = true;
        } else if (arg == "--trace-dispatch") {
            gpu.trace = time = true;
        } else if (arg == "--trace-lanes") {
            gpu.traceLanes = gpu.trace = time = true;
        } else if (arg == "--guard-dispatch") {
            gpu.guard = true;
        } else if (arg == "--queue-depth") {
            const auto depth = parseU64(next());
            if (!depth || depth > 4)
                throw std::runtime_error("Queue depth must be between 1 and 4");
            gpu.queueDepth = uint32_t(depth);
        } else if (arg == "--count-bitmap") {
            gpu.countBitmap = gpu.trace = time = true;
        } else if (arg == "--walk-parts") {
            gpu.partWalk = true;
        } else if (arg == "--walk-groups") {
            const auto groups = parseU64(next());
            if (!groups || groups > 256)
                throw std::runtime_error("Fixed walk groups must be between 1 and 256");
            gpu.fixedGroups = uint32_t(groups);
        } else if (arg == "--device") {
            deviceSelector = next();
        } else if (arg == "--range") {
            const auto start = parseNumber(next());
            requested = Range{start, parseU64(next())};
        } else if (arg == "--fixture-cut") {
            const uint64_t cut = parseU64(next());
            if (!cut || cut > fixtureLimit)
                throw std::runtime_error("Fixture cut is outside the fixture limits");
            fixtureCut = uint32_t(cut);
        } else if (arg == "--audit-sm") {
            const auto count = parseU64(next());
            if (!count || count > 1024)
                throw std::runtime_error("CUDA SM count is outside the profile limits");
            auditSm = uint32_t(count);
        } else if (arg == "--descriptor-blocks" || arg == "--profile-k") {
            const auto count = parseU64(next());
            if (count != 8 && count != 16 && count != 32 && count != 64)
                throw std::runtime_error("Invalid CUDA descriptor block count");
            descriptorBlocks = uint32_t(count);
        } else if (arg == "--sieve-local-limit") {
            const auto limit = parseU64(next());
            if (limit < pgn_cpu::PGN_SMALL_LIMIT || limit > sieveLimit)
                throw std::runtime_error("Local sieve limit is outside the sieve limits");
            sieveLocal = uint32_t(limit);
        } else if (arg == "--radix") {
            const auto bits = parseU64(next());
            if (bits != 24 && bits != 32)
                throw std::runtime_error("Invalid CPU Montgomery radix");
            radix = uint32_t(bits);
        } else if (arg == "--gap-min" || arg == "--emit-min-gap") {
            const uint64_t minimum = parseU64(next());
            const auto maximum = arg == "--gap-min" ? uint64_t(INT32_MAX) : uint64_t(UINT32_MAX);
            if (minimum < 30 || minimum > maximum)
                throw std::runtime_error("Gap threshold is outside the native worker limits");
            if (arg == "--gap-min")
                threshold = uint32_t(minimum);
            else
                emit = uint32_t(minimum);
        } else {
            throw std::invalid_argument("Unknown option: " + std::string(arg));
        }
    }

    if (nativeMode) {
        if (cpu || list || requested || !nativeStart || !nativeLength)
            throw std::invalid_argument("Invalid decimal source interval");
        if (native.plan && (!native.stopFile.empty() || !native.stateFile.empty() || !native.logFile.empty()))
            throw std::invalid_argument("--plan cannot mutate or use search checkpoint/log/stop files.");
        if (!native.plan && !native.stopFile.empty() && native.stateFile.empty())
            throw std::invalid_argument("--stop-file requires --state");
        requested = Range{*nativeStart, *nativeLength};
        auto interval = pgn_release_plan::range(low64(*nativeStart), nativeStart->word[2],
                                                *nativeLength, descriptorBlocks);
        if (nativeStart->word[2] >= highWordEnd) {
            interval.valid = false;
            interval.reason = "unsupported_high_word";
        }
        if (!interval.valid) {
            if (native.plan)
                printPlan(*requested, threshold, descriptorBlocks, interval, {});
            else
                std::cerr << "Invalid source interval: " << interval.reason << '\n';
            return 1;
        }
    }

    if ((list || cpu) && (gpu.trace || gpu.guard || gpu.fixedGroups || gpu.queueDepth || gpu.partWalk))
        throw std::runtime_error("Dispatch options require a GPU search range");
    if (gpu.fixedGroups && !gpu.trace)
        throw std::runtime_error("Fixed walk groups require --trace-dispatch");
    if (list) {
        if (cpu || requested)
            throw std::runtime_error("Use --list on its own");
        const Runtime runtime;
        const auto &devices = runtime.devices();
        if (json) {
            listJson(devices);
            return 0;
        }
        for (size_t i = 0; i < devices.size(); ++i) {
            const auto &device = devices[i];
            std::cout << i << ' ' << device.vendor << ' ' << device.name << " | driver " << device.driver
                      << " | " << device.version << " | local " << device.local_mem_bytes
                      << " B | max allocation " << device.max_alloc_bytes << " B | global "
                      << device.global_mem_bytes << " B\n";
        }
        if (devices.empty())
            std::cout << "No OpenCL GPU found\n";
        return 0;
    }
    if (!requested && !cpu) {
        usage();
        return 1;
    }
    if ((fixtureCut || radix) && !cpu)
        throw std::runtime_error("Fixture options require --self-test");
    const auto started = Clock::now();
    const auto fixture = Range{parseNumber("150034613206400186773"), 4097};
    const auto range = requested.value_or(fixture);
    const auto plan = makePlan(range, cpu, fixtureCut, auditSm ? auditSm : (cpu ? 0u : defaultAuditSm),
                               descriptorBlocks);
    const auto emitThreshold = emit.value_or(threshold);
    Result result;
    if (cpu) {
        if (range.length > fixtureLimit)
            throw std::runtime_error("CPU fixtures are limited to 1048576 integers");
        const size_t words = (size_t(range.length) + 31u) / 32u;
        result.sieve.resize(words);
        result.primes.resize(words);
        if (!sieveLocal)
            sieveLocal = localSieveLimit;
        CpuScan scanner(sieveLocal, radix ? radix : 32u);
        scanRange(scanner, range, plan, threshold, result);
        if (!requested && threshold == 960 && result.gaps != std::vector<Gap>{{1000u, 2220u}})
            throw std::runtime_error("CPU fixture missed the known gap");
        if (!requested)
            std::cout << "CPU self-test passed\n";
        else
            printResult(range, threshold, emitThreshold, result, sieveLocal);
        if (time) {
            if (!requested)
                printCudaGaps(range, emitThreshold, result);
            std::cerr << "CPU fixture " << elapsedMs(started) << " ms, base-2 walk tests " << result.tests
                      << ", Montgomery squares " << result.squares << '\n';
        }
        return 0;
    }

    const Runtime runtime;
    const auto &devices = runtime.devices();
    const Device *selected = nullptr;
    if (!nativeMode && !deviceSelector.empty() &&
        deviceSelector.find_first_not_of("0123456789") == std::string_view::npos) {
        const auto index = parseU64(deviceSelector);
        if (index < devices.size())
            selected = &devices[size_t(index)];
    } else {
        for (const auto &device : devices) {
            const bool identified = (!device.uuid.empty() && "OPENCL-UUID-" + device.uuid == deviceSelector) ||
                                    (!device.pci_bus.empty() && "OPENCL-PCI-" + device.pci_bus == deviceSelector);
            if (!(identified || (!nativeMode && device.name == deviceSelector)) ||
                (!native.driver.empty() && device.driver != native.driver))
                continue;
            if (selected)
                throw std::invalid_argument("Requested OpenCL GPU identity is ambiguous");
            selected = &device;
        }
    }
    if (!selected || (nativeMode && (native.driver.empty() || !selected->discrete)))
        throw std::invalid_argument("Requested OpenCL GPU or pinned driver was not found");
    if (!sieveLocal)
        sieveLocal = isIrisXe(*selected) ? sieveLimit : localSieveLimit;
    if (nativeMode) {
        const auto interval = pgn_release_plan::range(low64(range.start), range.start.word[2],
                                                       range.length, descriptorBlocks);
        if (native.plan) {
            printPlan(range, threshold, descriptorBlocks, interval,
                      nativeMemory(*selected, range, plan, sieveLocal, gpu));
            return 0;
        }
        const auto saved = readCheckpoint(range, threshold, native.stateFile);
        const Range remaining{withOffset(range.start, saved.positions), range.length - saved.positions};
        const auto tail = makePlan(remaining, false, 0, plan.auditSm, descriptorBlocks);
        const auto memory = nativeMemory(*selected, remaining, tail, sieveLocal, gpu);
        if (!memory.fits()) {
            std::cerr << "OpenCL memory admission refused: " << memory.reason << '\n';
            return 2;
        }
        if (pgn_platform::exists(native.stopFile)) {
            if (!publishCheckpoint(native.stateFile, saved))
                return 5;
            std::cout << "[phase0-gpu] stopped positions=" << saved.positions
                      << " checkpoint=" << native.stateFile << '\n';
            return 0;
        }
        GpuScan scanner(runtime, *selected, bitmapWords(remaining, tail), sieveLocal, gpu, native.stopFile);
        return searchCheckpointed(scanner, remaining, tail, native, saved, threshold, emitThreshold);
    }
    GpuScan scanner(runtime, *selected, bitmapWords(range, plan), sieveLocal, gpu);
    auto &timing = scanner.times();
    timing.proof = scanRange(scanner, range, plan, threshold, result);
    if (time) {
        printCudaGaps(range, emitThreshold, result);
        printTime(timing, elapsedMs(started), range.length, result);
    } else {
        printResult(range, threshold, emitThreshold, result, sieveLocal);
    }
    return 0;
}

int guardedRun(int argc, char **argv) {
    try {
        return run(argc, argv);
    } catch (const std::invalid_argument &error) {
        std::cerr << "prime-gap-worker-opencl: " << error.what() << '\n';
        return 1;
    } catch (const std::exception &error) {
        std::cerr << "prime-gap-worker-opencl: " << error.what() << '\n';
        return 8;
    }
}

int ownerMain(int argc, char **argv) {
    std::string directory, nonce;
    std::vector<std::string> arguments;
    for (int i = 0; i < argc; ++i) {
        const std::string option = argv[i];
        if (i && (option == "--resident-directory" || option == "--resident-nonce")) {
            if (++i == argc)
                throw std::runtime_error("Missing resident option");
            (option == "--resident-directory" ? directory : nonce) = argv[i];
        } else {
            arguments.push_back(option);
        }
    }
    if (directory.empty()) {
        if (!nonce.empty())
            throw std::runtime_error("Resident nonce without directory");
        return guardedRun(argc, argv);
    }
    const auto folder = std::filesystem::u8path(directory);
    if (!scout_resident::valid_nonce(nonce) || !std::filesystem::is_directory(folder))
        throw std::runtime_error("Invalid resident owner directory/nonce");
    for (uint64_t sequence = 0;; ++sequence) {
        std::string stop;
        std::vector<char *> command;
        for (size_t i = 0; i < arguments.size(); ++i) {
            if (arguments[i] == "--stop-file" && i + 1 < arguments.size())
                stop = arguments[i + 1];
            command.push_back(arguments[i].data());
        }
        command.push_back(nullptr);
        const auto started = Clock::now();
        const int code = guardedRun(int(arguments.size()), command.data());
        const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - started);
        std::cout.flush();
        scout_resident::result(folder, sequence, nonce, code, uint64_t(elapsed.count()), 0);
        if (code)
            return code;
        const auto request = scout_resident::frame_path(folder, sequence + 1, ".args");
        for (;;) {
            if (std::filesystem::exists(folder / "shutdown") || pgn_platform::exists(stop))
                return 0;
            if (std::filesystem::exists(request))
                break;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        auto next = scout_resident::read_request(request);
        for (const auto &argument : next.args) {
            if (argument == "--resident-directory" || argument == "--resident-nonce" ||
                argument == "--self-test" || argument == "--fermat-diagnostic")
                throw std::runtime_error("Unsupported command in resident search owner");
        }
        nonce = std::move(next.nonce);
        arguments.resize(1);
        for (auto &argument : next.args)
            arguments.push_back(std::move(argument));
    }
}
} // namespace

#ifdef _WIN32
int main() {
#else
int main(int argc, char **argv) {
#endif
    std::cout << std::unitbuf;
    try {
#ifdef _WIN32
        int argc = 0;
        std::unique_ptr<wchar_t *, decltype(&LocalFree)> wide(
            CommandLineToArgvW(GetCommandLineW(), &argc), &LocalFree);
        if (!wide)
            throw std::runtime_error("Cannot read the Windows command line");
        std::vector<std::string> arguments;
        arguments.reserve(argc);
        for (int i = 0; i < argc; ++i) {
            const auto arg = wide.get()[i];
            const int bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, arg, -1,
                                                  nullptr, 0, nullptr, nullptr);
            if (!bytes)
                throw std::runtime_error("Invalid Unicode command line argument");
            auto &value = arguments.emplace_back(bytes, '\0');
            if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, arg, -1,
                                    value.data(), bytes, nullptr, nullptr))
                throw std::runtime_error("Cannot encode the command line as UTF-8");
            value.pop_back();
        }
        std::vector<char *> argv;
        for (auto &argument : arguments)
            argv.push_back(argument.data());
        argv.push_back(nullptr);
        return ownerMain(argc, argv.data());
#else
        return ownerMain(argc, argv);
#endif
    } catch (const std::exception &error) {
        std::cerr << "prime-gap-worker-opencl: " << error.what() << '\n';
        return 8;
    }
}
