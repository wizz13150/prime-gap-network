// Benchmark tab · the CPU runner against a fake controller that follows the protocol measured on ALEX on
// 9 Dec 2026 (inventory, probe, configure, status, result, pause, ack_result, close). No hardware.
#include "mining/benchmark_cpu_runner.h"

#include <QCoreApplication>
#include <QEventLoop>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTimer>

#include <iostream>
#include <optional>

#define REQUIRE(x) do { if (!(x)) { std::cerr << "FAIL line " << __LINE__ << ": " << #x << '\n'; return 1; } } while (0)

using namespace pgn::mining::bench;

namespace {

// The controller's side: answers each command on the next event-loop turn, like a real pipe.
class FakeController final : public CpuLineTransport {
public:
    QStringList actions;          // every action received, in order
    QVector<QStringList> counts;  // what each probe returns, in probe order (warm-up first)
    QVector<int> pollsBefore;     // status polls before result_ready, per probe
    QVector<qint64> positions;    // completed positions per probe (default: the slice width)
    QString refuse;               // an action to refuse with an error
    bool failOnStart = false, started = false, stopped = false;
    qint64* clock = nullptr;      // advanced by 1 s per status poll while a probe runs

    void start() override
    {
        started = true;
        if (failOnStart) QTimer::singleShot(0, [this] { if (onFailure) onFailure("fixture: cannot start"); });
    }
    void stop() override { stopped = true; }
    void send(const QByteArray& line) override
    {
        const auto c = QJsonDocument::fromJson(line).object();
        const auto action = c.value("action").toString();
        actions.append(action);
        QJsonObject reply{{"id", c.value("id")}, {"ok", true}};
        QJsonObject status{{"error", QJsonValue()}, {"result_ready", false}};
        if (action == refuse) {
            reply.insert("ok", false);
            reply.insert("error", QJsonObject{{"code", "REFUSED"}, {"message", "fixture refusal"}});
        } else if (action == "inventory") {
            // Two cores with two threads each: mining takes 0 and 2 first, then the siblings 1 and 3.
            reply.insert("inventory", QJsonObject{{"cpu_name", "Fixture CPU 8000"}, {"maximum_workers", 3},
                                                  {"available_cpus", QJsonArray{0, 1, 2, 3}},
                                                  {"topology", QJsonArray{QJsonObject{{"cpus", QJsonArray{0, 1}}},
                                                                          QJsonObject{{"cpus", QJsonArray{2, 3}}}}}});
            if (!leftover.isEmpty()) status.insert("request_sha256", leftover);
        } else if (action == "probe") {
            const auto r = c.value("request").toObject();
            lastWidth = *sliceWidth(r.value("start").toString(), r.value("end").toString());
            ++probe;
            polls = 0;
            status.insert("request_sha256", QString(64, QChar('a' + probe % 6)));
            digest = status.value("request_sha256").toString();
        } else if (action == "configure") {
            configured = c;
        } else if (action == "status") {
            const int needed = probe - 1 < pollsBefore.size() ? pollsBefore[probe - 1] : 1;
            ++polls;
            if (clock) *clock += 1000000000;
            status.insert("result_ready", polls >= needed);
        } else if (action == "result") {
            QJsonArray list;
            for (const auto& n : probe - 1 < counts.size() ? counts[probe - 1] : QStringList{"1"}) list.append(n);
            const auto done = probe - 1 < positions.size() ? positions[probe - 1] : lastWidth;
            reply.insert("result", QJsonObject{{"state", "PROBE_COMPLETE"}, {"counts", list},
                                               {"completed_positions", QString::number(done)}});
        } else if (action == "pause" && !leftover.isEmpty()) {
            status.insert("request_sha256", leftover);
            status.insert("result_ready", leftoverReady);
        } else if (action == "evidence") {
            evidenceAsked = true;
            reply.insert("evidence", QJsonObject{{"best", evidenceBest}, {"candidate_tests", evidenceTests},
                                                 {"request_sha256", digest}});
        } else if (action == "ack_result" || action == "discard") {
            if (!leftover.isEmpty() && c.value("request_sha256").toString() == leftover &&
                (action == "ack_result") == leftoverReady) {
                leftover.clear();
            } else if (c.value("request_sha256").toString() != digest) {
                reply.insert("ok", false);
                reply.insert("error", QJsonObject{{"message", "fixture: digest mismatch"}});
            }
        }
        reply.insert("status", status);
        const auto out = QJsonDocument(reply).toJson(QJsonDocument::Compact);
        QTimer::singleShot(0, [this, out] { if (onLine) onLine(out); });
    }
    QJsonObject configured;
    QJsonArray evidenceBest{QJsonObject{{"lower_prime", "150039108779091726841"}, {"gap", 1246}}};
    QString evidenceTests = "777";
    bool evidenceAsked = false;
    QString leftover;             // a probe left on disk by an earlier run
    bool leftoverReady = false;

private:
    int probe = 0, polls = 0;
    qint64 lastWidth = 0;
    QString digest;
};

CpuPlan plan(int passes = 5)
{
    CpuPlan p;
    p.passes = passes;
    // Two slices of 4 billion positions above 2^67, around real gaps of the network (WIZZ, 9 Dec).
    p.slices = {CpuSlice{"150039108777091726841", "150039108781091726841", {"1"}},
                CpuSlice{"150039124622756713079", "150039124626756713079", {"1"}}};
    return p;
}

std::optional<CpuRunOutcome> run(BenchmarkCpuRunner& runner, const CpuPlan& p, std::function<void()> during = {})
{
    std::optional<CpuRunOutcome> outcome;
    QEventLoop loop;
    runner.onFinished = [&](const CpuRunOutcome& o) { outcome = o; loop.quit(); };
    QTimer::singleShot(30000, &loop, &QEventLoop::quit);
    runner.start(p);
    if (during) QTimer::singleShot(0, during);
    if (!outcome) loop.exec();
    return outcome;
}

}  // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);

    // 1. A full run: warm-up then 5 passes, every answer right; rate = positions / (polls x 1 s).
    {
        qint64 clock = 0;
        auto fake = std::make_unique<FakeController>();
        auto* f = fake.get();
        f->clock = &clock;
        f->pollsBefore = {2, 4, 4, 4, 4, 4};
        BenchmarkCpuRunner runner(std::move(fake));
        runner.nowNs = [&] { return clock; };
        QVector<CpuPassReport> reports;
        QStringList phases;
        runner.onPass = [&](const CpuPassReport& r) { reports.append(r); };
        runner.onPhase = [&](const QString& s) { phases.append(s); };
        const auto o = run(runner, plan());
        REQUIRE(o && o->error.isEmpty() && !o->cancelled && !o->wrongAnswer);
        REQUIRE(o->threads == 3 && o->cpuName == "Fixture CPU 8000");
        REQUIRE(o->passes.size() == 5);                     // the warm-up is not a pass
        REQUIRE(reports.size() == 6 && reports[0].index == 0 && reports[5].index == 5);
        for (const auto& p : o->passes) REQUIRE(std::abs(p.rate - 1e9) < 1);  // 4e9 positions in 4 s
        REQUIRE(std::abs(reports[0].rate - 2e9) < 1);       // the warm-up: 4e9 in 2 s
        REQUIRE(f->configured.value("threads").toInt() == 3);
        REQUIRE(f->configured.value("affinity").toArray() == (QJsonArray{0, 2, 1}));  // one per core, then a sibling
        REQUIRE(f->actions.first() == "inventory" && f->actions.last() == "close");
        REQUIRE(f->actions.count("probe") == 6 && f->actions.count("ack_result") == 6 && f->actions.count("pause") == 6);
        REQUIRE(f->stopped);
        REQUIRE(phases.contains("Warming up the processor") && phases.contains("Pass 5 of 5"));
        const auto trial = measure(o->passes);
        REQUIRE(trial.valid && std::abs(trial.rate - 1e9) < 1);
    }

    // 2. A wrong answer on pass 3: no score, the engine is stopped, the outcome says why.
    {
        auto fake = std::make_unique<FakeController>();
        auto* f = fake.get();
        f->counts = {{"1"}, {"1"}, {"1"}, {"0"}};
        BenchmarkCpuRunner runner(std::move(fake));
        const auto o = run(runner, plan());
        REQUIRE(o && o->wrongAnswer && o->error.contains("Wrong answer"));
        REQUIRE(o->passes.size() == 2 && f->stopped && f->actions.count("probe") == 4);
    }

    // 3. Fewer positions than the slice: also a wrong answer.
    {
        auto fake = std::make_unique<FakeController>();
        fake->positions = {4000000000LL, 3999999999LL};  // a real width above 2^63: the check must still run
        BenchmarkCpuRunner runner(std::move(fake));
        const auto o = run(runner, plan());
        REQUIRE(o && o->wrongAnswer);
    }

    // 4. The controller refuses a command: its message reaches the outcome.
    {
        auto fake = std::make_unique<FakeController>();
        fake->refuse = "configure";
        BenchmarkCpuRunner runner(std::move(fake));
        const auto o = run(runner, plan());
        REQUIRE(o && !o->wrongAnswer && o->error.contains("fixture refusal"));
    }

    // 5. The engine cannot start: one outcome, with the reason.
    {
        auto fake = std::make_unique<FakeController>();
        fake->failOnStart = true;
        BenchmarkCpuRunner runner(std::move(fake));
        int finished = 0;
        std::optional<CpuRunOutcome> o;
        QEventLoop loop;
        runner.onFinished = [&](const CpuRunOutcome& x) { ++finished; o = x; loop.quit(); };
        QTimer::singleShot(5000, &loop, &QEventLoop::quit);
        runner.start(plan());
        loop.exec();
        QCoreApplication::processEvents();
        REQUIRE(finished == 1 && o && o->error.contains("cannot start") && !runner.running());
    }

    // 6. Cancel while a pass runs: paused at a boundary, the probe dropped, closed, reported as cancelled.
    {
        auto fake = std::make_unique<FakeController>();
        auto* f = fake.get();
        f->pollsBefore = {1000};
        BenchmarkCpuRunner runner(std::move(fake));
        BenchmarkCpuRunner* r = &runner;
        const auto o = run(runner, plan(), [r] { QTimer::singleShot(300, [r] { r->cancel(); }); });
        REQUIRE(o && o->cancelled && o->passes.empty());
        const int pause = f->actions.indexOf("pause");
        REQUIRE(pause > 0 && f->actions.indexOf("discard") > pause && f->actions.last() == "close");
    }

    // 7. Passes that disagree: up to two more passes, then the trial is reported as it is.
    {
        qint64 clock = 0;
        auto fake = std::make_unique<FakeController>();
        auto* f = fake.get();
        f->clock = &clock;
        f->pollsBefore = {2, 2, 3, 4, 5, 6, 7, 8};  // rates 2, 1.33, 1, 0.8, 0.67... billion/s: spread far above 3 %
        BenchmarkCpuRunner runner(std::move(fake));
        runner.nowNs = [&] { return clock; };
        const auto o = run(runner, plan());
        REQUIRE(o && o->error.isEmpty());
        REQUIRE(o->passes.size() == 5 + MaxExtraPasses);
        REQUIRE(!measure(o->passes).valid);
    }

    // 8. A plan without slices never starts the engine.
    {
        auto fake = std::make_unique<FakeController>();
        auto* f = fake.get();
        BenchmarkCpuRunner runner(std::move(fake));
        CpuPlan empty;
        std::optional<CpuRunOutcome> o;
        runner.onFinished = [&](const CpuRunOutcome& x) { o = x; };
        runner.start(empty);
        REQUIRE(o && !o->error.isEmpty() && !f->started);
    }

    // 9. A probe left by an earlier run is dropped first, then the bench runs; the same runner runs twice.
    // The fixed clock keeps the passes equal: on the real clock a pass lasts microseconds here, the rates
    // diverge and the runner rightly adds passes, which is case 7's subject, not this one's.
    {
        qint64 clock = 0;
        auto fake = std::make_unique<FakeController>();
        auto* f = fake.get();
        f->clock = &clock;
        f->leftover = QString(64, QChar('f'));
        BenchmarkCpuRunner runner(std::move(fake));
        runner.nowNs = [&] { return clock; };
        auto o = run(runner, plan(3));
        REQUIRE(o && o->error.isEmpty() && o->recovered && o->passes.size() == 3);
        REQUIRE(f->actions.indexOf("discard") > 0 && f->actions.indexOf("discard") < f->actions.indexOf("probe"));
        f->actions.clear();
        o = run(runner, plan(3));
        REQUIRE(o && o->error.isEmpty() && !o->recovered && o->passes.size() == 3 && f->actions.first() == "inventory");
    }

    // 10. Slices outside the controller's domain or too wide are refused before the engine starts.
    {
        REQUIRE(!sliceWidth("1000000000000", "1004000000000"));                     // below 2^67
        REQUIRE(!sliceWidth("150039108777091726841", "150039108807091726841"));    // 30 billion positions
        REQUIRE(!sliceWidth("150039108781091726841", "150039108777091726841"));    // reversed
        REQUIRE(!sliceWidth("0150039108777091726841", "150039108781091726841"));   // not canonical
        REQUIRE(sliceWidth("150039108777091726841", "150039108781091726841") == 4000000000LL);
        auto fake = std::make_unique<FakeController>();
        auto* f = fake.get();
        BenchmarkCpuRunner runner(std::move(fake));
        CpuPlan bad = plan();
        bad.slices[1].end = "150039124656756713079";
        std::optional<CpuRunOutcome> o;
        runner.onFinished = [&](const CpuRunOutcome& x) { o = x; };
        runner.start(bad);
        REQUIRE(o && o->error.contains("invalid") && !f->started);
    }

    // 11. Cancel right after the probe is accepted: the probe is dropped, never left behind.
    {
        auto fake = std::make_unique<FakeController>();
        auto* f = fake.get();
        BenchmarkCpuRunner runner(std::move(fake));
        BenchmarkCpuRunner* r = &runner;
        runner.onPhase = [r](const QString& s) { if (s == "Warming up the processor") QTimer::singleShot(0, [r] { r->cancel(); }); };
        const auto o = run(runner, plan());
        REQUIRE(o && o->cancelled && f->actions.contains("discard") && f->actions.last() == "close");
        REQUIRE(f->actions.count("probe") == 1);
    }

    // 13. Slices that carry their gaps: "evidence" is asked after each pass and must agree.
    {
        auto strong = [] {
            auto p = plan();
            for (auto& s : p.slices) {
                s.gaps = {"150039108779091726841:1246"};
            }
            return p;
        };
        {
            auto fake = std::make_unique<FakeController>();
            auto* f = fake.get();
            BenchmarkCpuRunner runner(std::move(fake));
            qint64 clock = 0;
            f->clock = &clock;
            runner.nowNs = [&] { return clock; };
            const auto o = run(runner, strong());
            REQUIRE(o && o->error.isEmpty() && o->passes.size() == 5 && f->evidenceAsked);
            REQUIRE(f->actions.count("evidence") == 6);   // warm-up and five passes
            REQUIRE(f->actions.indexOf("evidence") > f->actions.indexOf("result") &&
                    f->actions.indexOf("evidence") < f->actions.indexOf("pause"));
        }
        {   // another gap than the table's: no score
            auto fake = std::make_unique<FakeController>();
            fake->evidenceBest = QJsonArray{QJsonObject{{"lower_prime", "150039108779091726843"}, {"gap", 1246}}};
            BenchmarkCpuRunner runner(std::move(fake));
            const auto o = run(runner, strong());
            REQUIRE(o && o->wrongAnswer && o->passes.empty());
        }
        {   // a second gap the table does not have: no score
            auto fake = std::make_unique<FakeController>();
            fake->evidenceBest.append(QJsonObject{{"lower_prime", "150039108779091727001"}, {"gap", 1100}});
            BenchmarkCpuRunner runner(std::move(fake));
            const auto o = run(runner, strong());
            REQUIRE(o && o->wrongAnswer);
        }
        {   // another number of primality tests: not an answer, the score stands
            auto fake = std::make_unique<FakeController>();
            fake->evidenceTests = "778";
            BenchmarkCpuRunner runner(std::move(fake));
            const auto o = run(runner, strong());
            REQUIRE(o && o->error.isEmpty() && !o->wrongAnswer);
        }
        {   // slices without them (case 1's plan): evidence is never asked
            auto fake = std::make_unique<FakeController>();
            auto* f = fake.get();
            BenchmarkCpuRunner runner(std::move(fake));
            const auto o = run(runner, plan(3));
            REQUIRE(o && !f->evidenceAsked);
        }
    }

