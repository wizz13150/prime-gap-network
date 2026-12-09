#pragma once
// Benchmark tab · the CPU runner (study of 9 Dec 2026, section 2.3; plan step 4, CPU side).
// It runs the shipped CPU controller (EngineRuntime/cpu/horizon-cpu-controller) on the workload's fixed slices,
// with the same native worker as mining, through the controller's bounded "probe" command, never through the
// mining bridge (which refuses probes on purpose). Every slice contains real prime gaps found by the network: a
// pass whose counts differ from the workload's answers stops the bench with no score.
// Protocol, measured on ALEX on 9 Dec 2026 (i5-1335U, 9 workers, 16 billion positions in 4 to 9 s):
//   inventory -> [probe -> configure(enabled) -> status until result_ready -> result -> pause -> ack_result]*
//   -> close(drain). The pass time runs from "configure" to the first status that says result_ready.
// Own workspace, separate from the mining one; mining must be stopped before (the caller's job).
// Not done here, yet: the share of the CPU used by other applications during a pass (Pass::otherCpu stays 0).

#include "mining/benchmark_score.h"

#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QObject>
#include <QProcess>
#include <QStringList>
#include <QTimer>
#include <QVector>

#include <functional>
#include <memory>
#include <vector>

namespace pgn::mining::bench {

inline constexpr char CpuProbeSchema[] = "PGN_CPU_SHARED68_PROBE_REQUEST_V1";

struct CpuSlice {
    QString start, end;   // canonical decimals, 2^67 <= start < end <= 2^68, at most 20 billion positions
    QStringList counts;   // the workload's answer for this slice, as the controller reports it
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
    virtual void start() = 0;
    virtual void send(const QByteArray& line) = 0;
    virtual void stop() = 0;                       // after close(drain): let it exit, never kill first
    std::function<void(const QByteArray&)> onLine;
    std::function<void(const QString&)> onFailure; // the process failed to start or died
};

class ProcessCpuLineTransport final : public CpuLineTransport {
public:
    ProcessCpuLineTransport(QString program, QString workspace) : program_(std::move(program)), workspace_(std::move(workspace))
    {
        QObject::connect(&process_, &QProcess::readyReadStandardOutput, &process_, [this] {
            while (process_.canReadLine()) {
                const auto line = process_.readLine(65536).trimmed();
                if (!line.isEmpty() && onLine) onLine(line);
            }
        });
        QObject::connect(&process_, &QProcess::errorOccurred, &process_, [this](QProcess::ProcessError) {
            if (!stopping_ && onFailure) onFailure(QStringLiteral("The CPU engine could not run: ") + process_.errorString());
        });
        QObject::connect(&process_, &QProcess::finished, &process_, [this](int code, QProcess::ExitStatus) {
            if (!stopping_ && onFailure) onFailure(QStringLiteral("The CPU engine stopped (code %1)").arg(code));
        });
    }
    ~ProcessCpuLineTransport() override
    {
        stopping_ = true;
        if (process_.state() != QProcess::NotRunning) {
            process_.closeWriteChannel();
            if (!process_.waitForFinished(5000)) process_.kill();
        }
    }
    void start() override
    {
        process_.setProcessChannelMode(QProcess::SeparateChannels);
        process_.start(program_, {QStringLiteral("--workspace"), workspace_});
    }
    void send(const QByteArray& line) override { process_.write(line + '\n'); }
    void stop() override
    {
        stopping_ = true;
        process_.closeWriteChannel();
        QTimer::singleShot(30000, &process_, [p = &process_] { if (p->state() != QProcess::NotRunning) p->kill(); });
    }

private:
    QString program_, workspace_;
    QProcess process_;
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
    bool cancelled = false, wrongAnswer = false;
};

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

    void start(const CpuPlan& plan)
    {
        if (running_) return;
        plan_ = plan;
        outcome_ = {};
        next_ = plan_.warmup ? 0 : 1;
        if (plan_.slices.isEmpty() || plan_.passes < MinPassesPlanned) {
            outcome_.error = QStringLiteral("The benchmark workload has no CPU slices");
            if (onFinished) onFinished(outcome_);
            return;
        }
        running_ = true;
        phase(QStringLiteral("Starting the CPU engine"));
        transport_->start();
        command("inventory");
    }

    // Stops at the next boundary, gives the processor back, reports a cancelled run.
    void cancel()
    {
        if (!running_ || cancelling_) return;
        cancelling_ = true;
        phase(QStringLiteral("Stopping the CPU engine"));
        if (step_ == Step::Running || step_ == Step::Result) {
            poll_.stop();
            command("pause", {{"generation", ++generation_}});
            step_ = Step::Cancelling;
        } else if (step_ != Step::Cancelling) {
            close();
        }
    }

private:
    static constexpr int MinPassesPlanned = 3;
    enum class Step { Inventory, Probe, Configure, Running, Result, Pause, Ack, Cancelling, Closing, Done };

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

