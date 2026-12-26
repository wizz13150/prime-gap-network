#pragma once

#include "app/gateway_close_watch.h"
#include "app/horizon_gold_host_config.h"
#include "ui/wallet_core_view.h"
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QPointer>
#include <QProcess>
#include <QTimer>
#include <QWidget>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

namespace pgn::app {

class HorizonGoldGateway final : public QObject {
public:
    HorizonGoldGateway(QWidget* window, QWidget* wallet, const QString& root,
                       const QString& directory, const QString& genesis, const QString& protectedState)
        : QObject(window), window_(window), wallet_(wallet), directory_(directory), genesis_(genesis),
          protectedState_(protectedState) {
        const QDir configRoot(directory_);
        cert_ = configRoot.filePath("gateway-cert.pem");
        key_ = configRoot.filePath("gateway-key.pem");
        const auto worker = QDir(root).filePath(QStringLiteral("EngineRuntime/light/pgn-light-worker"
#ifdef Q_OS_WIN
            ".exe"
#endif
        ));
        if (!QFileInfo(worker).isExecutable()) return;
        process_.setProgram(worker);
        probe_.setProgram(worker);
        probe_.setArguments({"--serve-gold", "--help"});
#ifdef Q_OS_WIN
        const auto hideWindow = [](QProcess::CreateProcessArguments* launch) {
            launch->flags |= CREATE_NO_WINDOW;
        };
        process_.setCreateProcessArgumentsModifier(hideWindow);
        probe_.setCreateProcessArgumentsModifier(hideWindow);
#endif
        window_->setProperty("pgn_gold_gateway_state", "waiting_for_core");
        timer_.setInterval(WaitingForCoreMs);
        connect(&timer_, &QTimer::timeout, this, [this] { refresh(); });
        clock_.start();
        connect(&process_, &QProcess::started, this, [this] {
            running_.start();
            timer_.setInterval(RunningMs);
            window_->setProperty("pgn_gold_gateway_state", "running");
        });
        connect(&process_, &QProcess::finished, this, [this](int code, QProcess::ExitStatus exit) {
            binding_ = {};
            timer_.setInterval(WaitingForCoreMs);
            // Only an end Horizon did not ask for counts: a stop for a new Core binding restarts at once.
            if (stopRequested_) quickExits_ = 0;
            else if (!running_.isValid() || running_.elapsed() < GoldGatewayStableRunMs) noteQuickExit();
            else quickExits_ = 0;
            stopRequested_ = false;
            running_.invalidate();
            window_->setProperty("pgn_gold_gateway_exit", QJsonObject{{"code", code}, {"crashed", exit == QProcess::CrashExit},
                {"utc", QDateTime::currentDateTimeUtc().toString(Qt::ISODate)}, {"quick_exits", quickExits_},
                {"retry_in_ms", std::max<qint64>(0, retryAtMs_ - clock_.elapsed())}});
            window_->setProperty("pgn_gold_gateway_state", "waiting_for_core");
        });
        connect(&process_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
            if (error != QProcess::FailedToStart) return;
            binding_ = {};
            noteQuickExit();
            noteStartFailure(process_.errorString());
        });
        // The gateway's own output used to go to the null device, so its errors left no trace (review CO,
        // 7 Dec 2026). It now goes to gateway.log in its state folder, rolled over at 10 MB before each start.
        process_.setProcessChannelMode(QProcess::MergedChannels);
        process_.setStandardOutputFile(QDir(directory_).filePath("gateway.log"), QIODevice::Append);
        connect(&probe_, &QProcess::finished, this, [this](int code, QProcess::ExitStatus exit) {
            const auto capabilities = probe_.readAllStandardOutput();
            ownedWorkSupported_ = exit == QProcess::NormalExit && code == 0
                && capabilities.contains("--provision-owned-work") && capabilities.contains("--peer-listener");
            protectedWorkSupported_ = exit == QProcess::NormalExit && code == 0
                && capabilities.contains("--protected-work-state");
            window_->setProperty("pgn_owned_work_supported", ownedWorkSupported_);
            probeComplete_ = true;
            // A clean "no" is an answer (an older engine); only a probe that failed is tried again.
            if (exit != QProcess::NormalExit || code != 0) probeAgainLater();
            refresh();
        });
        connect(&probe_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
            if (error != QProcess::FailedToStart) return;
            probeComplete_ = true;
            probeAgainLater();
        });
        startProbe();
        timer_.start();
        QTimer::singleShot(0, this, [this] { refresh(); });
    }

    // Who still needs this gateway while the window closes: see GatewayCloseWatch.
    void keepWhile(std::function<bool()> used) { closeWatch_.stillUsed = std::move(used); }

    ~HorizonGoldGateway() override {
        disconnect(&probe_, nullptr, this, nullptr);
        if (probe_.state() != QProcess::NotRunning) {
            probe_.kill();
            probe_.waitForFinished(500);
        }
        stop();
        if (process_.state() != QProcess::NotRunning && !process_.waitForFinished(1500)) {
            process_.kill();
            process_.waitForFinished(500);
        }
    }

