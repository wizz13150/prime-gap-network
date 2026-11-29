#pragma once

#include "app/horizon_gold_host_config.h"
#include "ui/wallet_core_view.h"
#include <QDir>
#include <QFileInfo>
#include <QPointer>
#include <QProcess>
#include <QTimer>
#include <QWidget>

namespace pgn::app {

class HorizonGoldGateway final : public QObject {
public:
    HorizonGoldGateway(QWidget* window, QWidget* wallet, const QString& root,
                       const QString& directory, const QString& genesis)
        : QObject(window), window_(window), wallet_(wallet), directory_(directory), genesis_(genesis) {
        const QDir configRoot(directory_);
        cert_ = configRoot.filePath("gateway-cert.pem");
        key_ = configRoot.filePath("gateway-key.pem");
        if (!regular(cert_, 65536) || !regular(key_, 65536)) return;
        const auto config = readGoldHostConfig(directory_, genesis_);
        const auto port = config.value("port").toInt();
        const auto workers = config.value("workers").toInt(16);
        if (port < 1 || port > 65535 || workers < 1 || workers > 64) return;

        const auto worker = QDir(root).filePath(QStringLiteral("EngineRuntime/light/pgn-light-worker"
#ifdef Q_OS_WIN
            ".exe"
#endif
        ));
        if (!QFileInfo(worker).isExecutable()) return;
        process_.setProgram(worker);
        arguments_ = {"--serve-gold", "--owned", "--genesis", genesis_, "--state-root", directory_,
                      "--tls-cert", cert_, "--tls-key", key_, "--port", QString::number(port),
                      "--workers", QString::number(workers)};
        const auto authority = config.value("public_authority");
        if (!authority.isUndefined()) {
            if (!authority.isString() || authority.toString().isEmpty() || authority.toString().size() > 259) return;
            arguments_ += {"--public-authority", authority.toString()};
        }
        const auto features = goldGatewayFeatureArguments(config);
        if (!features) return;
        arguments_ += *features;
        window_->setProperty("pgn_gold_gateway_state", "waiting_for_core");
        timer_.setInterval(2500);
        connect(&timer_, &QTimer::timeout, this, [this] { refresh(); });
        connect(&process_, &QProcess::started, this, [this] {
            window_->setProperty("pgn_gold_gateway_state", "running");
        });
        connect(&process_, &QProcess::finished, this, [this] {
            binding_ = {};
            window_->setProperty("pgn_gold_gateway_state", "waiting_for_core");
        });
        process_.setStandardOutputFile(QProcess::nullDevice());
        process_.setStandardErrorFile(QProcess::nullDevice());
        timer_.start();
        QTimer::singleShot(0, this, [this] { refresh(); });
    }

    ~HorizonGoldGateway() override {
        stop();
        if (process_.state() != QProcess::NotRunning && !process_.waitForFinished(1500)) {
            process_.kill();
            process_.waitForFinished(500);
        }
    }

private:
    static bool regular(const QString& path, qint64 limit) {
        const QFileInfo info(path);
        return info.isFile() && !info.isSymLink() && !info.isJunction() && info.size() > 0 && info.size() <= limit;
    }

    void refresh() {
        if (!wallet_ || window_->property("pgn_update_shutdown").toBool() || window_->property("pgn_closing").toBool()) {
            stop();
            return;
        }
        const QPointer<HorizonGoldGateway> owner(this);
        ui::readWalletLocalConnection(wallet_, [owner](QJsonObject binding, QString error) {
            if (!owner) return;
            const auto cookie = binding.value("cookie_file").toString();
            const auto port = binding.value("rpc_port").toInt();
            if (!error.isEmpty() || binding.value("schema") != "PGN_CORE_LOCAL_CONNECTION_V1" ||
                binding.value("genesis") != owner->genesis_ || port < 1 || port > 65535 || !regular(cookie, 4096)) {
                owner->stop();
                return;
            }
            if (owner->process_.state() != QProcess::NotRunning) {
                if (owner->binding_ != binding) owner->stop();
                return;
            }
            owner->process_.setArguments(owner->arguments_ + QStringList{"--rpc-port", QString::number(port), "--cookie", cookie});
            owner->binding_ = std::move(binding);
            owner->process_.start();
        });
    }

    void stop() {
        if (process_.state() == QProcess::NotRunning || binding_.isEmpty()) return;
        binding_ = {};
        process_.write("stop\n");
        process_.closeWriteChannel();
    }

    QWidget* window_;
    QPointer<QWidget> wallet_;
    QString directory_, genesis_, cert_, key_;
    QStringList arguments_;
    QJsonObject binding_;
    QProcess process_;
    QTimer timer_;
};

} // namespace pgn::app
