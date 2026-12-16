#pragma once
// Benchmark tab · the CPU runner (study of 9 Dec 2026, section 2.3; plan step 4, CPU side).
// It runs the shipped CPU controller (EngineRuntime/cpu/horizon-cpu-controller) on the workload's fixed slices,
// with the same native worker as mining, through the controller's bounded "probe" command, never through the
// mining bridge (which refuses probes on purpose). Every slice contains real prime gaps found by the network: a
// pass whose counts or positions differ from the workload's answers stops the bench with no score.
// Protocol (shared_service/service.py of Beta 75, measured on ALEX on 9 Dec 2026):
//   inventory -> [leftover probe: pause -> ack_result | discard] ->
//   [probe -> configure(enabled) -> status until result_ready -> result -> [evidence] -> pause -> ack_result]*
//   -> close(drain).
// Same configuration as mining (rule "bench like the application"): one thread per core first, then the siblings,
// and the same --piece-positions as Horizon's CPU mining.
// The caller's job: stop CPU mining first, and give a workspace of its own (never .../cpu-controller/N, the mining
// one: ack and discard there would touch mining work). The runner refuses a workspace under "cpu-controller".
// Not done here, yet: the share of the CPU used by other applications during a pass (Pass::otherCpu stays 0).

#include "mining/benchmark_score.h"

#include <QDir>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QObject>
#include <QProcess>
#include <QRegularExpression>
#include <QSet>
#include <QStringList>
#include <QTimer>
#include <QVector>

#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace pgn::mining::bench {

inline constexpr char CpuProbeSchema[] = "PGN_CPU_SHARED68_PROBE_REQUEST_V1";
inline constexpr char CpuPiecePositions[] = "100000000";  // as Horizon's CPU mining (main.cpp, control.arguments)
inline constexpr qint64 CpuProbeMaximum = 20000000000LL;   // the controller's bound for one probe

// Exact width of [start, end) for canonical decimals in the controller's domain 2^67 <= start < end <= 2^68.
// Pure, so the check of every pass never depends on a 64-bit conversion (the bounds are above 2^63).
inline std::optional<qint64> sliceWidth(const QString& start, const QString& end)
{
    static const QRegularExpression canonical(QStringLiteral("^[1-9][0-9]{0,20}$"));
    if (!canonical.match(start).hasMatch() || !canonical.match(end).hasMatch()) return {};
    using U128 = unsigned __int128;
    auto parse = [](const QString& s) {
        U128 v = 0;
        for (const auto c : s) v = v * 10 + unsigned(c.unicode() - '0');
        return v;
    };
    const auto a = parse(start), b = parse(end);
    const U128 low = U128(1) << 67, high = U128(1) << 68;
    if (a < low || b > high || b <= a) return {};
    const auto width = b - a;
    if (width > U128(CpuProbeMaximum)) return {};
    return qint64(width);
}

struct CpuSlice {
    QString start, end;   // canonical decimals, 2^67 <= start < end <= 2^68, at most 20 billion positions
    QStringList counts;   // the workload's answer for this slice, as the controller reports it
    // The stronger answer, through the controller's "evidence": the retained gaps ("lower_prime:gap", in the
    // controller's order). Empty: not checked (fixtures without them). The number of primality tests is not an
    // answer: it differs between machines for the same gaps.
    QStringList gaps;
};

struct CpuPlan {
    QVector<CpuSlice> slices;
    int passes = 5;       // planned passes; up to MaxExtraPasses more if the spread is too wide
    bool warmup = true;   // one pass first, discarded
    int threads = 0;      // 0: every worker the controller offers (it keeps its own reserve)
};

// One line in, one line out: the controller's stdin/stdout. Replaced by a fake in the tests.
class CpuLineTransport {
public:
    virtual ~CpuLineTransport() = default;
    virtual void start() = 0;                      // also re-arms a transport that was stopped
    virtual void send(const QByteArray& line) = 0;
    virtual void stop() = 0;                       // after close(drain): let it exit, never kill first
    std::function<void(const QByteArray&)> onLine;
    std::function<void(const QString&)> onFailure; // the process failed to start or died
};

class ProcessCpuLineTransport final : public CpuLineTransport {
public:
    int killAfterMs = 30000;   // grace after close(drain) before the controller is killed; shorter in the tests