private:
    // How often the node is looked at: the miner waits for this gateway as soon as the node answers.
    static constexpr int WaitingForCoreMs = 500, RunningMs = 2500;

    // A first start of the engine can be slow (unpacking, antivirus scan). A probe that fails or runs
    // out of time is tried again, so a slow computer does not stay without its own gateway until
    // Horizon restarts (plan 81: on an issuer-free chain the miner waits for that gateway).
    void startProbe() {
        const int run = ++probeRun_;
        probe_.start();
        QTimer::singleShot(GoldGatewayProbeTimeoutMs, &probe_, [this, run] {
            if (run == probeRun_ && probe_.state() != QProcess::NotRunning) probe_.kill();
        });
    }

    void probeAgainLater() {
        QTimer::singleShot(GoldGatewayProbeRetryMs, this, [this] {
            if (!ownedWorkSupported_ && probe_.state() == QProcess::NotRunning) startProbe();
        });
    }

    // A start that fails leaves its reason in the flight log (audit S1, 8 Dec 2026): before, the state
    // stayed "waiting_for_core" with no cause, which hid the missing folder until a Sandbox run.
    // The user's home folder is never written there.
    void noteStartFailure(QString reason) {
        reason.replace(QDir::homePath(), QStringLiteral("~"));
        reason.replace(QDir::toNativeSeparators(QDir::homePath()), QStringLiteral("~"));
        window_->setProperty("pgn_gold_gateway_exit", QJsonObject{{"failed_to_start", true}, {"reason", reason.left(200)},
            {"utc", QDateTime::currentDateTimeUtc().toString(Qt::ISODate)}, {"quick_exits", quickExits_},
            {"retry_in_ms", std::max<qint64>(0, retryAtMs_ - clock_.elapsed())}});
    }

    void noteQuickExit() {
        quickExits_ = std::min(quickExits_ + 1, 1000);
        retryAtMs_ = clock_.elapsed() + goldGatewayRetryDelayMs(quickExits_);
    }

    void rollLog() const {
        const QString log = QDir(directory_).filePath("gateway.log");
        if (QFileInfo(log).size() > 10LL * 1024 * 1024) {
            QFile::remove(log + ".1");
            QFile::rename(log, log + ".1");
        }
    }

    static bool regular(const QString& path, qint64 limit) {
        const QFileInfo info(path);
        return info.isFile() && !info.isSymLink() && !info.isJunction() && info.size() > 0 && info.size() <= limit;
    }

    std::optional<QStringList> launchArguments() const {
        const QFileInfo profile(QDir(directory_).filePath("serve.json"));
        const auto config = readGoldHostConfig(directory_, genesis_);
        const bool provision = !profile.exists() && !profile.isSymLink() && !profile.isJunction();
        if (provision && !ownedWorkSupported_) return {};
        if (!provision && (config.isEmpty() || !regular(cert_, 65536) || !regular(key_, 65536))) return {};
        const auto port = provision ? GoldGatewayOwnedPort : config.value("port").toInt();
        const auto workers = config.value("workers").toInt(16);
        if (port < 1 || port > 65535 || workers < 1 || workers > 64) return {};
        QStringList arguments{"--serve-gold", "--owned", "--genesis", genesis_, "--state-root", directory_,
                              "--tls-cert", cert_, "--tls-key", key_, "--port", QString::number(port),
                              "--workers", QString::number(workers)};
        if (protectedWorkSupported_ && !protectedState_.isEmpty())
            arguments += {"--protected-work-state", protectedState_};
        if (provision) {
            arguments.append("--provision-owned-work");
            return arguments;
        }
        const auto authority = config.value("public_authority");
        if (!authority.isUndefined()) {
            if (!authority.isString() || authority.toString().isEmpty() || authority.toString().size() > 259) return {};
            arguments += {"--public-authority", authority.toString()};
        }
        const auto peerListener = config.value("peer_listener");
        if (!peerListener.isUndefined()) {
            if (!peerListener.isBool() || (peerListener.toBool() && authority.isUndefined())) return {};
            if (peerListener.toBool() && ownedWorkSupported_) arguments.append("--peer-listener");
        }
        const auto features = goldGatewayFeatureArguments(config);
        if (!features) return {};
        return arguments + *features;
    }

    void refresh() {
        if (!probeComplete_) return;
        // An update closes like the user does: a ticket in hand still sends its report through this gateway.
        const bool updating = window_->property("pgn_update_shutdown").toBool();
        if (!wallet_ || (updating && !closeWatch_.used()) || closeWatch_.leaving()) {
            stop();
            return;
        }
        if (updating || closeWatch_.closing()) return;  // the miner is finishing: the gateway stays as it is
        const QPointer<HorizonGoldGateway> owner(this);
        ui::readWalletLocalConnection(wallet_, [owner](QJsonObject binding, QString error) {
            if (!owner || owner->closeWatch_.closing()) return;
            const auto cookie = binding.value("cookie_file").toString();
            const auto port = binding.value("rpc_port").toInt();
            const bool answered = error.isEmpty() && binding.value("schema") == "PGN_CORE_LOCAL_CONNECTION_V1" &&
                binding.value("genesis") == owner->genesis_ && port >= 1 && port <= 65535 && regular(cookie, 4096);
            const bool tooLong = owner->silence_.tooLong(answered, owner->clock_.elapsed());
            if (!answered) {
                if (tooLong) owner->stop();
                return;
            }
            if (owner->process_.state() != QProcess::NotRunning) {
                if (owner->binding_ != binding) owner->stop();
                return;
            }
            if (owner->clock_.elapsed() < owner->retryAtMs_) return;
            const auto arguments = owner->launchArguments();
            if (!arguments) {  // a computer without its own gateway: nothing waits for it
                owner->timer_.setInterval(RunningMs);
                return;
            }
            if (!prepareGoldGatewayDirectory(owner->directory_)) {
                owner->noteQuickExit();
                owner->noteStartFailure(QStringLiteral("The gateway folder could not be created"));
                return;
            }
            owner->process_.setArguments(*arguments + QStringList{"--rpc-port", QString::number(port), "--cookie", cookie});
            owner->binding_ = std::move(binding);
            owner->rollLog();
            owner->process_.start();
        });
    }

    void stop() {
        if (process_.state() == QProcess::NotRunning || binding_.isEmpty()) return;
        binding_ = {};
        stopRequested_ = true;
        process_.write("stop\n");
        process_.closeWriteChannel();
    }

    QWidget* window_;
    QPointer<QWidget> wallet_;
    QString directory_, genesis_, protectedState_, cert_, key_;
    QJsonObject binding_;
    QProcess process_;
    QProcess probe_;
    bool probeComplete_ = false, ownedWorkSupported_ = false, protectedWorkSupported_ = false;
    int probeRun_ = 0;
    bool stopRequested_ = false;
    int quickExits_ = 0;
    qint64 retryAtMs_ = 0;
    GoldGatewayCoreSilence silence_;
    QElapsedTimer clock_, running_;
    QTimer timer_;
    GatewayCloseWatch closeWatch_{window_, [this] { refresh(); }};
};

} // namespace pgn::app
