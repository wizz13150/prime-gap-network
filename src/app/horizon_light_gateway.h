#pragma once

#include "app/gateway_close_watch.h"
#include "app/horizon_gold_host_config.h"
#include "app/horizon_light_configuration.h"
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QTimer>
#include <QWidget>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

namespace pgn::app {

// The Light Miner's own gateway on this computer (pgn-light-worker --serve-light). It finds a full node on
// the peer-to-peer network, as a node does, and passes it the questions of the miner, the wallet and the
// pages. Horizon gives it no address: only the packaged Core, which knows the network's first contacts, and
// the address book of the full node this computer ran before, if any. Horizon keeps it running.
class HorizonLightGateway final : public QObject {
public:
    HorizonLightGateway(QWidget* window, const QString& root, const QString& directory, const QString& genesis,
                        const QString& coreRoot, const QString& nodeDirectory, const QString& protectedState)
        : QObject(window), window_(window), directory_(directory), genesis_(genesis) {
#ifdef Q_OS_WIN
        const QString suffix = QStringLiteral(".exe");
#else
        const QString suffix;
#endif
        // Read again only when a full node has answered in this session: the port may have changed.
        const int port = lightGatewayPort(directory_, genesis_);
        QFile::remove(QDir(directory_).filePath("light.json"));
        arguments_ = {"--serve-light", "--genesis", genesis_, "--state-root", QDir(directory_).absolutePath(),
                      "--core", QDir(coreRoot).absoluteFilePath("Core/pgn-core" + suffix),
                      "--peers-file", QDir(nodeDirectory).absoluteFilePath("testnet/peers.dat"),
                      "--protected-work-state", QDir(protectedState).absolutePath()};
        if (port) arguments_ += {"--port", QString::number(port)};
        process_.setProgram(QDir(root).filePath("EngineRuntime/light/pgn-light-worker" + suffix));
#ifdef Q_OS_WIN
        process_.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* launch) {
            launch->flags |= CREATE_NO_WINDOW;
        });
#endif
        process_.setProcessChannelMode(QProcess::MergedChannels);
        process_.setStandardOutputFile(QDir(directory_).filePath("gateway.log"), QIODevice::Append);
        again_.setSingleShot(true);
        connect(&again_, &QTimer::timeout, this, [this] { start(); });
        connect(&process_, &QProcess::started, this, [this] { note("running"); });
        connect(&process_, &QProcess::finished, this, [this] {
            stopRequested_ = false;
            if (closeWatch_.leaving()) return;
            startLater(running_.isValid() && running_.elapsed() >= GoldGatewayStableRunMs);
        });
        connect(&process_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart) startLater(false);
        });
        start();
    }

    // Who still needs this gateway while the window closes: see GatewayCloseWatch.
    void keepWhile(std::function<bool()> used) { closeWatch_.stillUsed = std::move(used); }

    ~HorizonLightGateway() override {
        disconnect(&process_, nullptr, this, nullptr);
        if (process_.state() == QProcess::NotRunning) return;
        stop();
        if (!process_.waitForFinished(1500)) {
            process_.kill();
            process_.waitForFinished(500);
        }
    }

private:
    void note(const char* state) { window_->setProperty("pgn_light_gateway_state", state); }

    void stop() {
        if (process_.state() == QProcess::NotRunning || stopRequested_) return;
        stopRequested_ = true;
        process_.write("stop\n");
        process_.closeWriteChannel();
    }

    void start() {
        if (closeWatch_.leaving()) return;
        if (!prepareGoldGatewayDirectory(directory_)) {
            startLater(false);
            return;
        }
        const QString log = QDir(directory_).filePath("gateway.log");
        if (QFileInfo(log).size() > 10LL * 1024 * 1024) {
            QFile::remove(log + ".1");
            QFile::rename(log, log + ".1");
        }
        // The same port after an unexpected end: Horizon and the miner already know it.
        if (const int port = lightGatewayPort(directory_, genesis_); port && !arguments_.contains("--port"))
            arguments_ += {"--port", QString::number(port)};
        process_.setArguments(arguments_);
        running_.start();
        process_.start();
    }

    void startLater(bool lasted) {
        quickExits_ = lasted ? 0 : std::min(quickExits_ + 1, 1000);
        note("restarting");
        again_.start(int(std::max<qint64>(500, goldGatewayRetryDelayMs(quickExits_))));
    }

    QWidget* window_;
    QString directory_, genesis_;
    QStringList arguments_;
    QProcess process_;
    QTimer again_;
    QElapsedTimer running_;
    int quickExits_ = 0;
    bool stopRequested_ = false;
    GatewayCloseWatch closeWatch_{window_, [this] { stop(); }, [this] {
        // The close was given up. A gateway still stopping comes back when it has ended.
        if (process_.state() == QProcess::NotRunning && !again_.isActive()) start();
    }};
};

} // namespace pgn::app