    ProcessCpuLineTransport(QString program, QString workspace) : program_(std::move(program)), workspace_(std::move(workspace))
    {
        // One timer, owned: a new start() cancels the previous run's kill, which would otherwise hit the new process.
        kill_.setSingleShot(true);
        QObject::connect(&kill_, &QTimer::timeout, &process_, [this] {
            if (process_.state() != QProcess::NotRunning) process_.kill();
        });
        QObject::connect(&process_, &QProcess::readyReadStandardOutput, &process_, [this] {
            while (process_.canReadLine()) {
                const auto line = process_.readLine(65536).trimmed();
                if (!line.isEmpty() && onLine) onLine(line);
            }
        });
        QObject::connect(&process_, &QProcess::readyReadStandardError, &process_, [this] {
            const auto text = QString::fromUtf8(process_.readAllStandardError()).trimmed();
            if (!text.isEmpty()) lastError_ = text.section('\n', -1).left(200);
        });
        QObject::connect(&process_, &QProcess::errorOccurred, &process_, [this](QProcess::ProcessError) {
            if (!stopping_ && onFailure) onFailure(QStringLiteral("The CPU engine could not run: ") + process_.errorString());
        });
        QObject::connect(&process_, &QProcess::finished, &process_, [this](int code, QProcess::ExitStatus) {
            if (stopping_ || !onFailure) return;
            onFailure(lastError_.isEmpty() ? QStringLiteral("The CPU engine stopped (code %1)").arg(code)
                                           : QStringLiteral("The CPU engine stopped: ") + lastError_);
        });
    }
    ~ProcessCpuLineTransport() override
    {
        stopping_ = true;
        if (process_.state() != QProcess::NotRunning) {
            process_.closeWriteChannel();
            if (!process_.waitForFinished(1000)) process_.kill();
        }
    }
    void start() override
    {
        if (process_.state() != QProcess::NotRunning) {   // the previous run's controller is still draining
            QTimer::singleShot(0, &process_, [this] {
                if (onFailure) onFailure(QStringLiteral("The previous benchmark is still stopping: try again in a few seconds"));
            });
            return;
        }
        kill_.stop();
        lastError_.clear();
        stopping_ = false;
        if (workspace_.isEmpty() ||
            QDir::fromNativeSeparators(workspace_).contains(QStringLiteral("/cpu-controller"), Qt::CaseInsensitive)) {
            QTimer::singleShot(0, &process_, [this] {
                if (onFailure) onFailure(QStringLiteral("The benchmark needs a CPU workspace of its own, not the mining one"));
            });
            return;
        }
        process_.setProcessChannelMode(QProcess::SeparateChannels);
        process_.start(program_, {QStringLiteral("--workspace"), workspace_,
                                  QStringLiteral("--piece-positions"), QString::fromLatin1(CpuPiecePositions)});
    }
    void send(const QByteArray& line) override { process_.write(line + '\n'); }
    void stop() override
    {
        stopping_ = true;
        process_.closeWriteChannel();
        // A refused restart calls stop() again. Keep the original drain deadline.
        if (!kill_.isActive()) kill_.start(killAfterMs);
    }
    bool running() const { return process_.state() != QProcess::NotRunning; }

private:
    QString program_, workspace_, lastError_;
    QProcess process_;
    QTimer kill_;
    bool stopping_ = false;
};

struct CpuPassReport {
    int index = 0;        // 0 = warm-up, then 1..n
    double seconds = 0, rate = 0;
    qint64 positions = 0;
};

struct CpuRunOutcome {
    std::vector<Pass> passes;   // the measured passes, in order (warm-up excluded)
    int threads = 0;
    QString cpuName, error;     // error empty: success
    bool cancelled = false, wrongAnswer = false, recovered = false;  // recovered: a leftover probe was dropped first
};

