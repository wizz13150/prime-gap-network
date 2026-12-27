#pragma once

#include "app/horizon_light_configuration.h"
#include "diagnostics/checks.h"
#include "diagnostics/system_inventory.h"
#include "diagnostics/discord_report.h"
#include "ui/diagnostic_doctor_view.h"
#include "diagnostics/timeline.h"
#include "ui/diagnostic_timeline_view.h"
#include "diagnostics/clock_watch.h"
#include "diagnostics/event_costs.h"
#include "diagnostics/flight_observer.h"
#include "diagnostics/flight_recorder.h"
#include "diagnostics/miner_inventory.h"
#include "diagnostics/node_probe.h"
#include "diagnostics/redaction.h"
#include "diagnostics/report.h"
#include "ui/diagnostic_capture_view.h"
#include "ui/screenless.h"
#include "ui/wallet_core_view.h"
#include "update/component_update_service.h"

#include <QCoreApplication>
#include <QFutureWatcher>
#include <QJsonArray>
#include <QLabel>
#include <QMutex>
#include <QPointer>
#include <QRegularExpression>
#include <QSet>
#include <QStackedWidget>
#include <QStorageInfo>
#include <QTabWidget>

#include <algorithm>
#include <QClipboard>
#include <QGuiApplication>
#include <QTimer>
#include <QtConcurrent/QtConcurrentRun>

#include <cstdio>
#include <memory>

namespace pgn::app {

struct HorizonDiagnosticsSources {
    QWidget* window = nullptr;
    QWidget* canvas = nullptr;
    QWidget* wallet = nullptr;
    QWidget* view = nullptr;
    std::function<QJsonObject()> sample;
    QString root;
    QString minerState;
    QString genesis;
    bool fullNode = false;
    QProcessEnvironment lightEnvironment;
    QWidget* doctor = nullptr;
    QWidget* timeline = nullptr;  // the Timeline page (step 4)  // the Health page of the Diagnostic tab (study of 9 Dec 2026, step 3)
};

// Connects the running application to the diagnostics library. Construct it
// before the main window so that it outlives everything it observes.
class HorizonDiagnostics final : public QObject {
public:
    HorizonDiagnostics(const QString& dataRoot, bool enabled) : dataRoot_(dataRoot)
    {
        if (!enabled) return;
        diagnostics::FlightOptions options;
        options.directory = QDir(dataRoot).filePath("diagnostics/flight");
        recorder_ = std::make_shared<diagnostics::FlightRecorder>(options);
        observer_ = std::make_unique<diagnostics::FlightObserver>(*recorder_);
        diagnostics::installRecorder(recorder_.get());
        diagnostics::installCrashMarker(QDir(options.directory).filePath("crash.txt"));
        previousHandler_ = qInstallMessageHandler(onQtMessage);
        recorder_->record("session_start", {{"pid", QCoreApplication::applicationPid()},
            {"minimized", QCoreApplication::arguments().contains("--start-minimized")},
            {"utc_offset_min", QDateTime::currentDateTime().offsetFromUtc() / 60},
            {"computer_started_min_ago", diagnostics::readClocks().elapsedMs / 60000}});
    }

    ~HorizonDiagnostics() override
    {
        if (!recorder_) return;
        qInstallMessageHandler(previousHandler_);
        diagnostics::installRecorder(nullptr);
    }

    // When each startup step began, in ms since startup, so a slow start can be explained
    // from the flight log (zero manipulation, point 4: the mining starts as early as possible).
    void startup(const QJsonArray& stages)
    {
        if (!recorder_) return;
        QJsonArray steps;
        for (const auto& value : stages) {
            const auto stage = value.toObject();
            steps.append(QJsonArray{stage.value("stage"), stage.value("elapsed_ms")});
        }
        recorder_->record("startup", {{"steps_ms", steps}});
    }

    // The mining program's launches, exits and messages.
    std::function<void(const QString&, const QJsonObject&)> minerHook(QWidget* canvas)
    {
        if (!recorder_) return {};
        return [this, canvas](const QString& event, const QJsonObject& detail) {
            observer_->miner(event, detail, QDateTime::currentMSecsSinceEpoch());
            presentMiner(canvas, event, detail);
        };
    }

