#include "ui/date_text.h"
#include "ui/benchmark_cpu_page.h"

#include "app/horizon_user_paths.h"
#include "mining/benchmark_cpu_runner.h"
#include "mining/benchmark_score.h"
#include "mining/benchmark_workload.h"
#include "ui/benchmark_overview.h"
#include "ui/benchmark_pass_steps.h"
#include "ui/empty_hint.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QMap>
#include <QProgressBar>
#include <QPushButton>
#include <QSaveFile>
#include <QTableWidget>
#include <QVBoxLayout>

#include <cmath>

namespace pgn::ui {
namespace {

using namespace pgn::mining::bench;

constexpr char ReceiptSchema[] = "pgn-benchmark-cpu-w1-v1";

QString percent(double v)
{
    return QString::number(v, 'f', v < 10 ? 1 : 0);
}

QJsonObject readSmallJson(const QString& path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly) || f.size() > 65536) return {};
    return QJsonDocument::fromJson(f.readAll()).object();
}

// The width of this network's tickets, read from the newest ticket report this computer received (real data only:
// nothing when there is none).
qint64 latestTicketWidth(const QString& data)
{
    QFileInfo newest;
    for (const auto& chain : QDir(data).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        const QDir tickets(chain.absoluteFilePath() + "/light-worker/tickets");
        const auto list = tickets.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Time);
        if (list.isEmpty()) continue;
        const QFileInfo report(list.first().absoluteFilePath() + "/report.json");
        if (report.exists() && (!newest.exists() || report.lastModified() > newest.lastModified())) newest = report;
    }
    if (!newest.exists()) return 0;
    bool ok = false;
    const auto width = readSmallJson(newest.absoluteFilePath()).value("body").toObject().value("positions").toString().toLongLong(&ok);
    return ok && width > 0 ? width : 0;
}

QString verdictSentence(Verdict v, double drift)
{
    switch (v) {
    case Verdict::Stable: return QStringLiteral("Stable: the processor kept its speed from the first pass to the last.");
    case Verdict::Warming:
        return QStringLiteral("Warming: %1 % slower on the last pass than on the first.").arg(percent(drift));
    case Verdict::Throttled:
        return QStringLiteral("Throttled: %1 % slower on the last pass. The processor slows down as it heats: "
                              "check its cooling and power settings.").arg(percent(drift));
    }
    return {};
}

QTableWidget* table(QWidget* owner, const QStringList& columns, const char* name)
{
    auto* t = new QTableWidget(0, columns.size(), owner);
    t->setObjectName(name);
    t->setHorizontalHeaderLabels(columns);
    t->setEditTriggers(QAbstractItemView::NoEditTriggers);
    t->setSelectionBehavior(QAbstractItemView::SelectRows);
    t->verticalHeader()->hide();
    t->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    t->horizontalHeader()->setStretchLastSection(true);
    t->setAlternatingRowColors(true);
    return t;
}

void addRow(QTableWidget* t, const QStringList& cells)
{
    const int n = t->rowCount();
    t->insertRow(n);
    for (int i = 0; i < cells.size(); ++i) t->setItem(n, i, new QTableWidgetItem(cells[i]));
}