// The controller's own order, as Horizon's mining asks it (cpu_controller_client.cpp affinityFor):
// the first thread of every core, then the siblings. Empty if the inventory cannot give n processors.
inline QJsonArray miningAffinity(const QJsonObject& inventory, int n)
{
    QJsonArray result;
    if (n < 1) return result;
    QSet<int> available, seen;
    for (const auto& v : inventory.value("available_cpus").toArray()) available.insert(v.toInt(-1));
    const auto groups = inventory.value("topology").toArray();
    for (int pass = 0; pass < 2; ++pass)
        for (const auto& group : groups) {
            const auto cpus = group.toObject().value("cpus").toArray();
            for (int i = 0; i < cpus.size(); ++i) {
                const int cpu = cpus[i].toInt(-1);
                if ((pass == 0) != (i == 0) || !available.contains(cpu) || seen.contains(cpu)) continue;
                seen.insert(cpu);
                result.append(cpu);
                if (result.size() == n) return result;
            }
        }
    return {};
}

class BenchmarkCpuRunner final : public QObject {
public:
    BenchmarkCpuRunner(std::unique_ptr<CpuLineTransport> transport, QObject* parent = nullptr)
        : QObject(parent), transport_(std::move(transport))
    {
        poll_.setInterval(50);
        poll_.setSingleShot(true);
        connect(&poll_, &QTimer::timeout, this, [this] { command("status"); });
        deadline_.setSingleShot(true);
        connect(&deadline_, &QTimer::timeout, this, [this] { finish(QStringLiteral("The CPU engine did not answer in time")); });
        transport_->onLine = [this](const QByteArray& line) { receive(line); };
        transport_->onFailure = [this](const QString& error) { finish(error); };
    }

    std::function<void(const QString&)> onPhase;            // a sentence for the screen
    std::function<void(const CpuPassReport&)> onPass;
    std::function<void(const CpuRunOutcome&)> onFinished;   // exactly once per start()
    std::function<qint64()> nowNs;                          // tests: a fixed clock; default: a monotonic one

    bool running() const { return running_; }

    // May be called again after onFinished: every run starts a fresh controller process.
    void start(const CpuPlan& plan)
    {
        if (running_) return;
        plan_ = plan;
        outcome_ = {};
        widths_.clear();
        step_ = Step::Inventory;
        next_ = plan_.warmup ? 0 : 1;
        extra_ = 0;
        generation_ = 0;
        digest_.clear();
        cancelling_ = false;
        QString problem;
        if (plan_.slices.isEmpty() || plan_.passes < MinPassesPlanned)
            problem = QStringLiteral("The benchmark workload has no CPU slices");
        for (const auto& s : plan_.slices) {
            const auto width = sliceWidth(s.start, s.end);
            if (!width || s.counts.isEmpty()) { problem = QStringLiteral("The benchmark workload has an invalid CPU slice"); break; }
            widths_.append(*width);
        }
        if (!problem.isEmpty()) {
            outcome_.error = problem;
            if (onFinished) onFinished(outcome_);
            return;
        }
        running_ = true;
        phase(QStringLiteral("Starting the CPU engine"));
        transport_->start();
        command("inventory");
    }

    // Stops at the next boundary, gives the processor back, leaves no probe behind, reports a cancelled run.
    void cancel()
    {
        if (!running_ || cancelling_) return;
        cancelling_ = true;
        phase(QStringLiteral("Stopping the CPU engine"));
        if (step_ == Step::Running) {   // a status poll is pending or about to be sent: pause right now
            poll_.stop();
            if (awaited_ == 0) pauseForCancel();
        }
        // Every other step checks cancelling_ when its reply arrives.
    }

private:
    static constexpr int MinPassesPlanned = 3;
    enum class Step { Inventory, Recover, RecoverDrop, Probe, Configure, Running, Result, Evidence, Pause, Ack, Cancelling, Closing, Done };

    void phase(const QString& text) { if (onPhase) onPhase(text); }
    qint64 now()
    {
        if (nowNs) return nowNs();
        if (!clock_.isValid()) clock_.start();
        return clock_.nsecsElapsed();
    }

    void command(const char* action, QJsonObject fields = {})
    {
        fields.insert(QStringLiteral("id"), ++sequence_);
        fields.insert(QStringLiteral("action"), QString::fromLatin1(action));
        awaited_ = sequence_;
        deadline_.start(step_ == Step::Running || step_ == Step::Configure ? 180000 : 60000);
        transport_->send(QJsonDocument(fields).toJson(QJsonDocument::Compact));
    }