    void attach(HorizonDiagnosticsSources sources)
    {
        if (!recorder_ || !sources.window || !sources.view) return;
        sources_ = std::move(sources);
        probe_ = new diagnostics::NodeProbe(sources_.window);
        auto* timer = new QTimer(sources_.window);
        timer->setTimerType(Qt::CoarseTimer);
        timer->setInterval(int(intervalMs));
        connect(timer, &QTimer::timeout, timer, [this] { tick(); });
        timer->start();
        auto* answers = new QTimer(sources_.window);
        connect(answers, &QTimer::timeout, answers, [this] {
            auto wait = waits_.observe(diagnostics::readClocks().awakeMs, diagnostics::windowEventCosts().look());
            if (wait.isEmpty()) return;
            wait.insert("page", openPage());
            recorder_->record("interface_wait", wait);
        });
        answers->start(int(answersMs));
        if (sources_.timeline) ui::setDiagnosticTimelineRefresh(sources_.timeline, [this] { runTimeline(true); });
        if (sources_.doctor) ui::setDiagnosticDoctorCallbacks(sources_.doctor, [this] { runDoctor(); }, [this] { copyReport(); });
        ui::setDiagnosticReport(sources_.view, [this](const QJsonObject& capture, const QByteArray& archive, const QString& error,
                                                     ui::DiagnosticReportDone done) { report(capture, archive, error, std::move(done)); });
    }

private:
    static constexpr qint64 intervalMs = 5000;
    static constexpr qint64 answersMs = 500;
    static constexpr qint64 workMs = 600000;
    qint64 workSaid_ = diagnostics::readClocks().awakeMs;

    // The page a wait was felt on: "Wallet", "Social", or the PGN tab by its number.
    QString openPage() const
    {
        const auto* spaces = sources_.window->findChild<QStackedWidget*>("pgn-primary-workspaces");
        if (spaces && spaces->currentIndex() == 1) return QStringLiteral("Wallet");
        if (spaces && spaces->currentIndex() == 2) return QStringLiteral("Social");
        for (const QWidget* at = sources_.canvas; at; at = at->parentWidget())
            if (const auto* tabs = qobject_cast<const QTabWidget*>(at)) return QStringLiteral("PGN tab 0%1").arg(tabs->currentIndex() + 1);
        return QStringLiteral("unknown");
    }

    static void onQtMessage(QtMsgType type, const QMessageLogContext& context, const QString& text)
    {
        if (type == QtWarningMsg || type == QtCriticalMsg || type == QtFatalMsg) {
            // Each different message once: some repeat at every repaint.
            static QMutex mutex;
            static QSet<QString> seen;
            const auto shown = text.left(300);
            bool first = false;
            {
                const QMutexLocker lock(&mutex);
                first = seen.size() < 64 && !seen.contains(shown);
                if (first) seen.insert(shown);
            }
            if (first) diagnostics::recordEvent("application_message", {{"level", int(type)}, {"text", shown}});
        }
        if (previousHandler_) previousHandler_(type, context, text);
        else fprintf(stderr, "%s\n", qPrintable(qFormatLogMessage(type, context, text)));
    }

