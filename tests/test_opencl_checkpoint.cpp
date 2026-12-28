#define main opencl_checkpoint_worker_entry
#include "../src/engine/prime_gap_opencl/worker.cpp"
#undef main

#include <iterator>

namespace {

void require(bool condition, const char *reason) {
    if (!condition)
        throw std::runtime_error(reason);
}

class FixtureScan {
    CpuScan scanCpu{localSieveLimit, 32};
    std::string stopAfterScan;

public:
    explicit FixtureScan(std::string stop = {}) : stopAfterScan(std::move(stop)) {}

    std::vector<Gap> scan(const Batch &batch, pgn_cpu::PgnWalk geometry, uint64_t length,
                          Result &result, const Batch *next) {
        const auto words = size_t((length + 31) / 32);
        result.sieve.resize(words);
        result.primes.resize(words);
        auto gaps = scanCpu.scan(batch, geometry, length, result, next);
        if (!stopAfterScan.empty()) {
            std::ofstream stop(std::filesystem::u8path(stopAfterScan), std::ios::binary);
            stop.close();
            require(bool(stop), "Cannot write the fixture stop file");
        }
        return gaps;
    }
};

class CapturedOutput {
    std::ostringstream stream;
    std::streambuf *original = std::cout.rdbuf(stream.rdbuf());

public:
    ~CapturedOutput() { std::cout.rdbuf(original); }
    std::string text() const { return stream.str(); }
};

std::string readBytes(const std::filesystem::path &path) {
    std::ifstream input(path, std::ios::binary);
    require(bool(input), "Cannot open a fixture output");
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

std::string finalCounters(const std::string &output) {
    const auto row = output.rfind("[pgn-counters] ");
    require(row != std::string::npos, "Missing counters row");
    const auto first = output.find("positions=", row);
    const auto last = output.find(" emitted_gaps=", row);
    require(first != std::string::npos && last > first && last != std::string::npos,
            "Incomplete counters row");
    return output.substr(first, last - first);
}

void checkCheckpoint(const std::filesystem::path &directory) {
    constexpr uint32_t threshold = 30;
    constexpr uint32_t cut = 2040;
    constexpr uint32_t profile = 8;
    const Range range{parseNumber("150034613206400186773"), 4097};
    const auto plan = makePlan(range, true, cut, 0, profile);
    require(plan.blocks > 1, "Fixture needs multiple descriptors");

    NativeJob continuous;
    continuous.logFile = (directory / "uninterrupted.log").u8string();
    NativeJob split;
    split.logFile = (directory / "resumed.log").u8string();
    const auto stop = directory / "fixture.stop";
    const auto state = directory / "fixture.state";
    split.stopFile = stop.u8string();
    split.stateFile = state.u8string();

    const auto starting = readCheckpoint(range, threshold, split.stateFile);
    FixtureScan fullScan;
    std::string fullOutput;
    {
        CapturedOutput capture;
        require(searchCheckpointed(fullScan, range, plan, continuous, starting, threshold, threshold) == 0,
                "Uninterrupted search failed");
        fullOutput = capture.text();
    }
    require(fullOutput.find("--- end ---") != std::string::npos, "Uninterrupted search did not finish");

    FixtureScan stopScan(split.stopFile);
    {
        CapturedOutput capture;
        require(searchCheckpointed(stopScan, range, plan, split, starting, threshold, threshold) == 0,
                "Stopped search failed");
        require(capture.text().find("stopped positions=") != std::string::npos, "No stop marker");
    }
    const auto saved = readCheckpoint(range, threshold, split.stateFile);
    require(saved.positions == cut - plan.remainder && saved.batches == 1,
            "Checkpoint did not commit exactly the first descriptor");
    Result firstDescriptor;
    scanDescriptor(fullScan, range, plan, threshold, 0, firstDescriptor, false);
    require(saved.tests == firstDescriptor.tests && saved.tests > 0 &&
                saved.gaps == firstDescriptor.gaps.size() && saved.gaps > 0,
            "Checkpoint counters differ from the committed descriptor");
    const auto stoppedLog = readBytes(split.logFile);
    require(stoppedLog.find("gap=1220 lower=150034613206400187773 upper=150034613206400188993 ") !=
                std::string::npos, "The first descriptor lost the known gap across its right boundary");

    const auto savedBytes = readBytes(state);
    bool rejected = false;
    try {
        readCheckpoint(range, threshold + 2, split.stateFile);
    } catch (const std::invalid_argument &) {
        rejected = true;
    }
    require(rejected && readBytes(state) == savedBytes, "Mismatched threshold was not refused intact");

    require(std::filesystem::remove(stop), "Cannot remove the fixture stop file");
    const Range tail{withOffset(range.start, saved.positions), range.length - saved.positions};
    const auto tailPlan = makePlan(tail, true, cut, 0, profile);
    FixtureScan resumeScan;
    std::string resumedOutput;
    {
        CapturedOutput capture;
        require(searchCheckpointed(resumeScan, tail, tailPlan, split, saved, threshold, threshold) == 0,
                "Resumed search failed");
        resumedOutput = capture.text();
    }
    require(resumedOutput.find("--- end ---") != std::string::npos, "Resumed search did not finish");
    require(finalCounters(resumedOutput) == finalCounters(fullOutput), "Final cumulative counters changed");
    const auto resumedLog = readBytes(split.logFile);
    require(resumedLog.size() > stoppedLog.size() && resumedLog == readBytes(continuous.logFile),
            "Stop and resume changed the ordered gap rows");
    require(!std::filesystem::exists(state), "Finished checkpoint still exists as active state");

    std::filesystem::path archived;
    for (const auto &entry : std::filesystem::directory_iterator(directory)) {
        if (entry.path().filename().u8string().rfind("fixture.state.completed-", 0) == 0) {
            require(archived.empty(), "More than one checkpoint archive");
            archived = entry.path();
        }
    }
    require(!archived.empty(), "Finished checkpoint was not archived");
    for (const auto &file : {archived, std::filesystem::u8path(continuous.logFile),
                             std::filesystem::u8path(split.logFile)})
        require(std::filesystem::remove(file), "Cannot remove fixture output");
}

} // namespace

int main(int argc, char **argv) {
    try {
        require(argc == 2, "Usage: test_opencl_checkpoint <build directory>");
        const auto directory = std::filesystem::u8path(argv[1]) / "opencl_checkpoint_fixture";
        require(std::filesystem::create_directory(directory), "Fixture directory already exists");
        checkCheckpoint(directory);
        require(std::filesystem::remove(directory), "Cannot remove the empty fixture directory");
        std::cout << "Stop, checkpoint identity, resumed counters, ordered gaps and archival passed.\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
