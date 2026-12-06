#pragma once

#include "app/horizon_c3_executor.h"
#include "mining/network_controller_recovery.h"
#include "mining/worker_control_arguments.h"
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QSignalBlocker>
#include <functional>
#include <memory>

namespace pgn::app {

inline QJsonObject readLightWorkerFailure(const QString& state)
{
    const auto path = QDir(state).filePath("supervisor/last-worker-failure.json");
    const QFileInfo info(path);
    if (!info.isFile() || info.isSymLink() || info.size() > 4096) return {};
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return {};
    const auto source = QJsonDocument::fromJson(file.read(4097)).object();
    const auto type = source.value("type").toString();
    static const QRegularExpression identifier("^[A-Za-z_][A-Za-z0-9_]{0,63}$");
    static const QRegularExpression module("^[A-Za-z_][A-Za-z0-9_]{0,63}\\.py$");
    if (!identifier.match(type).hasMatch()) return {};
    QJsonObject failure{{"type", type}, {"recorded_utc", info.lastModified().toUTC().toString(Qt::ISODateWithMs)}};
    for (const auto* field : {"errno", "winerror", "returncode"}) {
        const auto value = source.value(field);
        if (value.isDouble()) failure.insert(field, value.toInt());
    }
    QJsonArray frames;
    for (const auto& entry : source.value("frames").toArray()) {
        if (frames.size() == 8) break;
        const auto frame = entry.toObject();
        const auto file = frame.value("file").toString();
        const auto function = frame.value("function").toString();
        const int line = frame.value("line").toInt();
        if (module.match(file).hasMatch() && identifier.match(function).hasMatch() && line > 0)
            frames.append(QJsonObject{{"file", file}, {"function", function}, {"line", line}});
    }
    failure.insert("frames", frames);
    return failure;
}

class HorizonLightWorker final : public QObject
{
public:
    HorizonLightWorker(QObject* parent, const QString& root, const QString& state, const QString& genesis,
                       QPushButton* toggle, QLabel* summary, const QProcessEnvironment& environment,
                       const std::optional<HorizonC3Command>& remote)
        : QObject(parent), m_state(state), m_toggle(toggle), m_summary(summary), m_nextEnvironment(environment)
    {
        const auto program = QDir(root).filePath(QStringLiteral("EngineRuntime/light/pgn-light-worker"
#ifdef Q_OS_WIN
                                                               ".exe"
#endif
                                                               ));
        if (remote) {
            m_process.setProgram(remote->program);
            m_process.setArguments(pgn::mining::workerControlArguments(remote->program, remote->arguments));
        } else {
            if (!QFileInfo(program).isFile() || !QFileInfo(program).isExecutable()) return;
            m_process.setProgram(program);
            m_process.setArguments({QStringLiteral("--state-root"), m_state, QStringLiteral("--genesis"), genesis,
                                    QStringLiteral("--bundle"), QDir(root).filePath(QStringLiteral("EngineRuntime"))});
        }
        toggle->show();
        summary->setText(QStringLiteral("Light Miner ready to start"));
        summary->show();
        connect(toggle, &QPushButton::toggled, this, [this](bool requested) {
            if (requested && !start()) finish(QStringLiteral("Light Miner could not start"));
            if (!requested) requestStop();
        });
        connect(&m_process, &QProcess::readyReadStandardOutput, this, [this] {
            constexpr qint64 packetLimit = 32768;
            while (m_process.canReadLine()) {
                const auto line = m_process.readLine(packetLimit + 1);
                if (discardLine_) {
                    discardLine_ = !line.endsWith('\n');
                    continue;
                }
                if (!line.endsWith('\n')) {
                    discardLine_ = true;
                    continue;
                }
                const auto packet = QJsonDocument::fromJson(line).object();
                if (packet.value(QStringLiteral("schema")) != QStringLiteral("PGN_LIGHT_WORKER_V1")) continue;
                if (m_recovery && packet.value(QStringLiteral("phase")) == QStringLiteral("computing"))
                    m_recovery->phase(QStringLiteral("Searching"), true);
                if (onDiagnostic) onDiagnostic(QStringLiteral("packet"), packet);
                const auto message = packet.value(QStringLiteral("message")).toString();
                if (!message.isEmpty() && message.size() <= 256 && !m_stopping) m_summary->setText(message);
                if (onObservation) onObservation(packet);
            }
            if (m_process.bytesAvailable() > packetLimit) {
                discardLine_ = true;
                m_process.readAllStandardOutput();
            }
        });
        connect(&m_process, &QProcess::readyReadStandardError, this, [this] {
            m_stderr = (m_stderr + m_process.readAllStandardError()).right(4096);
        });
        connect(&m_process, &QProcess::started, this, [this] {
            if (onDiagnostic) onDiagnostic(QStringLiteral("started"), {{"pid", m_process.processId()}});
        });
        connect(&m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
            if (onDiagnostic) onDiagnostic(QStringLiteral("process_error"), {{"error", int(error)}, {"text", m_process.errorString()}});
            if (error == QProcess::FailedToStart) finish(QStringLiteral("Light Miner could not start"));
        });
        connect(&m_process, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
                [this](int code, QProcess::ExitStatus status) {
            m_stderr = (m_stderr + m_process.readAllStandardError()).right(4096);
            if (onDiagnostic) onDiagnostic(QStringLiteral("exited"), {{"code", code}, {"crashed", status == QProcess::CrashExit},
                {"asked_to_stop", m_stopping}, {"stderr", QString::fromUtf8(m_stderr.right(1500))}});
            if (m_recovery && m_requested && !m_stopping &&
                status == QProcess::NormalExit && code == 255 && interruptedSsh(m_stderr)) return;
            const bool clean = status == QProcess::NormalExit && code == 0;
            const auto detail = m_summary->text();
            const bool reportedFailure = detail.startsWith(QStringLiteral("Light Miner needs attention · "));
            finish(!clean && !reportedFailure ? QStringLiteral("Light Miner needs attention")
                          : clean && m_stopping ? QStringLiteral("Light Miner stopped") : detail);
        });
        if (remote && m_process.arguments() != remote->arguments) {
            // The worker's process-exit handler classifies the exit before the
            // shared recovery controller decides whether to reopen transport.
            m_recovery = std::make_unique<pgn::mining::NetworkControllerRecovery>(&m_process);
            m_recovery->onWaiting = [this](int delay) {
                m_reconnecting = true;
                if (onDiagnostic) onDiagnostic(QStringLiteral("reconnecting"), {{"delay_ms", delay}});
                m_summary->setText(QStringLiteral("Reconnecting to the paired GPU"));
                if (onReconnecting) onReconnecting(delay);
            };
            m_recovery->reconnect = [this](bool wanted) {
                if (wanted && !launch()) finish(QStringLiteral("Light Miner could not start"));
            };
            m_recovery->mayReconnect = [this] { return !canReconnect || canReconnect(); };
        }
    }