    QList<diagnostics::Node> nodes() const
    {
        QList<diagnostics::Node> result;
        const auto add = [&result](const QString& name, const QString& origin, const QString& pin, const QString& ca) {
            const QUrl url(origin, QUrl::StrictMode);
            if (!validLightGateway(url, pin)) return;
            for (const auto& known : result)
                if (known.origin == url) return;
            result.append({name, url, pin.toLatin1(), ca.isEmpty() ? QList<QSslCertificate>{} : QSslCertificate::fromPath(ca)});
        };
        const auto& configured = sources_.lightEnvironment;
        const auto ca = configured.value("PGN_HORIZON_LIGHT_CA");
        if (sources_.fullNode) {
            auto own = configured;
            if (preferOwnedGoldWork(own, QDir(dataRoot_).filePath("runtime/gold-gateway"), sources_.genesis))
                add("this computer", own.value("PGN_HORIZON_LIGHT_ORIGIN"), own.value("PGN_HORIZON_LIGHT_PIN"),
                    own.value("PGN_HORIZON_LIGHT_CA"));
        } else if (issuerFreeGenesis(sources_.genesis)) {
            auto own = configured;
            if (preferLightGateway(own, QDir(dataRoot_).filePath("runtime/light-gateway"), sources_.genesis))
                add("network", own.value("PGN_HORIZON_LIGHT_ORIGIN"), own.value("PGN_HORIZON_LIGHT_PIN"),
                    own.value("PGN_HORIZON_LIGHT_CA"));
            return result;
        }
        add("main", configured.value("PGN_HORIZON_LIGHT_ORIGIN"), configured.value("PGN_HORIZON_LIGHT_PIN"), ca);
        int backup = 0;
        for (const auto& value : QJsonDocument::fromJson(configured.value("PGN_HORIZON_LIGHT_FALLBACKS").toUtf8()).array()) {
            const auto node = value.toObject();
            add(QStringLiteral("backup %1").arg(++backup), node.value("origin").toString(), node.value("pin").toString(), ca);
        }
        return result;
    }

    QJsonObject live() const
    {
        QJsonObject result;
        if (const auto* message = sources_.window->findChild<QLabel*>("pgn-testnet-mining-summary"))
            // Without its countdown: a new second is not a new event, and the history would hold nothing else.
            result.insert("miner_message", message->text().remove(QRegularExpression(" in \\d+ s(?=( \\(\\d+\\))?$)")).left(256));
        const auto* network = sources_.window->findChild<QLabel*>("pgn-global-network-status");
        if (network && !sources_.fullNode && !network->toolTip().isEmpty())
            result.insert("network_issue", network->toolTip().left(256));
        const auto gateway = sources_.window->property("pgn_gold_gateway_state").toString();
        if (!gateway.isEmpty()) result.insert("own_gateway", gateway);
        const auto exit = sources_.window->property("pgn_gold_gateway_exit").toJsonObject();
        if (!exit.isEmpty()) result.insert("own_gateway_exit", exit);
        return result;
    }

    QString minerAddress() const
    {
        for (const auto* child : sources_.window->findChildren<QWidget*>()) {
            const auto address = child->property("pgn_public_audit_address").toString();
            if (!address.isEmpty()) return address;
        }
        return {};
    }

    void tick()
    {
        for (const auto& event : clocks_.observe(diagnostics::readClocks())) recorder_->record(event.first, event.second);
        const auto now = QDateTime::currentMSecsSinceEpoch();
        auto sample = sources_.sample();
        sample.insert("live", live());
        observer_->observe(sample, now);
        recorder_->transition("application", {{"closing", sources_.window->property("pgn_closing").toBool()},
            {"closing_for_update", sources_.window->property("pgn_update_shutdown").toBool()},
            {"window", !ui::screenless()}, {"minimized", sources_.window->isMinimized()}});
        const auto elapsed = diagnostics::readClocks().awakeMs;
        if (elapsed - workSaid_ >= workMs) {
            recorder_->record("interface_work", {{"seconds", (elapsed - workSaid_) / 1000}, {"page", openPage()},
                                                 {"object_ms_times", diagnostics::windowEventCosts().work()}});
            workSaid_ = elapsed;
        }
        if (elapsed >= nextProbe_ && !probing_) {
            // Often enough to see an outage, rarely enough to be no load.
            nextProbe_ = elapsed + (observer_->idleWhileRequested() ? 30000 : 120000);
            probing_ = true;
            probe_->probe(nodes(), sources_.genesis, {}, [this](const QJsonArray& results) {
                probing_ = false;
                observer_->nodes(results);
                lastNodes_ = results;
            });
        }
        // The checks run only while someone looks at them (and on "Run all checks again").
        if (sources_.doctor && sources_.doctor->isVisible() && elapsed >= nextCheck_) {
            nextCheck_ = elapsed + 15000;
            runDoctor();
        }
        // The Timeline page is live: it reads again at the first look after an event was written, one reading at a time,
        // and after half a minute without one, so that its "now" moves.
        if (recorder_ && !reading_ && sources_.timeline && sources_.timeline->isVisible() && elapsed >= nextTimeline_) {
            const auto written = recorder_->status()["recorded"].toInteger();
            if (written != timelineRead_ || elapsed >= nextTimeline_ + 27000) {
                nextTimeline_ = elapsed + 3000;
                timelineRead_ = written;
                runTimeline(false);
            }
        }
        if (elapsed >= nextLook_ && !looking_) {
            nextLook_ = elapsed + 60000;
            lookAtDisk();
        }
    }

