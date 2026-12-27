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
#include <cstdint>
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

constexpr uint32_t sieveLimit = 4093;
constexpr uint32_t tileWords = pgn_cpu::PGN_TILE_WORDS;
constexpr uint32_t gpuChunk = 32 * tileWords * 16;
constexpr uint32_t cpuChunk = 256;
constexpr uint64_t fixtureLimit = 1048576;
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

Range checkedRange(std::string_view start, uint64_t length) {
    const auto number = parseNumber(start);
    const auto lower = parseNumber("148000000000000000000");
    const auto upper = parseNumber("295000000000000000000");
    if (length == 0 || !pgn_cpu::pgn_at_least(number, lower) ||
        !pgn_cpu::pgn_at_least(upper, number) ||
        !pgn_cpu::pgn_at_least(upper, withOffset(number, length - 1)))
        throw std::runtime_error("Range must be nonempty and within the supported 68-bit interval");
    return {number, length};
}

std::vector<uint32_t> sievePrimes() {
    std::vector<uint32_t> primes;
    std::array<bool, sieveLimit + 1> composite{};
    for (uint32_t p = 2; p <= sieveLimit; ++p) {
        if (composite[p])
            continue;
        primes.push_back(p);
        for (uint32_t multiple = p * p; multiple <= sieveLimit; multiple += p)
            composite[multiple] = true;
    }
    return primes;
}

struct Words {
    std::vector<uint32_t> sieve;
    std::vector<uint32_t> primes;
};

uint32_t wordCount(uint32_t count) {
    return (count + 31) / 32;
}

class CpuScan {
    const std::vector<uint32_t> smallPrimes = sievePrimes();
    uint32_t chunk;

public:
    explicit CpuScan(uint32_t chunkSize = cpuChunk) : chunk(chunkSize) {}
    uint32_t chunkSize() const { return chunk; }

    Words scan(Number n, uint32_t count, bool) const {
        Words words{std::vector<uint32_t>(wordCount(count)), std::vector<uint32_t>(wordCount(count))};
        std::array<uint32_t, tileWords> tile;
        tile.fill(UINT32_MAX);
        pgn_cpu::local_size = 32;
        for (pgn_cpu::group_id = 0; pgn_cpu::group_id * tileWords < words.sieve.size();
             ++pgn_cpu::group_id)
            pgn_cpu::pgn_sieve(n.word[0], n.word[1], n.word[2], count, smallPrimes.data(),
                               uint32_t(smallPrimes.size()), words.sieve.data(), tile.data());
        for (pgn_cpu::global_id = 0; pgn_cpu::global_id < words.primes.size(); ++pgn_cpu::global_id)
            pgn_cpu::pgn_walk(n.word[0], n.word[1], n.word[2], count, 0,
                              words.sieve.data(), words.primes.data());
        return words;
    }
};

class GpuScan {
    const std::vector<uint32_t> smallPrimes = sievePrimes();
    uint32_t chunk;
    size_t local;
    Queue queue;
    Program program;
    Kernel sieve;
    Kernel walk;
    Buffer primeTable;
    Buffer sieveWords;
    Buffer primeWords;
    size_t walkGroups = 1;

    static uint32_t capacity(const Device &device, size_t tableBytes) {
        if (device.local_mem_bytes < tileWords * sizeof(uint32_t) || device.max_work_group_size == 0)
            throw std::runtime_error("Device cannot hold an OpenCL sieve work group");
        if (device.max_alloc_bytes < tableBytes || device.global_mem_bytes < tableBytes)
            throw std::runtime_error("Device cannot hold the small-prime table");
        const auto bytes = std::min(device.max_alloc_bytes, (device.global_mem_bytes - tableBytes) / 2);
        const auto words = std::min<uint64_t>(bytes / sizeof(uint32_t), wordCount(gpuChunk));
        if (words == 0)
            throw std::runtime_error("Device cannot hold the bitmaps");
        return uint32_t(words * 32);
    }

    double launch(const Kernel &kernel, size_t groups, double &total) {
        const double ms = queue.dispatch(kernel, groups * local, local);
        total += ms;
        maxMs = std::max(maxMs, ms);
        if (ms >= dispatchLimitMs)
            throw std::runtime_error("Kernel exceeded the 100 ms dispatch budget");
        return ms;
    }

