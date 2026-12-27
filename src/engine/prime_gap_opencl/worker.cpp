#include "opencl_runtime.h"
#include "opencl_kernel_source.h"
#include "../../../tests/opencl_cpu_compat.h"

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
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {
using namespace pgn_opencl;
using Number = pgn_cpu::PgnNumber;
using Clock = std::chrono::steady_clock;

constexpr uint32_t sieveLimit = pgn_cpu::PGN_SIEVE_LIMIT;
constexpr uint32_t tileWords = pgn_cpu::PGN_TILE_WORDS;
constexpr uint32_t tileSpan = pgn_cpu::PGN_TILE_SPAN;
constexpr uint32_t lotSpan = 3500 * tileSpan;
constexpr uint32_t cpuLot = 2 * tileSpan;
constexpr uint64_t fixtureLimit = 1048576;
constexpr size_t lanes = 64;
constexpr double dispatchLimitMs = 100;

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

Range checkedRange(Number number, uint64_t length, bool cpu) {
    const auto lower = cpu ? pgn_cpu::pgn_number(0u, 0u, 1u)
                           : parseNumber("148000000000000000000");
    const auto upper = parseNumber("295000000000000000000");
    if (length == 0 || !pgn_cpu::pgn_at_least(number, lower) ||
        !pgn_cpu::pgn_at_least(upper, number) ||
        !pgn_cpu::pgn_at_least(upper, withOffset(number, length - 1)))
        throw std::runtime_error("Range is empty or outside the supported interval");
    return {number, length};
}

constexpr std::array<std::array<uint32_t, 4>, 5> patternPrimes{{
    {{11, 13, 17, 0}}, {{19, 23, 0, 0}}, {{29, 31, 0, 0}},
    {{37, 41, 0, 0}}, {{43, 47, 0, 0}}
}};

uint32_t ceilDiv(uint32_t n, uint32_t unit) {
    return n / unit + (n % unit != 0u);
}

uint32_t rounded(uint32_t n, uint32_t unit) {
    return ceilDiv(n, unit) * unit;
}

struct Tables {
    std::vector<uint32_t> primes, patterns;
    uint32_t medium = 0;

    Tables() {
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
            medium += p <= pgn_cpu::PGN_MEDIUM_LIMIT;
        }
        for (const auto &group : patternPrimes) {
            uint32_t period = 1u;
            for (const auto p : group) {
                if (p)
                    period *= p;
            }
            for (uint32_t cycle = 0; cycle < period; ++cycle) {
                std::array<uint32_t, 3> words{};
                for (uint32_t slot = 0; slot < 96u; ++slot) {
                    const uint32_t value = cycle * 420u + pgn_cpu::pgn_value(slot);
                    for (const auto p : group) {
                        if (p && value % p == 0u) {
                            words[slot / 32u] |= 1u << (slot % 32u);
                            break;
                        }
                    }
                }
                patterns.insert(patterns.end(), words.begin(), words.end());
            }
        }
        if (patterns.size() != pgn_cpu::PGN_PATTERN_WORDS)
            throw std::runtime_error("Presieve table geometry disagrees with the kernels");
    }

    uint32_t primeCount() const { return uint32_t(primes.size() / 3u); }
};

struct Batch {
    Number origin;
    uint64_t offset;
    uint32_t begin, end, span, sliceSpan;

    uint32_t count() const { return ceilDiv(end - begin, sliceSpan); }
    uint32_t links() const { return ceilDiv(count(), pgn_cpu::PGN_LINK_WIDTH); }
    uint32_t words() const { return span / 420u * 3u; }
};

using Gap = std::array<uint64_t, 2>;
using Stats = std::array<uint64_t, 4>;
struct Result {
    std::vector<uint32_t> sieve, primes;
    std::vector<Gap> gaps;
    Stats stats{};
    uint64_t localMarks = 0, globalMarks = 0, squares = 0, patternLoads = 0;
};