    struct DiskView {
        qint64 freeBytes = -1;
        QJsonObject miner, update;
        QJsonArray disks;  // every useful volume once (step 7e)
        QJsonObject antivirus;  // step 7d, every ten minutes
    };

    // Free space, the names and dates in the miner's folder and the last update; off the
    // interface thread. Its reports stay closed here: an open file can stop the miner.
    void lookAtDisk()
    {
        looking_ = true;
        auto* watcher = new QFutureWatcher<DiskView>(sources_.window);
        connect(watcher, &QFutureWatcher<DiskView>::finished, watcher, [this, watcher] {
            watcher->deleteLater();
            looking_ = false;
            const auto view = watcher->result();
            if (view.freeBytes >= 0) freeBytes_ = view.freeBytes;
            if (!view.disks.isEmpty()) disks_ = view.disks;
            if (!view.antivirus.isEmpty()) antivirus_ = view.antivirus;
            if (view.miner.value("available").toBool()) {
                observer_->minerFolder(view.miner);
                lastMinerFailure_ = view.miner.value("last_failure").toObject();
            }
            if (!view.update.isEmpty()) recorder_->transition("update", view.update);
            int level = 0;
            for (const qint64 limit : {20, 10, 5, 2, 1})
                if (view.freeBytes < limit * 1000000000) ++level;
            if (view.freeBytes < 0 || level == diskLevel_) return;
            diskLevel_ = level;
            recorder_->record("disk_space", {{"free_gb", double(view.freeBytes / 10000000) / 100}});
        });
        const bool antivirus = QDateTime::currentMSecsSinceEpoch() >= nextAntivirus_;
        if (antivirus) nextAntivirus_ = QDateTime::currentMSecsSinceEpoch() + 10 * 60000;
        watcher->setFuture(QtConcurrent::run([path = dataRoot_, miner = sources_.minerState, genesis = sources_.genesis, antivirus] {
            DiskView view{QStorageInfo(path).bytesAvailable(),
                          diagnostics::minerListing(miner, QDateTime::currentMSecsSinceEpoch()), {}, {}, {}};
            if (antivirus) view.antivirus = diagnostics::antivirusDetections(48);
            // Plan step 7e: each volume Horizon writes to, once, named by what it holds (never by its path).
            QList<QPair<QString, QString>> volumes;  // root -> labels
            for (const auto& [label, folder] : QList<QPair<QString, QString>>{{"Horizon data", path},
                                                                          {"Horizon programs", QCoreApplication::applicationDirPath()},
                                                                          {"Mining engine", miner}}) {
                if (folder.isEmpty()) continue;
                const QStorageInfo volume(folder);
                if (!volume.isValid() || !volume.isReady()) continue;
                auto known = std::find_if(volumes.begin(), volumes.end(), [&](const auto& v) { return v.first == volume.rootPath(); });
                if (known == volumes.end()) volumes.append({volume.rootPath(), label});
                else known->second += " + " + label;
            }
            for (const auto& [root, label] : volumes)
                view.disks.append(QJsonObject{{"label", label}, {"free_gb", double(QStorageInfo(root).bytesAvailable() / 10000000) / 100}});
            // Routine checks every few minutes are not news; everything else is.
            for (const auto& value : update::componentUpdateDiagnosticHistory(genesis)) {
                const auto event = value.toObject();
                if (event.value("action") != "check" || event.value("event") == "failed")
                    for (const auto* key : {"action", "event", "reason", "observed_utc"}) view.update.insert(key, event.value(key));
            }
            return view;
        }));
    }