    bool configured() const { return !m_process.program().isEmpty(); }
    bool running() const { return m_process.state() != QProcess::NotRunning; }
    bool stopping() const { return m_stopping; }
    bool requested() const { return m_requested; }
    bool reconnecting() const { return m_reconnecting; }

    void setNextEnvironment(const QProcessEnvironment& environment)
    {
        if (!running()) m_nextEnvironment = environment;
    }

    bool start()
    {
        if (running()) return !m_stopping;
        if (m_reconnecting) return true;
        if (m_recovery) m_recovery->intent(true);
        return launch();
    }

    void requestStop(bool detachPairedGpu = false)
    {
        if (m_recovery) m_recovery->close();
        if (m_reconnecting) {
            finish(QStringLiteral("Light Miner stopped"));
            return;
        }
        if (!running() || m_stopping) return;
        m_requested = false;
        m_stopping = true;
        if (onDiagnostic) onDiagnostic(QStringLiteral("stop_requested"), {});
        m_toggle->setEnabled(false);
        m_summary->setText(QStringLiteral("Finishing the current Light Miner step"));
        if (onStopping) onStopping();
        const bool detach = detachPairedGpu &&
            QFileInfo(m_process.program()).completeBaseName().compare(QStringLiteral("pgn-paired-transport"), Qt::CaseInsensitive) == 0;
        m_process.write(detach ? "detach\n" : "stop\n");
    }

    std::function<void()> onFinished;
    std::function<void(QProcessEnvironment&)> beforeLaunch;
    std::function<void()> onStarted;
    std::function<void()> onStopping;
    std::function<void(int)> onReconnecting;
    std::function<bool()> canReconnect;
    std::function<void(const QJsonObject&)> onObservation;
    // Process events and packets for the history of the Diagnostics page.
    std::function<void(const QString&, const QJsonObject&)> onDiagnostic;

private:
    static bool interruptedSsh(const QByteArray& stderrTail)
    {
        const auto message = stderrTail.toLower();
        if (message.contains("permission denied") || message.contains("host key verification failed") ||
            message.contains("remote host identification has changed")) return false;
        for (const auto* reason : {"connection timed out", "connection refused", "connection reset",
                                   "connection closed", "broken pipe", "no route to host",
                                   "network is unreachable", "not responding"}) {
            if (message.contains(reason)) return true;
        }
        return false;
    }

    bool launch()
    {
        if (!configured() || !QDir().mkpath(m_state)) return false;
        auto environment = m_nextEnvironment;
        if (beforeLaunch) beforeLaunch(environment);
        m_process.setProcessEnvironment(environment);
        m_requested = true;
        m_reconnecting = false;
        m_stderr.clear();
        discardLine_ = false;
        const QSignalBlocker blocked(m_toggle);
        m_toggle->setChecked(true);
        m_toggle->setText(QStringLiteral("Stop Light Miner"));
        m_summary->setText(QStringLiteral("Starting Light Miner"));
        if (onStarted) onStarted();
        if (m_recovery) m_recovery->launching();
        if (onDiagnostic) onDiagnostic(QStringLiteral("launched"), {{"program", QFileInfo(m_process.program()).fileName()}});
        m_process.start();
        return true;
    }

    void finish(const QString& message)
    {
        if (m_recovery) m_recovery->close();
        m_requested = false;
        m_reconnecting = false;
        const QSignalBlocker blocked(m_toggle);
        m_toggle->setChecked(false);
        m_toggle->setEnabled(true);
        m_toggle->setText(QStringLiteral("Start mining"));
        m_summary->setText(message);
        m_stopping = false;
        if (onFinished) onFinished();
    }

    QString m_state;
    QPushButton* m_toggle;
    QLabel* m_summary;
    QProcessEnvironment m_nextEnvironment;
    QProcess m_process;
    QByteArray m_stderr;
    bool discardLine_{false};
    bool m_stopping{false};
    bool m_requested{false};
    bool m_reconnecting{false};
    std::unique_ptr<pgn::mining::NetworkControllerRecovery> m_recovery;
};

} // namespace pgn::app