void addStats(Result &to, const Stats &from) {
    for (size_t i = 0; i < from.size(); ++i)
        to.stats[i] += from[i];
}

uint32_t gapCapacity(uint32_t span, uint32_t threshold) {
    // At most one joins the preceding batch; all interior intervals are disjoint.
    return span / threshold + 1u;
}

uint32_t gapStride(uint32_t slice, uint32_t threshold) {
    return (slice - 1u) / threshold + 1u;
}

bool cpuPrime(Number n) {
    return pgn_mr96::prime12(low64(n), n.word[2]) == 1;
}

class CpuScan {
    Tables tables;
    uint64_t tail = pgn_cpu::pgn_no_tail;
    uint32_t threshold;

public:
    explicit CpuScan(uint32_t gap) : threshold(gap) {}

    void scan(const Batch &b, Result &out) {
        using namespace pgn_cpu;
        std::vector<uint> bitmap(b.words());
        std::vector<PgnSlice> slices(b.count());
        std::vector<PgnLink> partials(b.links());
        const uint stride = gapStride(b.sliceSpan, threshold);
        std::vector<uint64_t> scratch(size_t(b.count()) * stride * 2u);
        const uint capacity = gapCapacity(b.span, threshold);
        std::vector<uint64_t> rows(size_t(capacity) * 2u);
        auto *gaps = rows.data();
        Stats stats{};
        std::array<uint, tileWords> tile{};
        local_size = lanes;
        pgn_local_marks = pgn_global_marks = pgn_squares = 0;
        for (group_id = 0; group_id * tileSpan < b.span; ++group_id)
            pgn_sieve(b.origin.word[0], b.origin.word[1], b.origin.word[2], b.span,
                      tables.primes.data(), tables.medium, tables.patterns.data(),
                      bitmap.data(), tile.data());
        const auto segments = ceilDiv(b.span, PGN_SEGMENT_SPAN);
        for (group_id = 0; group_id < segments; ++group_id)
            pgn_large(b.origin.word[0], b.origin.word[1], b.origin.word[2], b.span,
                      tables.primes.data(), tables.medium, tables.primeCount(), bitmap.data());
        for (global_id = 0; global_id < b.count(); ++global_id)
            pgn_walk(b.origin.word[0], b.origin.word[1], b.origin.word[2], b.begin, b.end, b.sliceSpan,
                     threshold, b.offset, 0u, b.count(), bitmap.data(), slices.data(),
                     stride, scratch.data());
        for (global_id = 0; global_id < b.links(); ++global_id)
            pgn_links(b.count(), threshold, b.offset, slices.data(), &tail, stride,
                      scratch.data(), partials.data());
        pgn_commit(b.count(), b.links(), b.offset, slices.data(), partials.data(), &tail, stats.data());
        if (stats[3] > capacity)
            throw std::runtime_error("CPU fixture output overflow");
        for (global_id = 0; global_id < b.links(); ++global_id)
            pgn_pack(b.count(), stride, slices.data(), partials.data(), scratch.data(),
                     capacity, stats.data(), gaps);
        for (uint32_t i = 0; i < stats[3]; ++i)
            out.gaps.push_back({gaps[2u * i], gaps[2u * i + 1u]});
        addStats(out, stats);
        out.localMarks += pgn_local_marks;
        out.globalMarks += pgn_global_marks;
        out.squares += pgn_squares;
        out.patternLoads += uint64_t(b.words()) * patternPrimes.size();

        // Expand the actual wheel and independently enumerate the fixture's survivors.
        auto slot = pgn_lower_slot(b.begin);
        for (uint value = b.begin; value < b.end; ++value) {
            const auto index = uint32_t(b.offset + value);
            const uint bit = 1u << (index % 32u);
            const bool represented = pgn_value(slot) == value;
            const bool marked = !represented || ((bitmap[slot / 32u] >> (slot % 32u)) & 1u);
            slot += represented;
            if (marked) {
                out.sieve[index / 32u] |= bit;
            } else {
                PgnWalkCounts diagnostic{};
                if (pgn_prime(withOffset(b.origin, value), &diagnostic))
                    out.primes[index / 32u] |= bit;
            }
        }
    }

};