    // Plan step 2: the same document as status.json, from what Horizon already holds. No file of the engine
    // is opened and no network call is added: the sample, the observer, the last test of the nodes, the free
    // space measured every minute, the last miner failure (names and dates only), the recorder.
    QJsonObject liveReport(qint64 now) const
    {
        auto sample = sources_.sample();
        sample.insert("live", live());
        sample.insert("observed_utc", QDateTime::fromMSecsSinceEpoch(now).toUTC().toString(Qt::ISODateWithMs));
        QJsonObject report{{"schema", "PGN_DIAGNOSTIC_LIVE_V1"},
                           {"generated", QDateTime::fromMSecsSinceEpoch(now).toUTC().toString(Qt::ISODateWithMs)},
                           {"role", sources_.fullNode ? "Full Node" : "Light Miner"},
                           {"sample", sample},
                           {"context", QJsonObject{{"startup", QJsonArray{QJsonObject{{"stage", 1}, {"observed_utc", startedUtc_}}}},
                                                   {"core_rpc_history", ui::walletCoreRpcDiagnosticHistory(sources_.wallet)}}},
                           {"observer", observer_->snapshot(now)},
                           {"recorder", recorder_->status()}};
        if (!lastNodes_.isEmpty()) report.insert("nodes", lastNodes_);
        if (!disks_.isEmpty()) report.insert("disks", disks_);
        if (!antivirus_.isEmpty()) report.insert("antivirus", antivirus_);
        else if (freeBytes_ >= 0) report.insert("disks", QJsonArray{QJsonObject{{"label", "Horizon data"}, {"free_gb", double(freeBytes_ / 10000000) / 100}}});
        if (!lastMinerFailure_.isEmpty()) report.insert("miner", QJsonObject{{"last_failure", lastMinerFailure_}});
        if (sources_.fullNode) {
            const auto wallets = ui::walletCoreDiagnosticWallets(sources_.wallet);
            if (!wallets.isEmpty()) report.insert("wallets", wallets);
        }
        return diagnostics::sharedRedactor().object(report);
    }

    void runDoctor()
    {
        if (!recorder_ || !sources_.doctor || checking_) return;
        checking_ = true;
        sources_.doctor->setProperty("pgn_reading", true);
        const auto now = QDateTime::currentMSecsSinceEpoch();
        const auto report = liveReport(now);
        const QString role = sources_.fullNode ? "Full Node" : "Light Miner";
        auto* watcher = new QFutureWatcher<DoctorRun>(sources_.doctor);
        connect(watcher, &QFutureWatcher<DoctorRun>::finished, watcher, [this, watcher, role, now] {
            watcher->deleteLater();
            checking_ = false;
            sources_.doctor->setProperty("pgn_reading", false);
            const auto run = watcher->result();
            discordText_ = run.discord;
            // Recorded only when the counts change: the timeline shows when a problem appeared and went.
            const auto n = diagnostics::countChecks(run.checks);
            recorder_->transition("checks", {{"problem", n.problem}, {"watch", n.watch}, {"ok", n.ok}, {"not_measured", n.notMeasured},
                                             {"waiting", n.waiting}});
            ui::presentDiagnosticChecks(sources_.doctor, run.checks, role, now);
        });
        // The history is read off the interface thread, a day at most; the text for Discord is made with it.
        watcher->setFuture(QtConcurrent::run([report, recorder = recorder_] {
            const auto events = recorder->history(1024 * 1024).events;
            DoctorRun run;
            run.checks = diagnostics::runChecks(report, events);
            run.discord = diagnostics::discordReport(run.checks, report, events);
            return run;
        }));
    }