class CpuPage final : public QWidget {
public:
    CpuPage(const QString& root, BenchmarkCpuTransportFactory factory, const QString& workloadPath, QWidget* parent)
        : QWidget(parent), data_(pgn::app::mutableDataRoot(root)), factory_(std::move(factory))
    {
        setObjectName("pgn-benchmark-cpu-page");
        if (!factory_) {
            const auto program = QCoreApplication::applicationDirPath() + "/EngineRuntime/cpu/horizon-cpu-controller"
#ifdef _WIN32
                                 ".exe"
#endif
                ;
            const auto workspace = data_ + "/runtime/benchmark-cpu";
            factory_ = [program, workspace]() -> std::unique_ptr<CpuLineTransport> {
                if (!QFileInfo::exists(program)) return {};
                QDir().mkpath(workspace);
                return std::make_unique<ProcessCpuLineTransport>(program, workspace);
            };
        }
        QString why;
        // Horizon passes no path: the table compiled into the program (pgn.qrc). An explicit {} here would be an empty
        // path, never the default argument (Beta 85 sandbox: "the workload table is missing").
        workload_ = loadCpuWorkload(workloadPath.isEmpty() ? QString::fromLatin1(WorkloadCpuResource) : workloadPath, &why);

        auto* box = new QVBoxLayout(this);
        box->setContentsMargins(0, 8, 0, 0);
        box->setSpacing(8);
        auto* title = new QLabel("YOUR PROCESSOR");
        title->setStyleSheet("font:700 12px 'Segoe UI';color:#9fd8cf");
        box->addWidget(title);
        auto* intro = new QLabel(
            "Five short searches, the same on every computer, in about half a minute. Each one holds a prime gap found by "
            "the network, so every answer is checked: one wrong answer, no result.");
        intro->setWordWrap(true);
        box->addWidget(intro);

        auto* actions = new QHBoxLayout;
        run_ = new QPushButton("Measure the processor");
        run_->setObjectName("pgn-benchmark-cpu-run");
        run_->setProperty("pgn_primary", true);
        stop_ = new QPushButton("Stop");
        stop_->setObjectName("pgn-benchmark-cpu-stop");
        stop_->setEnabled(false);
        stop_->hide();
        actions->addWidget(run_);
        actions->addWidget(stop_);
        actions->addStretch();
        box->addLayout(actions);
        connect(run_, &QPushButton::clicked, this, [this] { start(); });
        connect(stop_, &QPushButton::clicked, this, [this] { if (runner_) runner_->cancel(); });

        phase_ = new QLabel;
        phase_->setObjectName("pgn-benchmark-cpu-phase");
        phase_->setWordWrap(true);
        box->addWidget(phase_);
        progress_ = new QProgressBar;
        progress_->setObjectName("pgn-benchmark-cpu-progress");
        progress_->setTextVisible(false);
        progress_->setMaximumHeight(6);
        progress_->hide();  // the boxes below say as much, and more: one for each pass
        box->addWidget(progress_);
        steps_ = new BenchmarkPassSteps;
        box->addWidget(steps_);

        rate_ = new QLabel;
        rate_->setObjectName("pgn-benchmark-cpu-rate");
        rate_->setStyleSheet("font:700 28px 'Segoe UI';color:#69efc5");
        rate_->setWordWrap(true);
        box->addWidget(rate_);
        steadiness_ = new QLabel;
        steadiness_->setObjectName("pgn-benchmark-cpu-steadiness");
        steadiness_->setWordWrap(true);
        box->addWidget(steadiness_);
        meaning_ = new QLabel;
        meaning_->setObjectName("pgn-benchmark-cpu-meaning");
        meaning_->setWordWrap(true);
        box->addWidget(meaning_);

        passes_ = table(this, {"Pass", "Seconds", "Rate", "Answer"}, "pgn-benchmark-cpu-passes");
        box->addWidget(passes_, 1);
        auto* historyTitle = new QLabel("EARLIER RESULTS ON THIS COMPUTER");
        historyTitle->setStyleSheet("font:700 12px 'Segoe UI';color:#9fd8cf");
        box->addWidget(historyTitle);
        history_ = table(this, {"Measured", "Processor", "Rate", "Steadiness", "State"}, "pgn-benchmark-cpu-history");
        box->addWidget(history_, 1);
        new EmptyHint(history_, "No earlier result. Each complete measurement stays here, to compare settings and computers.");

        if (!workload_) phase_->setText("The benchmark cannot run: " + why + ".");
        else phase_->setText(QStringLiteral("Ready."));
        if (workload_) phase_->setToolTip(QStringLiteral("Workload %1 · %2 slices of %3 positions").arg(workload_->id).arg(workload_->slices.size())
                                              .arg(QString::number(double(workload_->slicePositions), 'g', 3)));
        setProperty("pgn_benchmark_cpu_workload", workload_ ? workload_->sha256 : QString());
        loadHistory();
        refresh();
    }

    void controller(const QString& device, const QJsonObject& status, bool connected)
    {
        const bool busy = connected && (status.value("enabled").toBool() || status.value("active_workers").toInt() > 0);
        if (busy) busy_.insert(device, true);
        else busy_.remove(device);
        // CPU mining or a CPU audit started during a measurement: the benchmark gives the processor back at once,
        // so it never slows them, and saves nothing (a shared processor would give a low but steady, false result).
        if (busy && runner_ && runner_->running() && !yielding_) {
            yielding_ = true;
            runner_->cancel();
        }
        refresh();
    }

private:
    bool busy() const { return !busy_.isEmpty(); }