struct Timing {
    double table = 0, local = 0, large = 0, walk = 0, links = 0, transfer = 0, proof = 0;
    double longest = 0, launchOverhead = 0;
    uint64_t sent = 0, received = 0, launches = 0;
};

double elapsedMs(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

class GpuScan {
    Tables tables;
    uint32_t threshold;
    size_t local;
    uint32_t capacity, stride;
    Queue queue;
    Program program;
    Kernel sieve, large, walk, links, commit, pack;
    Buffer primeTable, patternTable, bitmap, slices, partials, tail, scratch, rows, stats;
    Timing timing;
    uint32_t walkLimit;

    void launch(const Kernel &kernel, size_t global, size_t workGroup, double &total) {
        const auto start = Clock::now();
        const double ms = queue.dispatch(kernel, global, workGroup);
        total += ms;
        timing.longest = std::max(timing.longest, ms);
        timing.launchOverhead += std::max(0.0, elapsedMs(start) - ms);
        ++timing.launches;
        if (ms >= dispatchLimitMs)
            throw std::runtime_error("Kernel exceeded 100 ms (" + std::to_string(ms) + " ms)");
    }

    void upload(const Buffer &target, const void *data, size_t bytes) {
        const auto start = Clock::now();
        queue.write(target, data, bytes);
        timing.table += elapsedMs(start);
        timing.sent += bytes;
    }

    void download(const Buffer &source, void *data, size_t bytes) {
        const auto start = Clock::now();
        queue.read(source, data, bytes);
        timing.transfer += elapsedMs(start);
        timing.received += bytes;
    }

    static void setOrigin(Kernel &k, Number n) {
        for (unsigned i = 0; i < 3; ++i)
            k.scalar(i, n.word[i]);
    }

    size_t global(uint32_t work) const { return rounded(work, uint32_t(local)); }

public:
    GpuScan(const Runtime &runtime, const Device &device, uint32_t gap, uint32_t maxSpan)
        : threshold(gap), local(std::min(lanes, device.max_work_group_size)),
          capacity(gapCapacity(maxSpan, threshold)),
          stride(gapStride(pgn_cpu::PGN_SLICE_SPAN, threshold)), queue(runtime, device),
          program(queue.build(openclKernelSource)), sieve(program.kernel("pgn_sieve")),
          large(program.kernel("pgn_large")),
          walk(program.kernel("pgn_walk")), links(program.kernel("pgn_links")),
          commit(program.kernel("pgn_commit")), pack(program.kernel("pgn_pack")),
          primeTable(queue.buffer(tables.primes.size() * sizeof(uint32_t))),
          patternTable(queue.buffer(tables.patterns.size() * sizeof(uint32_t))),
          bitmap(queue.buffer(size_t(maxSpan / 420u) * 3u * sizeof(uint32_t))),
          slices(queue.buffer(size_t(ceilDiv(maxSpan, pgn_cpu::PGN_SLICE_SPAN)) *
                              sizeof(pgn_cpu::PgnSlice))),
          partials(queue.buffer(size_t(ceilDiv(maxSpan, pgn_cpu::PGN_SLICE_SPAN *
                                                                      pgn_cpu::PGN_LINK_WIDTH)) *
                                sizeof(pgn_cpu::PgnLink))),
          tail(queue.buffer(sizeof(uint64_t))),
          scratch(queue.buffer(size_t(ceilDiv(maxSpan, pgn_cpu::PGN_SLICE_SPAN)) * stride * sizeof(Gap))),
          rows(queue.buffer(size_t(capacity) * sizeof(Gap))), stats(queue.buffer(sizeof(Stats))),
          walkLimit(8192u * std::min(threshold, 960u) / 960u) {
        if (device.local_mem_bytes < 16u * 1024u || local == 0)
            throw std::runtime_error("OpenCL requires 16 KiB of local memory and a work group");
        upload(primeTable, tables.primes.data(), tables.primes.size() * sizeof(uint32_t));
        upload(patternTable, tables.patterns.data(), tables.patterns.size() * sizeof(uint32_t));
        const uint64_t empty = pgn_cpu::pgn_no_tail;
        upload(tail, &empty, sizeof(empty));
        sieve.buffer(4, primeTable);
        sieve.scalar(5, tables.medium);
        sieve.buffer(6, patternTable);
        sieve.buffer(7, bitmap);
        sieve.local(8, 16u * 1024u);
        large.buffer(4, primeTable);
        large.scalar(5, tables.medium);
        large.scalar(6, tables.primeCount());
        large.buffer(7, bitmap);
        walk.scalar(6, threshold);
        walk.buffer(10, bitmap);
        walk.buffer(11, slices);
        walk.scalar(12, stride);
        walk.buffer(13, scratch);
        links.scalar(1, threshold);
        links.buffer(3, slices);
        links.buffer(4, tail);
        links.scalar(5, stride);
        links.buffer(6, scratch);
        links.buffer(7, partials);
        commit.buffer(3, slices);
        commit.buffer(4, partials);
        commit.buffer(5, tail);
        commit.buffer(6, stats);
        pack.scalar(1, stride);
        pack.buffer(2, slices);
        pack.buffer(3, partials);
        pack.buffer(4, scratch);
        pack.scalar(5, capacity);
        pack.buffer(6, stats);
        pack.buffer(7, rows);
    }

    void scan(const Batch &b, Result &out) {
        setOrigin(sieve, b.origin);
        sieve.scalar(3, b.span);
        launch(sieve, ceilDiv(b.span, tileSpan) * local, local, timing.local);
        setOrigin(large, b.origin);
        large.scalar(3, b.span);
        const uint32_t segments = ceilDiv(b.span, pgn_cpu::PGN_SEGMENT_SPAN);
        launch(large, segments * local, local, timing.large);
        setOrigin(walk, b.origin);
        walk.scalar(3, b.begin);
        walk.scalar(4, b.end);
        walk.scalar(5, b.sliceSpan);
        walk.scalar(7, b.offset);
        for (uint32_t first = 0; first < b.count();) {
            const uint32_t step = std::min(walkLimit, b.count() - first);
            walk.scalar(8, first);
            walk.scalar(9, first + step);
            const double before = timing.walk;
            launch(walk, global(step), local, timing.walk);
            const double ms = timing.walk - before;
            if (ms > 45)
                walkLimit = std::max(1u, walkLimit / 2u);
            else if (ms < 18 && step == walkLimit && walkLimit < 32768u)
                walkLimit *= 2u;
            first += step;
        }
        links.scalar(0, b.count());
        links.scalar(2, b.offset);
        launch(links, global(b.links()), local, timing.links);
        commit.scalar(0, b.count());
        commit.scalar(1, b.links());
        commit.scalar(2, b.offset);
        launch(commit, 1, 1, timing.links);
        Stats batchStats{};
        download(stats, batchStats.data(), sizeof(batchStats));
        const auto n = batchStats[3];
        if (n > capacity)
            throw std::runtime_error("OpenCL result capacity exceeded");
        if (n) {
            pack.scalar(0, b.count());
            launch(pack, global(b.links()), local, timing.links);
            const size_t previous = out.gaps.size();
            out.gaps.resize(previous + n);
            download(rows, out.gaps.data() + previous, n * sizeof(Gap));
        }
        addStats(out, batchStats);
    }

    Timing &times() { return timing; }
};

template <typename Scanner>
void scanPiece(Scanner &scanner, const Range &range, uint32_t lot, uint32_t slice,
               uint32_t lead, Result &result) {
    for (uint64_t cursor = 0; cursor < range.length;) {
        const auto begin = uint32_t((cursor % 420u + lead) % 420u);
        const auto origin = pgn_cpu::pgn_sub(withOffset(range.start, cursor),
                                             pgn_cpu::pgn_number(begin, 0u, 0u));
        const auto count = uint32_t(std::min<uint64_t>(lot, range.length - cursor));
        const auto stop = begin + count;
        // The clipped prefix can have a negative offset modulo 2^64.
        scanner.scan({origin, cursor - begin, begin, stop, rounded(stop, 420u), slice}, result);
        cursor += count;
    }
}

void verifyGaps(const Range &range, const Result &result) {
    uint64_t previous = 0;
    for (const auto &g : result.gaps) {
        if (g[0] < previous || g[1] >= range.length || g[0] >= g[1] ||
            !cpuPrime(withOffset(range.start, g[0])) || !cpuPrime(withOffset(range.start, g[1])))
            throw std::runtime_error("Native CPU proof or ordered gap check failed");
        previous = g[1];
    }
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
                 const Result &result) {
    std::cout << "{\"schema\":\"PGN_OPENCL_V2\",\"start\":\"" << decimal(range.start)
              << "\",\"length\":" << range.length << ",\"positions\":" << range.length
              << ",\"threshold\":" << threshold << ",\"emit_threshold\":" << emit
              << ",\"sieve_limit\":" << sieveLimit << ",\"gap_count\":" << result.gaps.size()
              << ",\"base2_tests\":" << result.stats[0] << ",\"extra_base_tests\":" << result.stats[1]
              << ",\"jumps\":" << result.stats[2];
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

void printCudaGaps(const Range &range, uint32_t emit, const Result &result) {
    std::cout << std::fixed << std::setprecision(4);
    for (const auto &gap : result.gaps) {
        const uint64_t length = gap[1] - gap[0];
        if (length < emit)
            continue;
        const auto lower = withOffset(range.start, gap[0]);
        const auto upper = withOffset(range.start, gap[1]);
        const double magnitude = std::ldexp(double(lower.word[2]), 64) + double(low64(lower));
        std::cout << "[phase0-gpu] GAP merit=" << double(length) / std::log(magnitude)
                  << " gap=" << length << " lower=" << decimal(lower)
                  << " upper=" << decimal(upper)
                  << " verified=1 proof=EXACT_ENDPOINTS_MR_COMPOSITE record=off table=unknown\n";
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
    stage("Pattern and local sieve", time.local);
    stage("Large-prime sieve", time.large);
    stage("Prime walk", time.walk);
    stage("Stitch and counters", time.links);
    stage("Result download", time.transfer, time.received);
    stage("Native endpoint proof", time.proof);
    stage("Wall", wall, time.sent + time.received);
    std::cerr << "Dispatches " << time.launches << ", longest " << time.longest << " ms"
              << ", host dispatch and wait overhead " << time.launchOverhead << " ms\n"
              << "Base-2 tests " << result.stats[0] << ", extra bases " << result.stats[1]
              << ", jumps " << result.stats[2] << ", qualifying gaps " << result.gaps.size() << '\n';
}

void usage() {
    std::cout << "prime-gap-worker-opencl --list | --self-test | --range <start> <length>\n"
                 "  --device <index or exact name> --gap-min <n> --emit-min-gap <n> --time\n"
                 "  --self-test --range <start> <length> [--fixture-cut <integers>]\n";
}

int run(int argc, char **argv) {
    bool list = false, cpu = false, time = false;
    std::string_view deviceSelector = "0";
    uint32_t threshold = 960;
    uint32_t fixtureCut = 0;
    std::optional<uint32_t> emit;
    std::optional<Range> requested;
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
        } else if (arg == "--list") {
            list = true;
        } else if (arg == "--self-test") {
            cpu = true;
        } else if (arg == "--time") {
            time = true;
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
            throw std::runtime_error("Unknown option: " + std::string(arg));
        }
    }

    if (list) {
        if (cpu || requested)
            throw std::runtime_error("Use --list on its own");
        const Runtime runtime;
        const auto &devices = runtime.devices();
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
    if (fixtureCut && !cpu)
        throw std::runtime_error("Fixture cuts require --self-test");
    const auto started = Clock::now();
    const auto fixture = Range{parseNumber("150034613206400186773"), 4097};
    const auto input = requested.value_or(fixture);
    const auto range = checkedRange(input.start, input.length, cpu);
    const auto lead = pgn_cpu::pgn_root(range.start, 420u, uint32_t((uint64_t(1) << 32) / 420u));
    const auto emitThreshold = emit.value_or(threshold);
    Result result;
    if (cpu) {
        if (range.length > fixtureLimit)
            throw std::runtime_error("CPU fixtures are limited to 1048576 integers");
        const size_t words = (size_t(range.length) + 31u) / 32u;
        result.sieve.resize(words);
        result.primes.resize(words);
        CpuScan scanner(threshold);
        const uint32_t slice = fixtureCut ? std::max(1u, fixtureCut / 2u)
                                         : uint32_t(pgn_cpu::PGN_SLICE_SPAN);
        scanPiece(scanner, range, fixtureCut ? fixtureCut : cpuLot, slice, lead, result);
        verifyGaps(range, result);
        if (!requested && threshold == 960 && result.gaps != std::vector<Gap>{{1000u, 2220u}})
            throw std::runtime_error("CPU fixture missed the known gap");
        if (!requested)
            std::cout << "CPU self-test passed\n";
        else
            printResult(range, threshold, emitThreshold, result);
        if (time) {
            if (!requested)
                printCudaGaps(range, emitThreshold, result);
            std::cerr << "CPU fixture " << elapsedMs(started) << " ms, base-2 tests " << result.stats[0]
                      << ", extra bases " << result.stats[1] << ", Montgomery squares " << result.squares << '\n';
        }
        return 0;
    }

    const Runtime runtime;
    const auto &devices = runtime.devices();
    const Device *selected = nullptr;
    if (!deviceSelector.empty() && deviceSelector.find_first_not_of("0123456789") == std::string_view::npos) {
        const auto index = parseU64(deviceSelector);
        if (index < devices.size())
            selected = &devices[size_t(index)];
    } else {
        const auto found = std::find_if(devices.begin(), devices.end(), [deviceSelector](const Device &device) {
            return device.name == deviceSelector;
        });
        if (found != devices.end())
            selected = &*found;
    }
    if (!selected)
        throw std::runtime_error("Requested OpenCL GPU was not found");
    const uint32_t lot = uint32_t(std::min<uint64_t>(lotSpan, range.length));
    const uint32_t maxSpan = rounded(lot + 419u, 420u);
    GpuScan scanner(runtime, *selected, threshold, maxSpan);
    scanPiece(scanner, range, lot, pgn_cpu::PGN_SLICE_SPAN, lead, result);
    const auto proofStart = Clock::now();
    verifyGaps(range, result);
    auto &timing = scanner.times();
    timing.proof = elapsedMs(proofStart);
    if (time) {
        printCudaGaps(range, emitThreshold, result);
        printTime(timing, elapsedMs(started), range.length, result);
    } else {
        printResult(range, threshold, emitThreshold, result);
    }
    return 0;
}
} // namespace

int main(int argc, char **argv) {
    try {
        return run(argc, argv);
    } catch (const std::exception &error) {
        std::cerr << "prime-gap-worker-opencl: " << error.what() << '\n';
        return 1;
    }
}