    // Step 4: the events of the last day, newest first, and the three tracks; read off the interface thread.
    // `asked`: by the person. The silent reading does not animate the Refresh button.
    void runTimeline(bool asked)
    {
        if (!recorder_ || !sources_.timeline || reading_) return;
        reading_ = true;
        sources_.timeline->setProperty("pgn_reading", asked || !timelineShown_);
        const auto now = QDateTime::currentMSecsSinceEpoch();
        using Read = QPair<QList<diagnostics::TimelineEntry>, diagnostics::TimelineTracks>;
        auto* watcher = new QFutureWatcher<Read>(sources_.timeline);
        connect(watcher, &QFutureWatcher<Read>::finished, watcher, [this, watcher, now] {
            watcher->deleteLater();
            reading_ = false;
            sources_.timeline->setProperty("pgn_reading", false);
            timelineShown_ = true;
            const auto read = watcher->result();
            ui::presentDiagnosticTimeline(sources_.timeline, read.first, read.second, now);
        });
        watcher->setFuture(QtConcurrent::run([recorder = recorder_, now] {
            const auto events = recorder->history(1024 * 1024).events;
            return Read{diagnostics::timeline(events), diagnostics::timelineTracks(events, now)};
        }));
    }

    // Step 5: the text of the last run, to paste on Discord. Horizon sends nothing itself.
    void copyReport()
    {
        if (!sources_.doctor) return;
        if (discordText_.isEmpty()) {
            ui::setDiagnosticDoctorNotice(sources_.doctor, "The checks have not run yet: press Run all checks again, then copy.");
            return;
        }
        QGuiApplication::clipboard()->setText(discordText_);
        ui::setDiagnosticDoctorNotice(sources_.doctor, QStringLiteral("Copied: %1 characters, one Discord message. Nothing was sent: paste it where you ask for help.")
                                                           .arg(discordText_.size()));
        sources_.doctor->setProperty("pgn_doctor_copied", discordText_);
    }

    // The manual samples show the mining program too.
    void presentMiner(QWidget* canvas, const QString& event, const QJsonObject& detail)
    {
        auto state = canvas->property("pgn_worker_process_state").toJsonObject();
        if (event == "packet") {
            for (const auto& [from, to] : {std::pair{"phase", "phase"}, std::pair{"message", "notice"}})
                if (detail.value(from).isString())
                    state.insert(to, diagnostics::sharedRedactor().text(detail.value(from).toString().left(256)));
        } else {
            state.insert("role", "light");
            if (event == "launched") state = {{"role", "light"}, {"attempt", state.value("attempt").toInt() + 1}, {"running", false}};
            if (event == "started") {
                state.insert("running", true);
                state.insert("pid", detail.value("pid"));
            }
            if (event == "exited") {
                state.insert("running", false);
                state.insert("exit_code", detail.value("code"));
                state.insert("exit_kind", detail.value("crashed").toBool() ? "crash" : detail.value("code").toInt() ? "error" : "normal");
                state.insert("stderr_tail", diagnostics::sharedRedactor().text(detail.value("stderr").toString()).right(1800));
            }
            auto events = canvas->property("pgn_worker_process_events").toJsonArray();
            events.append(QJsonObject{{"at_utc", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
                                      {"role", "light"}, {"kind", event}});
            while (events.size() > 24) events.removeFirst();
            canvas->setProperty("pgn_worker_process_events", events);
        }
        canvas->setProperty("pgn_worker_process_state", state);
    }

    QMap<QString, QString> programs() const
    {
        QMap<QString, QString> files{{"PGN Horizon", QCoreApplication::applicationFilePath()}};
        const QDir engine(QDir(sources_.root).filePath("EngineRuntime"));
        for (const auto* folder : {"light", "network"})
            for (const auto& file : QDir(engine.filePath(folder)).entryInfoList({"*.exe", "pgn-*", "horizon-*"}, QDir::Files).mid(0, 6))
                if (file.isExecutable()) files.insert(QString(folder) + '/' + file.fileName(), file.filePath());
        const QDir core(sources_.window->property("pgn_update_core_runtime_directory").toString());
        if (!core.path().isEmpty() && core.path() != ".")
            for (const auto& file : core.entryInfoList({"*.exe"}, QDir::Files).mid(0, 4))
                files.insert("core/" + file.fileName(), file.filePath());
        return files;
    }

    QMap<QString, QString> logs() const
    {
        QMap<QString, QString> files;
        const QDir miner(sources_.minerState);
        files.insert("miner-engine.txt", miner.filePath("native-worker.log"));
        const auto tickets = QDir(miner.filePath("tickets")).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Time);
        for (const auto& ticket : tickets.mid(0, 3)) {
            const QFileInfo log(QDir(ticket.filePath()).filePath("worker.log"));
            if (log.isFile()) files.insert("miner-ticket-" + ticket.fileName().left(10) + ".txt", log.filePath());
        }
        for (const auto& log : QDir(miner.filePath("supervisor")).entryInfoList({"*.log"}, QDir::Files, QDir::Time).mid(0, 3))
            files.insert("miner-" + log.completeBaseName() + ".txt", log.filePath());
        if (sources_.wallet) {
            const auto chain = ui::walletStorageDirectories(sources_.wallet).value("Chain state");
            if (!chain.isEmpty()) files.insert("core-debug.txt", QFileInfo(chain).dir().filePath("debug.log"));
        }
        return files;
    }