    void refresh()
    {
        const bool running = runner_ && runner_->running();
        run_->setEnabled(workload_ && !running && !busy());
        // Only what has something to say takes room.
        for (auto* words : {rate_, steadiness_, meaning_}) words->setVisible(!words->text().isEmpty());
        passes_->setVisible(passes_->rowCount() > 0);
        stop_->setEnabled(running);
        stop_->setVisible(running);
        setProperty("pgn_benchmark_cpu_busy", busy());
        // After a yield, its sentence (why, and that nothing was saved) stays until the next run.
        if (!running && !yielding_ && workload_ && busy() && property("pgn_benchmark_cpu_outcome").toString() != "yielded")
            phase_->setText("CPU mining or a CPU audit is using the processor. The benchmark waits until it is free: "
                            "an audit is never interrupted. To measure now, turn CPU mining off in 01 Mining.");
    }

    void start()
    {
        if (!workload_ || busy() || (runner_ && runner_->running())) return;
        if (!runner_) {
            auto transport = factory_();
            if (!transport) {
                phase_->setText("The CPU engine is not installed with this Horizon: the benchmark cannot run.");
                return;
            }
            runner_ = std::make_unique<BenchmarkCpuRunner>(std::move(transport), this);
            runner_->onPhase = [this](const QString& s) { phase_->setText(s + "…"); };
            runner_->onPass = [this](const CpuPassReport& p) { pass(p); };
            runner_->onFinished = [this](const CpuRunOutcome& o) { finished(o); };
            if (nowNs) runner_->nowNs = nowNs;
        }
        passes_->setRowCount(0);
        rate_->clear();
        steadiness_->clear();
        meaning_->clear();
        progress_->setRange(0, 6);
        progress_->setValue(0);
        steps_->begin(6);
        setProperty("pgn_benchmark_cpu_outcome", QString());
        runner_->start(cpuPlan(*workload_));
        refresh();
    }

    void pass(const CpuPassReport& p)
    {
        addRow(passes_, {p.index == 0 ? QStringLiteral("Warm-up (not counted)") : QStringLiteral("Pass %1").arg(p.index),
                         QString::number(p.seconds, 'f', 2), positionsPerSecondText(p.rate), "Right"});
        passes_->show();
        progress_->setMaximum(std::max(progress_->maximum(), p.index + 1));
        progress_->setValue(p.index + 1);
        steps_->add(p.rate, positionsPerSecondText(p.rate));
    }

    void finished(const CpuRunOutcome& o)
    {
        QString outcome;
        if (o.cancelled && yielding_) {
            phase_->setText("Stopped because CPU mining or a CPU audit started: they always come first. Nothing was "
                            "saved. Measure again when the processor is free.");
            outcome = "yielded";
        } else if (o.cancelled) {
            phase_->setText("Stopped. Nothing was saved; the processor is free again.");
            outcome = "cancelled";
        } else if (o.wrongAnswer) {
            phase_->setText("Wrong answer on this computer: no result. A slice did not give its known answer, which "
                            "points to unstable hardware (overclocking, memory, heat). Mining on it may give wrong reports.");
            outcome = "wrong-answer";
        } else if (!o.error.isEmpty()) {
            phase_->setText("The benchmark stopped: " + o.error + ". Nothing was saved.");
            outcome = "error";
        } else {
            outcome = present(o) ? "saved" : "error";
        }
        progress_->setValue(progress_->maximum());
        if (outcome != "saved") steps_->stop();
        setProperty("pgn_benchmark_cpu_outcome", outcome);
        refresh();
        yielding_ = false;   // after refresh(): the reason above stays on screen until the next change
    }