    static void rangeArgs(Kernel &kernel, Number n, uint32_t count) {
        for (unsigned i = 0; i < 3; ++i)
            kernel.scalar(i, n.word[i]);
        kernel.scalar(3, count);
    }

public:
    double sieveMs = 0, walkMs = 0, maxMs = 0;

    GpuScan(const Runtime &runtime, const Device &device)
        : chunk(capacity(device, smallPrimes.size() * sizeof(uint32_t))),
          local(std::min<size_t>(32, device.max_work_group_size)),
          queue(runtime, device), program(queue.build(openclKernelSource)),
          sieve(program.kernel("pgn_sieve")), walk(program.kernel("pgn_walk")),
          primeTable(queue.buffer(smallPrimes.size() * sizeof(uint32_t))),
          sieveWords(queue.buffer(wordCount(chunk) * sizeof(uint32_t))),
          primeWords(queue.buffer(wordCount(chunk) * sizeof(uint32_t))) {
        queue.write(primeTable, smallPrimes.data(), smallPrimes.size() * sizeof(uint32_t));
        sieve.buffer(4, primeTable);
        sieve.scalar(5, uint32_t(smallPrimes.size()));
        sieve.buffer(6, sieveWords);
        sieve.local(7, tileWords * sizeof(uint32_t));
        walk.buffer(5, sieveWords);
        walk.buffer(6, primeWords);
    }

    uint32_t chunkSize() const { return chunk; }

    Words scan(Number n, uint32_t count, bool keepBitmap) {
        const uint32_t words = wordCount(count);
        rangeArgs(sieve, n, count);
        launch(sieve, (words + tileWords - 1) / tileWords, sieveMs);
        rangeArgs(walk, n, count);
        for (size_t first = 0; first < words;) {
            const size_t groups = std::min(walkGroups, (words - first + local - 1) / local);
            walk.scalar(4, uint32_t(first));
            const double ms = launch(walk, groups, walkMs);
            first += groups * local;
            if (ms < 15 && groups == walkGroups && walkGroups < 32)
                walkGroups *= 2;
            if (ms > 40)
                walkGroups = std::max<size_t>(1, walkGroups / 2);
        }
        Words result{{}, std::vector<uint32_t>(words)};
        queue.read(primeWords, result.primes.data(), words * sizeof(uint32_t));
        if (keepBitmap) {
            result.sieve.resize(words);
            queue.read(sieveWords, result.sieve.data(), words * sizeof(uint32_t));
        }
        return result;
    }
};

using Gap = std::array<uint64_t, 2>;
struct Result {
    Words words;
    std::vector<Gap> gaps;
    uint64_t countedGaps = 0;
};

bool cpuPrime(Number n) {
    return pgn_mr96::prime12(low64(n), n.word[2]) == 1;
}