    void report(const QJsonObject& capture, const QByteArray& archive, const QString& error, ui::DiagnosticReportDone done)
    {
        const auto now = QDateTime::currentMSecsSinceEpoch();
        auto input = std::make_shared<diagnostics::ReportInput>();
        input->capture = capture;
        input->engineArchive = archive;
        input->engineError = error;
        // The last sample of a recording may be old: the report shows this moment.
        auto sample = sources_.sample();
        sample.insert("live", live());
        sample.insert("observed_utc", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
        input->parts.insert("sample", sample);
        input->observer = observer_->snapshot(now);
        input->role = sources_.fullNode ? "Full Node" : "Light Miner";
        input->minerAddress = minerAddress();
        input->disks = {{"Horizon data", dataRoot_}, {"Horizon programs", QCoreApplication::applicationDirPath()}};
        input->programs = programs();
        input->logs = logs();

        auto* miner = new QFutureWatcher<diagnostics::MinerInventory>(sources_.window);
        connect(miner, &QFutureWatcher<diagnostics::MinerInventory>::finished, miner, [this, miner, input, done] {
            miner->deleteLater();
            auto inventory = miner->result();
            input->miner = inventory.description;
            if (inventory.identity.script.isEmpty()) inventory.identity.script = diagnostics::witnessScript(input->minerAddress);
            probe_->probe(nodes(), sources_.genesis, inventory.identity, [this, input, done](const QJsonArray& results) {
                observer_->nodes(results);
                input->nodes = results;
                auto* build = new QFutureWatcher<QByteArray>(sources_.window);
                connect(build, &QFutureWatcher<QByteArray>::finished, build, [build, done] {
                    build->deleteLater();
                    done(build->result());
                });
                build->setFuture(QtConcurrent::run([input, recorder = recorder_] {
                    return diagnostics::buildReport(*input, *recorder);
                }));
            });
        });
        miner->setFuture(QtConcurrent::run([state = sources_.minerState, now] { return diagnostics::minerInventory(state, now); }));
    }

    inline static QtMessageHandler previousHandler_ = nullptr;
    QString dataRoot_;
    // Shared with a report that may still be compressing at exit.
    std::shared_ptr<diagnostics::FlightRecorder> recorder_;
    std::unique_ptr<diagnostics::FlightObserver> observer_;
    HorizonDiagnosticsSources sources_;
    diagnostics::NodeProbe* probe_ = nullptr;
    diagnostics::ClockWatch clocks_{intervalMs};
    diagnostics::InterfaceWaits waits_{answersMs};
    qint64 nextProbe_ = 0, nextLook_ = 0, nextCheck_ = 0, nextTimeline_ = 0, timelineRead_ = -1, freeBytes_ = -1;
    bool timelineShown_ = false;
    bool probing_ = false, looking_ = false, checking_ = false, reading_ = false;
    struct DoctorRun {
        QList<diagnostics::Check> checks;
        QString discord;
    };
    QString discordText_;
    QJsonArray lastNodes_, disks_;
    QJsonObject antivirus_;
    qint64 nextAntivirus_ = 0;
    QJsonObject lastMinerFailure_;
    const QString startedUtc_ = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
    int diskLevel_ = 0;
};

} // namespace pgn::app