#ifndef Q_OS_WIN
    // 12. The real process transport, with a shell script as the controller: it reads its input until closed, then
    // takes 1 s to drain. (a) A start() while the previous controller is still draining is refused at once, with a
    // reason. (b) A second run started right after the first one ended is never killed by the first run's timer.
    {
        QTemporaryDir dir;
        REQUIRE(dir.isValid());
        const auto script = dir.filePath("controller.sh");
        QFile file(script);
        REQUIRE(file.open(QIODevice::WriteOnly));
        file.write("#!/bin/sh\ncat > /dev/null\nsleep 1\n");
        file.close();
        file.setPermissions(file.permissions() | QFileDevice::ExeOwner);
        ProcessCpuLineTransport transport(script, dir.filePath("bench-cpu"));
        transport.killAfterMs = 300;
        QStringList failures;
        transport.onFailure = [&](const QString& s) { failures.append(s); };
        auto wait = [](int ms) { QEventLoop l; QTimer::singleShot(ms, &l, &QEventLoop::quit); l.exec(); };
        transport.start();
        wait(200);
        REQUIRE(transport.running() && failures.isEmpty());
        transport.stop();   // close(drain): the script now sleeps 1 s, the kill is armed for 300 ms
        transport.start();  // (a) still draining
        wait(50);
        REQUIRE(failures.size() == 1 && failures[0].contains("still stopping"));
        failures.clear();
        for (int i = 0; i < 40 && transport.running(); ++i) wait(50);
        REQUIRE(!transport.running());
        transport.stop();   // a stop after the exit arms the kill again, as a finished run does
        transport.start();  // (b) the new controller must outlive the old timer
        wait(700);
        REQUIRE(transport.running() && failures.isEmpty());
        transport.stop();
        for (int i = 0; i < 60 && transport.running(); ++i) wait(50);
        REQUIRE(failures.isEmpty());
    }
    {
        ProcessCpuLineTransport transport("/bin/true", "/tmp/PGN/CPU-Controller/0");
        QStringList failures;
        transport.onFailure = [&](const QString& s) { failures.append(s); };
        transport.start();
        QEventLoop l; QTimer::singleShot(50, &l, &QEventLoop::quit); l.exec();
        REQUIRE(failures.size() == 1 && failures[0].contains("workspace of its own"));
    }
#endif

    std::cout << "benchmark-cpu-runner: all checks passed\n";
    return 0;
}