    int sliceIndex() const { return next_ == 0 ? 0 : (next_ - 1) % int(plan_.slices.size()); }

    void probe()
    {
        step_ = Step::Probe;
        phase(next_ == 0 ? QStringLiteral("Warming up the processor")
                         : QStringLiteral("Pass %1 of %2").arg(next_).arg(plannedPasses()));
        const auto& s = plan_.slices[sliceIndex()];
        command("probe", {{"request", QJsonObject{{"schema", QString::fromLatin1(CpuProbeSchema)},
                                                  {"start", s.start}, {"end", s.end}}}});
    }

    int plannedPasses() const { return plan_.passes + extra_; }

    void pauseForCancel()
    {
        step_ = Step::Cancelling;
        command("pause", {{"generation", ++generation_}});
    }

    // Leftover or cancelled probe, workers paused: hand back its result or drop it, as the controller requires.
    void dropProbe(const QJsonObject& status, Step after)
    {
        step_ = after;
        if (status.value("result_ready").toBool()) command("ack_result", {{"request_sha256", digest_}});
        else command("discard", {{"request_sha256", digest_}});
    }

    void receive(const QByteArray& line)
    {
        if (!running_) return;
        const auto value = QJsonDocument::fromJson(line).object();
        if (awaited_ == 0 || value.value("id").toInteger(-1) != awaited_) return;   // events and late replies
        awaited_ = 0;
        deadline_.stop();
        if (value.value("ok").toBool() != true) {
            finish(QStringLiteral("The CPU engine refused the benchmark: ") +
                   value.value("error").toObject().value("message").toString().left(200));
            return;
        }
        const auto status = value.value("status").toObject();
        switch (step_) {
        case Step::Inventory: {
            const auto inventory = value.value("inventory").toObject();
            const int maximum = inventory.value("maximum_workers").toInt();
            threads_ = plan_.threads > 0 ? std::min(plan_.threads, maximum) : maximum;
            affinity_ = miningAffinity(inventory, threads_);
            if (threads_ < 1 || affinity_.size() != threads_) {
                finish(QStringLiteral("The CPU engine offers no processor for the benchmark"));
                return;
            }
            outcome_.threads = threads_;
            outcome_.cpuName = inventory.value("cpu_name").toString().left(64);
            digest_ = status.value("request_sha256").toString();
            if (!digest_.isEmpty()) {   // a probe left by an earlier run (closed app, timeout): drop it first
                outcome_.recovered = true;
                phase(QStringLiteral("Clearing an unfinished benchmark"));
                step_ = Step::Recover;
                command("pause", {{"generation", ++generation_}});
                return;
            }
            if (cancelling_) { close(); return; }
            probe();
            return;
        }
        case Step::Recover:
            dropProbe(status, Step::RecoverDrop);
            return;
        case Step::RecoverDrop:
            digest_.clear();
            if (cancelling_) { close(); return; }
            probe();
            return;
        case Step::Probe:
            digest_ = status.value("request_sha256").toString();
            if (cancelling_) { pauseForCancel(); return; }
            step_ = Step::Configure;
            started_ = now();
            command("configure", {{"enabled", true}, {"threads", threads_}, {"affinity", affinity_}, {"generation", ++generation_}});
            return;
        case Step::Configure:
            if (cancelling_) { pauseForCancel(); return; }
            step_ = Step::Running;
            command("status");
            return;
        case Step::Running:
            if (!status.value("error").isNull() && !status.value("error").toString().isEmpty()) {
                finish(QStringLiteral("The CPU engine failed during the pass: ") + status.value("error").toString().left(200));
                return;
            }
            if (cancelling_) { pauseForCancel(); return; }
            if (status.value("result_ready").toBool()) {
                seconds_ = (now() - started_) / 1e9;
                step_ = Step::Result;
                command("result");
            } else {
                deadline_.start(180000);
                poll_.start();
            }
            return;
        case Step::Result: {
            const auto result = value.value("result").toObject();
            QStringList counts;
            for (const auto& c : result.value("counts").toArray()) counts.append(c.toString());
            const qint64 positions = result.value("completed_positions").toString().toLongLong();
            const auto digest = result.value("request_sha256").toString();
            if (result.value("state").toString() != QLatin1String("PROBE_COMPLETE") ||
                counts != plan_.slices[sliceIndex()].counts || positions != widths_[sliceIndex()] ||
                (!digest.isEmpty() && digest != digest_)) {
                outcome_.wrongAnswer = true;
                finish(QStringLiteral("Wrong answer on a known slice: this engine or processor does not compute correctly, "
                                      "so there is no score"));
                return;
            }
            positions_ = positions;
            const auto& slice = plan_.slices[sliceIndex()];
            if (!slice.gaps.isEmpty()) {   // the gaps themselves, after the timed part
                step_ = Step::Evidence;
                command("evidence");
                return;
            }
            passChecked();
            return;
        }
        case Step::Evidence: {
            const auto evidence = value.value("evidence").toObject();
            const auto& slice = plan_.slices[sliceIndex()];
            QStringList gaps;
            for (const auto& g : evidence.value("best").toArray()) {
                const auto o = g.toObject();
                gaps.append(o.value("lower_prime").toString() + ':' + QString::number(o.value("gap").toInteger()));
            }
            if (gaps != slice.gaps || evidence.value("request_sha256").toString() != digest_) {
                outcome_.wrongAnswer = true;
                finish(QStringLiteral("Wrong answer on a known slice: this engine or processor does not compute correctly, "
                                      "so there is no score"));
                return;
            }
            passChecked();
            return;
        }
        case Step::Pause:
            step_ = Step::Ack;
            command("ack_result", {{"request_sha256", digest_}});
            return;
        case Step::Ack:
            digest_.clear();
            if (cancelling_) { close(); return; }
            if (next_ >= plannedPasses() && extra_ < MaxExtraPasses && needsAnotherPass(outcome_.passes, plan_.passes)) ++extra_;
            if (next_ >= plannedPasses()) { close(); return; }
            ++next_;
            probe();
            return;
        case Step::Cancelling:
            dropProbe(status, Step::Ack);
            return;
        case Step::Closing:
            step_ = Step::Done;
            transport_->stop();
            done();
            return;
        case Step::Done:
            return;
        }
    }