    bool present(const CpuRunOutcome& o)
    {
        const auto t = measure(o.passes);
        const auto v = verdict(t.driftPercent, 0);
        if (!(t.rate > 0)) {
            phase_->setText("No pass could be measured. Nothing was saved.");
            return false;
        }
        rate_->setText(positionsPerSecondText(t.rate));
        steps_->finish(t.rate, t.valid, percent(t.spreadPercent) + " %");
        const auto spread = QString::fromUtf8("± ") + percent(t.spreadPercent) + " %";
        steadiness_->setText(
            (t.valid ? QStringLiteral("Steady: the passes agree within %1 (%2 passes).").arg(spread).arg(t.kept)
                     : QStringLiteral("Varies by %1: close other applications, let the computer cool, and measure "
                                      "again. This result is kept here but is not comparable.").arg(spread)) +
            "\n" + verdictSentence(v, t.driftPercent));
        const auto width = latestTicketWidth(data_);
        meaning_->setText(width > 0 ? QStringLiteral("On this processor alone, one range of this network (%1 positions) "
                                                     "takes %2.")
                                          .arg(QString::number(double(width), 'g', 3))
                                          .arg(QString::fromStdString(duration(double(width) / t.rate)))
                                    : QString());
        QJsonArray rates;
        for (const auto& p : o.passes) rates.append(p.rate);
        const auto now = QDateTime::currentDateTimeUtc();
        const QJsonObject receipt{{"schema", ReceiptSchema},
                                  {"observed_utc", now.toString(Qt::ISODateWithMs)},
                                  {"workload", QJsonObject{{"id", workload_->id}, {"sha256", workload_->sha256}}},
                                  {"cpu_name", o.cpuName},
                                  {"threads", o.threads},
                                  {"pass_rates", rates},
                                  {"positions_per_second", t.rate},
                                  {"spread_percent", t.spreadPercent},
                                  {"drift_percent", t.driftPercent},
                                  {"valid", t.valid},
                                  {"verdict", verdictName(v)},
                                  {"network_published", false}};
        const QDir dir(data_ + "/runtime/benchmarks");
        QDir().mkpath(dir.absolutePath());
        QSaveFile f(dir.filePath("cpu-w1-" + now.toString("yyyyMMdd-HHmmss-zzz") + ".json"));
        if (!f.open(QIODevice::WriteOnly) || f.write(QJsonDocument(receipt).toJson()) < 0 || !f.commit()) {
            phase_->setText("Measured, but the result could not be saved on this computer.");
            return false;
        }
        phase_->setText("Done. The result is saved on this computer; nothing was sent to the network.");
        setProperty("pgn_benchmark_cpu_last", receipt);
        loadHistory();
        return true;
    }

    void loadHistory()
    {
        history_->setRowCount(0);
        const QDir dir(data_ + "/runtime/benchmarks");
        const auto files = dir.entryInfoList({"cpu-w1-*.json"}, QDir::Files, QDir::Name | QDir::Reversed);
        for (int i = 0; i < std::min<int>(files.size(), 50); ++i) {
            const auto r = readSmallJson(files[i].absoluteFilePath());
            if (r.value("schema").toString() != ReceiptSchema) continue;
            const auto when = QDateTime::fromString(r.value("observed_utc").toString(), Qt::ISODateWithMs).toLocalTime();
            addRow(history_, {when.isValid() ? localDateText(when.toSecsSinceEpoch()) : QStringLiteral("—"), r.value("cpu_name").toString(),
                              positionsPerSecondText(r.value("positions_per_second").toDouble()),
                              QString::fromUtf8("± ") + percent(r.value("spread_percent").toDouble()) + " %" +
                                  (r.value("valid").toBool() ? "" : " · not comparable"),
                              r.value("verdict").toString()});
        }
        setProperty("pgn_benchmark_cpu_history", history_->rowCount());
    }

public:
    std::function<qint64()> nowNs;   // tests: the fake controller's clock

private:
    QString data_;
    BenchmarkCpuTransportFactory factory_;
    std::optional<CpuWorkload> workload_;
    std::unique_ptr<BenchmarkCpuRunner> runner_;
    QMap<QString, bool> busy_;
    bool yielding_ = false;   // the run is being stopped because the processor is needed elsewhere
    QPushButton *run_ = nullptr, *stop_ = nullptr;
    QLabel *phase_ = nullptr, *rate_ = nullptr, *steadiness_ = nullptr, *meaning_ = nullptr;
    QProgressBar* progress_ = nullptr;
    BenchmarkPassSteps* steps_ = nullptr;
    QTableWidget *passes_ = nullptr, *history_ = nullptr;
};

}  // namespace

QWidget* createBenchmarkCpuPage(const QString& root, BenchmarkCpuTransportFactory factory, const QString& workloadPath,
                                QWidget* parent)
{
    return new CpuPage(root, std::move(factory), workloadPath, parent);
}

void presentBenchmarkCpuController(QWidget* page, const QString& device, const QJsonObject& status, bool connected)
{
    // The tab or the page itself: the tab holds the page as a child.
    auto* p = dynamic_cast<CpuPage*>(page);
    if (!p && page) p = dynamic_cast<CpuPage*>(page->findChild<QWidget*>("pgn-benchmark-cpu-page"));
    if (p) p->controller(device, status, connected);
}

}  // namespace pgn::ui