template <typename Scanner>
Result scan(Scanner &scanner, const Range &range, uint32_t threshold, uint32_t emit,
            bool keepBitmap, bool verifyEveryBit) {
    Result result;
    std::optional<uint64_t> previous;
    for (uint64_t offset = 0; offset < range.length;) {
        const auto count = uint32_t(std::min<uint64_t>(scanner.chunkSize(), range.length - offset));
        const Number start = withOffset(range.start, offset);
        const auto words = scanner.scan(start, count, keepBitmap);
        if (keepBitmap) {
            result.words.sieve.insert(result.words.sieve.end(), words.sieve.begin(), words.sieve.end());
            result.words.primes.insert(result.words.primes.end(), words.primes.begin(), words.primes.end());
        }
        for (uint32_t word = 0; word < words.primes.size(); ++word) {
            const uint32_t bits = words.primes[word];
            if (!bits && !verifyEveryBit)
                continue;
            for (uint32_t bit = 0; bit < 32 && word * 32 + bit < count; ++bit) {
                const uint32_t within = word * 32 + bit;
                const bool prime = ((bits >> bit) & 1u) != 0;
                if (verifyEveryBit && prime != cpuPrime(withOffset(start, within)))
                    throw std::runtime_error("CPU fixture disagrees with the existing primality proof");
                if (!prime)
                    continue;
                const uint64_t position = offset + within;
                if (previous && position - *previous >= threshold) {
                    if (!cpuPrime(withOffset(range.start, *previous)) ||
                        !cpuPrime(withOffset(range.start, position)))
                        throw std::runtime_error("CPU proof rejected a gap endpoint");
                    ++result.countedGaps;
                    if (position - *previous >= emit)
                        result.gaps.push_back({*previous, position});
                }
                previous = position;
            }
        }
        offset += count;
    }
    return result;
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

void printResult(const Range &range, uint32_t threshold, uint32_t emit, const Result &result) {
    std::cout << "{\"schema\":\"PGN_OPENCL_PROTOTYPE_V1\",\"start\":\"" << decimal(range.start)
              << "\",\"length\":" << range.length << ",\"positions\":" << range.length
              << ",\"threshold\":" << threshold << ",\"emit_threshold\":" << emit
              << ",\"sieve_limit\":" << sieveLimit << ",\"gap_count\":" << result.countedGaps;
    if (!result.words.primes.empty()) {
        std::cout << ",\"bitmap\":";
        printWords(result.words.primes);
        std::cout << ",\"sieve\":";
        printWords(result.words.sieve);
    }
    std::cout << ",\"gaps\":[";
    bool first = true;
    for (const auto &gap : result.gaps) {
        if (!first)
            std::cout << ',';
        first = false;
        std::cout << "[\"" << decimal(withOffset(range.start, gap[0])) << "\",\""
                  << decimal(withOffset(range.start, gap[1])) << "\"]";
    }
    std::cout << "]}\n";
}

void printTime(Clock::time_point start, uint64_t count) {
    const double seconds = std::chrono::duration<double>(Clock::now() - start).count();
    std::cerr << "Wall time " << seconds << " s, " << double(count) / seconds << " integers/s\n";
}

void usage() {
    std::cout << "prime-gap-worker-opencl --list | --self-test | --range <start> <length>\n"
                 "  --device <index> --gap-min <n> --emit-min-gap <n> --bitmap --time\n"
                 "  Combine --self-test with --range for a CPU fixture with both bitmaps.\n";
}

int run(int argc, char **argv) {
    bool list = false, cpu = false, time = false, bitmap = false;
    uint64_t deviceIndex = 0;
    uint32_t threshold = 960;
    std::optional<uint32_t> emit;
    std::optional<Range> range;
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
        } else if (arg == "--bitmap") {
            bitmap = true;
        } else if (arg == "--device") {
            deviceIndex = parseU64(next());
        } else if (arg == "--range") {
            const auto start = next();
            range = checkedRange(start, parseU64(next()));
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
        if (cpu || range)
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
    if (!range && !cpu) {
        usage();
        return 1;
    }
    const auto started = Clock::now();
    if (cpu && !range) {
        CpuScan scanner(2 * tileWords * 32);
        CpuScan narrowScanner;
        const auto fixture = checkedRange("150034613206400186773", 4097);
        const auto result = scan(scanner, fixture, 960, 960, true, true);
        const auto narrow = scan(narrowScanner, fixture, 960, 960, true, false);
        if (result.gaps != std::vector<Gap>{{1000, 2220}} || result.gaps != narrow.gaps ||
            result.words.sieve != narrow.words.sieve || result.words.primes != narrow.words.primes)
            throw std::runtime_error("CPU fixture disagrees with the known gap or changes with the chunk size");
        std::cout << "CPU self-test passed\n";
        if (time)
            printTime(started, fixture.length);
        return 0;
    }
    if ((bitmap || cpu) && range->length > fixtureLimit)
        throw std::runtime_error("Bitmap fixtures are limited to 1048576 integers");
    const uint32_t emitThreshold = emit.value_or(threshold);
    if (cpu) {
        CpuScan scanner;
        const auto result = scan(scanner, *range, threshold, emitThreshold, true, true);
        if (time)
            printTime(started, range->length);
        printResult(*range, threshold, emitThreshold, result);
        return 0;
    }

    const Runtime runtime;
    if (deviceIndex >= runtime.devices().size())
        throw std::runtime_error("Requested OpenCL GPU was not found");
    GpuScan scanner(runtime, runtime.devices()[size_t(deviceIndex)]);
    const auto result = scan(scanner, *range, threshold, emitThreshold, bitmap, false);
    if (time) {
        printTime(started, range->length);
        std::cerr << "Sieve " << scanner.sieveMs << " ms, walk " << scanner.walkMs
                  << " ms, longest kernel " << scanner.maxMs << " ms\n";
    }
    printResult(*range, threshold, emitThreshold, result);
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