    const CpuSlice& slice() const
    {
        const int i = next_ == 0 ? 0 : (next_ - 1) % int(plan_.slices.size());
        return plan_.slices[i];
    }

    void probe()
    {
        step_ = Step::Probe;
        phase(next_ == 0 ? QStringLiteral("Warming up the processor")
                         : QStringLiteral("Pass %1 of %2").arg(next_).arg(plannedPasses()));
        command("probe", {{"request", QJsonObject{{"schema", QString::fromLatin1(CpuProbeSchema)},
                                                  {"start", slice().start}, {"end", slice().end}}}});
    }

    int plannedPasses() const { return plan_.passes + extra_; }

    void receive(const QByteArray& line)
    {
        if (!running_) return;
        const auto value = QJsonDocument::fromJson(line).object();
        if (value.value("id").toInteger(-1) != awaited_) return;   // events and late replies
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
            const auto cpus = inventory.value("available_cpus").toArray();
            const int maximum = inventory.value("maximum_workers").toInt();
            threads_ = plan_.threads > 0 ? std::min(plan_.threads, maximum) : maximum;
            if (threads_ < 1 || cpus.size() < threads_) {
                finish(QStringLiteral("The CPU engine offers no processor for the benchmark"));
                return;
            }
            affinity_ = {};
            for (int i = 0; i < threads_; ++i) affinity_.append(cpus[i]);
            outcome_.threads = threads_;
            outcome_.cpuName = inventory.value("cpu_name").toString().left(64);
            probe();
            return;
        }
        case Step::Probe:
            digest_ = status.value("request_sha256").toString();
            step_ = Step::Configure;
            started_ = now();
            command("configure", {{"enabled", true}, {"threads", threads_}, {"affinity", affinity_}, {"generation", ++generation_}});
            return;
        case Step::Configure:
            step_ = Step::Running;
            command("status");
            return;
        case Step::Running:
            if (!status.value("error").isNull() && !status.value("error").toString().isEmpty()) {
                finish(QStringLiteral("The CPU engine failed during the pass: ") + status.value("error").toString().left(200));
                return;
            }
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
            const qint64 expected = slice().end.toLongLong() - slice().start.toLongLong();
            if (result.value("state").toString() != QLatin1String("PROBE_COMPLETE") || counts != slice().counts ||
                (expected > 0 && positions != expected)) {
                outcome_.wrongAnswer = true;
                finish(QStringLiteral("Wrong answer on a known slice: this engine or processor does not compute correctly, "
                                      "so there is no score"));
                return;
            }
            CpuPassReport report;
            report.index = next_;
            report.seconds = seconds_;
            report.positions = positions;
            report.rate = seconds_ > 0 ? double(positions) / seconds_ : 0;
            if (next_ > 0) outcome_.passes.push_back(Pass{report.rate, 0});
            if (onPass) onPass(report);
            step_ = Step::Pause;
            command("pause", {{"generation", ++generation_}});
            return;
        }
        case Step::Pause:
            step_ = Step::Ack;
            command("ack_result", {{"request_sha256", digest_}});
            return;
        case Step::Ack:
            if (cancelling_) { close(); return; }
            if (next_ >= plannedPasses() && needsAnotherPass(outcome_.passes, plan_.passes) && extra_ < MaxExtraPasses) ++extra_;
            if (next_ >= plannedPasses()) { close(); return; }
            ++next_;
            probe();
            return;
        case Step::Cancelling:
            // Paused at a boundary: a finished or unfinished probe is dropped the way the controller asks.
            step_ = Step::Ack;
            if (status.value("result_ready").toBool()) command("ack_result", {{"request_sha256", digest_}});
            else command("discard", {{"request_sha256", digest_}});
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
        outcome_.cancelled = cancelling_;
        cancelling_ = false;
        if (outcome_.cancelled && outcome_.error.isEmpty()) outcome_.error = QStringLiteral("Benchmark cancelled");
        phase(outcome_.error.isEmpty() ? QStringLiteral("CPU benchmark finished") : outcome_.error);
        if (onFinished) onFinished(outcome_);
    }

    void finish(const QString& error)
    {
        if (!running_) return;
        outcome_.error = error;
        step_ = Step::Done;
        transport_->stop();
        done();
    }

    std::unique_ptr<CpuLineTransport> transport_;
    CpuPlan plan_;
    CpuRunOutcome outcome_;
    QTimer poll_, deadline_;
    QElapsedTimer clock_;
    QJsonArray affinity_;
    QString digest_;
    Step step_ = Step::Inventory;
    qint64 sequence_ = 0, awaited_ = 0, generation_ = 0, started_ = 0;
    int next_ = 0, extra_ = 0, threads_ = 0;
    double seconds_ = 0;
    bool running_ = false, cancelling_ = false;
};

}  // namespace pgn::mining::bench