    // A pass whose answers are all right: report it, then give the probe back.
    void passChecked()
    {
        CpuPassReport report;
        report.index = next_;
        report.seconds = seconds_;
        report.positions = positions_;
        report.rate = seconds_ > 0 ? double(positions_) / seconds_ : 0;
        if (next_ > 0) outcome_.passes.push_back(Pass{report.rate, 0});
        if (onPass) onPass(report);
        step_ = Step::Pause;
        command("pause", {{"generation", ++generation_}});
    }

    void close()
    {
        step_ = Step::Closing;
        command("close", {{"drain", true}});
    }

    void done()
    {
        running_ = false;
        poll_.stop();
        deadline_.stop();
        awaited_ = 0;
        outcome_.cancelled = cancelling_;
        cancelling_ = false;
        if (outcome_.cancelled && outcome_.error.isEmpty()) outcome_.error = QStringLiteral("Benchmark cancelled");
        phase(outcome_.error.isEmpty() ? QStringLiteral("CPU benchmark finished") : outcome_.error);
        if (onFinished) onFinished(outcome_);
    }

    void finish(const QString& error)
    {
        if (!running_) return;
        if (step_ == Step::Closing && outcome_.error.isEmpty() && !cancelling_) {
            // The process ended while closing after a complete run: the passes stand.
            step_ = Step::Done;
            transport_->stop();
            done();
            return;
        }
        outcome_.error = error;
        step_ = Step::Done;
        transport_->stop();
        done();
    }

    std::unique_ptr<CpuLineTransport> transport_;
    CpuPlan plan_;
    CpuRunOutcome outcome_;
    QVector<qint64> widths_;
    QTimer poll_, deadline_;
    QElapsedTimer clock_;
    QJsonArray affinity_;
    QString digest_;
    Step step_ = Step::Inventory;
    qint64 sequence_ = 0, awaited_ = 0, generation_ = 0, started_ = 0;
    int next_ = 0, extra_ = 0, threads_ = 0;
    double seconds_ = 0;
    qint64 positions_ = 0;   // of the pass being checked
    bool running_ = false, cancelling_ = false;
};

}  // namespace pgn::mining::bench
