#pragma once

#include "app/horizon_c3_executor.h"
#include "mining/network_controller_recovery.h"
#include "mining/worker_control_arguments.h"
#include "ui/gateway_exchange_window.h"
#include "ui/mining_attention_status.h"
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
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
#include <QTimer>
#include <algorithm>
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
    if (source.value("retrying").toBool()) failure.insert("retrying", true);
    const auto http = source.value("work_observation").toObject().value("http_status");
    if (http.isDouble()) failure.insert("http_status", http.toInt());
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
        : QObject(parent), m_state(state), m_remote(remote.has_value()), m_toggle(toggle), m_summary(summary), m_nextEnvironment(environment)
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
                // A timed exchange with a full node is a measure, not a step of the miner.
                if (packet.contains(QStringLiteral("gateway_exchange"))) {
                    const auto exchange = pgn::ui::gatewayExchangeFrom(packet.value(QStringLiteral("gateway_exchange")).toObject());
                    if (exchange && onGatewayExchange) onGatewayExchange(*exchange);
                    continue;
                }
                if (m_recovery && packet.value(QStringLiteral("phase")) == QStringLiteral("computing"))
                    m_recovery->phase(QStringLiteral("Searching"), true);
                if (onDiagnostic) onDiagnostic(QStringLiteral("packet"), packet);
                const auto message = packet.value(QStringLiteral("message")).toString();
                if (!message.isEmpty() && message.size() <= 256 && !m_stopping && !m_draining) m_summary->setText(message);
                if (packet.contains(QStringLiteral("phase"))) m_progressUtc = QDateTime::currentDateTimeUtc();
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
            if (error != QProcess::FailedToStart) return;
            if (m_requested && !m_stopping) restartLater(startProblem());
            else finish(QStringLiteral("Light Miner could not start"));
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
            if (clean) {
                finish(m_stopping ? QStringLiteral("Light Miner stopped")
                       : m_draining ? QStringLiteral("Light Miner stopped after its ticket") : detail);
                return;
            }
            const auto problem = exitProblem(detail, code, status);
            // A miner asked to stop after its ticket is never restarted, whatever its end.
            if (m_requested && !m_stopping && !m_draining && !(code == 255 && refusedSsh(m_stderr))) restartLater(problem);
            else finish(failurePrefix() + problem);
        });
        m_restart.setSingleShot(true);
        connect(&m_restart, &QTimer::timeout, this, [this] {
            // A temporary guard (closing, update, GPU lent) delays the restart; it never cancels it.
            if (canReconnect && !canReconnect()) m_restart.start(firstRestartMs);
            else restartNow();
        });
        m_countdown.setInterval(1000);
        connect(&m_countdown, &QTimer::timeout, this, [this] {
            if (!restarting()) m_countdown.stop();
            else showCountdown();
        });
        m_watch.setInterval(3000);
        connect(&m_watch, &QTimer::timeout, this, [this] { showWait(); });
        if (remote && m_process.arguments() != remote->arguments) {
            // The worker's process-exit handler classifies the exit before the
            // shared recovery controller decides whether to reopen transport.
            m_recovery = std::make_unique<pgn::mining::NetworkControllerRecovery>(&m_process);
            m_recovery->onWaiting = [this](int delay) {
                m_reconnecting = true;
                if (onDiagnostic) onDiagnostic(QStringLiteral("reconnecting"), {{"delay_ms", delay}});
                m_problem = pgn::ui::miningLinkProblem(linkName, QString::fromUtf8(m_stderr));
                m_summary->setText(QStringLiteral("%1 · retrying in %2 s").arg(m_problem).arg((delay + 999) / 1000));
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
    bool draining() const { return m_draining; }
    bool requested() const { return m_requested; }
    bool reconnecting() const { return m_reconnecting; }
    bool restarting() const { return m_restart.isActive(); }
    bool preparing() const { return m_preparing; }

    void setNextEnvironment(const QProcessEnvironment& environment)
    {
        if (!running()) m_nextEnvironment = environment;
    }

    bool start()
    {
        // ON while it stops after its ticket: refused, so the OFF intent stays true (Fable audit 2, finding 5).
        if (running()) return !m_stopping && !m_draining;
        if (restarting()) return restartNow();
        if (m_reconnecting) return true;
        m_failures = 0;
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

    // Off menu, "Stop after the current ticket" (19 Dec 2026): the worker finishes and publishes the ticket in
    // hand, computes the audits it already took, takes nothing new, then ends by itself. "Stop now" stays available.
    // True only when the request reached the worker: a remote or recovering miner has no drain (Fable audit, B4).
    bool canDrain() const { return !m_remote && !m_recovery && !m_reconnecting && running() && !m_stopping; }
    bool requestDrain()
    {
        if (!canDrain()) return false;
        if (m_draining) return true;
        if (m_process.write("drain\n") != 6) return false;
        m_draining = true;
        if (onDiagnostic) onDiagnostic(QStringLiteral("drain_requested"), {});
        m_summary->setText(QStringLiteral("Stopping after the current ticket"));
        return true;
    }

    // While the user keeps mining ON, an unexpected end only pauses it. The delay
    // doubles up to a minute and starts over after a run that lasted.
    int firstRestartMs{2000};
    int longestRestartMs{60000};
    int lastingRunMs{120000};
    // How often a miner waiting for its own node looks again.
    int preparingCheckMs{3000};

    // The name of the other computer when the miner runs there.
    QString linkName;

    std::function<void()> onFinished;
    // Adjusts the launch environment. A non-empty answer means "not yet": the worker waits and tries again.
    std::function<QString(QProcessEnvironment&)> beforeLaunch;
    std::function<void()> onStarted;
    std::function<void()> onStopping;
    std::function<void(int)> onReconnecting;
    std::function<void()> onMessage; // The summary changed without a packet.
    std::function<bool()> canReconnect;
    std::function<void(const QJsonObject&)> onObservation;
    // Each exchange of the miner with a full node, timed where the miner waited for it.
    std::function<void(const pgn::ui::GatewayExchange&)> onGatewayExchange;
    // Process events and packets for the history of the Diagnostics page.
    std::function<void(const QString&, const QJsonObject&)> onDiagnostic;

private:
    static QString failurePrefix() { return QStringLiteral("Light Miner needs attention · "); }

    static bool refusedSsh(const QByteArray& stderrTail)
    {
        const auto message = stderrTail.toLower();
        return message.contains("permission denied") || message.contains("host key verification failed") ||
               message.contains("remote host identification has changed");
    }

    static bool interruptedSsh(const QByteArray& stderrTail)
    {
        const auto message = stderrTail.toLower();
        if (refusedSsh(message)) return false;
        for (const auto* reason : {"connection timed out", "connection refused", "connection reset",
                                   "connection closed", "broken pipe", "no route to host",
                                   "network is unreachable", "not responding"}) {
            if (message.contains(reason)) return true;
        }
        return false;
    }

    QString startProblem() const
    {
        if (m_remote) return pgn::ui::miningLinkProblem(linkName, QStringLiteral("could not start"));
        return QFileInfo(m_process.program()).isFile() ? QStringLiteral("Miner could not start") : QStringLiteral("Miner file missing");
    }

    // The GPU engine writes why it stopped in its own log.
    QString engineProblem() const
    {
        QFile log(QDir(m_state).filePath(QStringLiteral("native-worker.log")));
        if (QFileInfo(log).lastModified().toUTC() < m_launchUtc || !log.open(QIODevice::ReadOnly)) return {};
        log.seek(std::max<qint64>(0, log.size() - 16384));
        QString reason;
        for (const auto& line : log.readAll().split('\n')) {
            const auto event = QJsonDocument::fromJson(line).object();
            if (event.value(QStringLiteral("type")) == QStringLiteral("error")) reason = event.value(QStringLiteral("message")).toString();
            else if (line.contains("MemoryError") || line.toLower().contains("out of memory")) reason = QString::fromUtf8(line);
        }
        if (reason.isEmpty()) return {};
        const auto name = pgn::ui::miningProblem(reason);
        return reason.simplified().startsWith(name.left(40)) ? QStringLiteral("GPU engine: ") + name.left(56) : name;
    }

    QString exitProblem(const QString& message, int code, QProcess::ExitStatus status) const
    {
        using pgn::ui::miningProblem;
        if (message.startsWith(failurePrefix())) {
            const auto detail = message.mid(failurePrefix().size());
            if (detail == QStringLiteral("CalledProcessError")) {
                const auto reason = m_remote ? QString{} : engineProblem();
                return reason.isEmpty() ? QStringLiteral("GPU engine crashed") : reason;
            }
            const auto failure = m_remote ? QJsonObject{} : readLightWorkerFailure(m_state);
            if (failure.value("type") == detail && failure.contains("errno")) {
                const auto precise = miningProblem(QStringLiteral("errno %1").arg(failure.value("errno").toInt()));
                if (!precise.startsWith(QStringLiteral("errno"))) return precise;
            }
            return miningProblem(detail);
        }
        const auto errors = QString::fromUtf8(m_stderr);
        if (errors.contains(QStringLiteral("MemoryError"))) return QStringLiteral("Out of memory");
        if (m_remote) return pgn::ui::miningLinkProblem(linkName, errors);
        if (status == QProcess::CrashExit) {
            const auto number = QStringLiteral("0x%1").arg(quint32(code), 8, 16, QLatin1Char('0')).toUpper().replace('X', 'x');
            const auto precise = miningProblem(number);
            return precise == number ? QStringLiteral("Miner crashed (%1)").arg(number) : precise;
        }
        static const QRegularExpression raised("^([A-Za-z_][A-Za-z0-9_.]*(?:Error|Exception))\\b", QRegularExpression::MultilineOption);
        const auto match = raised.match(errors);
        return match.hasMatch() ? miningProblem(match.captured(1).section('.', -1)) : QStringLiteral("Miner stopped (code %1)").arg(code);
    }

    void showCountdown()
    {
        const int seconds = std::max(1, (m_restart.remainingTime() + 500) / 1000);
        m_summary->setText(QStringLiteral("%1 · retrying in %2 s").arg(m_problem).arg(seconds) +
                           (m_failures > 1 ? QStringLiteral(" (%1)").arg(m_failures) : QString{}));
        if (onMessage) onMessage();
    }

    // The worker retries a gateway without a word; it only leaves a note on the disk.
    void showWait()
    {
        if (m_remote || !running() || m_stopping) return;
        const auto failure = readLightWorkerFailure(m_state);
        if (!failure.value("retrying").toBool()) return;
        const auto recorded = QDateTime::fromString(failure.value("recorded_utc").toString(), Qt::ISODateWithMs);
        if (!recorded.isValid() || recorded <= m_progressUtc) return;
        const auto text = QStringLiteral("Waiting for a Gold ticket · ") + (failure.contains("http_status") ?
            QStringLiteral("HTTP %1").arg(failure.value("http_status").toInt()) : failure.value("type").toString());
        if (m_summary->text() == text) return;
        m_summary->setText(text);
        if (onMessage) onMessage();
    }

    // This node is still preparing what its miner needs (plan 81: its own gateway). That is no failure:
    // Horizon looks again at a fixed short interval, without counting a failure or a reconnection.
    // The ON request stands, so OFF ends the wait like any other.
    void waitForNode(const QString& reason)
    {
        const bool first = !m_preparing;
        m_requested = true;
        m_reconnecting = true;
        m_preparing = true;
        const QSignalBlocker blocked(m_toggle);
        m_toggle->setChecked(true);
        m_toggle->setText(QStringLiteral("Stop Light Miner"));
        // A failure countdown from before the wait must not write over it.
        m_countdown.stop();
        m_restart.start(preparingCheckMs);
        if (m_summary->text() != reason) {
            m_summary->setText(reason);
            if (onMessage) onMessage();
        }
        // A zero delay tells the card the ON request stands without counting a reconnection.
        if (first && onReconnecting) onReconnecting(0);
    }

    void restartLater(const QString& problem)
    {
        m_preparing = false;
        if (m_recovery) m_recovery->close();
        if (m_run.isValid() && m_run.elapsed() >= lastingRunMs) m_failures = 0;
        m_run.invalidate();
        const int delay = int(std::min<qint64>(longestRestartMs, qint64(firstRestartMs) << std::min(m_failures++, 16)));
        m_reconnecting = true;
        m_problem = problem;
        m_restart.start(delay);
        m_countdown.start();
        showCountdown();
        if (onDiagnostic) onDiagnostic(QStringLiteral("reconnecting"), {{"delay_ms", delay}});
        if (onReconnecting) onReconnecting(delay);
    }

    bool restartNow()
    {
        m_restart.stop();
        if (m_recovery) m_recovery->intent(true);
        if (!launch()) restartLater(startProblem());
        return true;
    }

    bool launch()
    {
        if (!configured() || !QDir().mkpath(m_state)) return false;
        auto environment = m_nextEnvironment;
        if (beforeLaunch) {
            const auto wait = beforeLaunch(environment);
            if (!wait.isEmpty()) {
                waitForNode(wait);
                return true;
            }
        }
        m_process.setProcessEnvironment(environment);
        m_requested = true;
        m_reconnecting = false;
        m_preparing = false;
        m_stderr.clear();
        discardLine_ = false;
        const QSignalBlocker blocked(m_toggle);
        m_toggle->setChecked(true);
        m_toggle->setText(QStringLiteral("Stop Light Miner"));
        m_summary->setText(QStringLiteral("Starting Light Miner"));
        if (onStarted) onStarted();
        if (m_recovery) m_recovery->launching();
        if (onDiagnostic) onDiagnostic(QStringLiteral("launched"), {{"program", QFileInfo(m_process.program()).fileName()}});
        m_run.start();
        m_launchUtc = m_progressUtc = QDateTime::currentDateTimeUtc();
        m_watch.start();
        m_process.start();
        return true;
    }

    void finish(const QString& message)
    {
        if (m_recovery) m_recovery->close();
        m_restart.stop();
        m_requested = false;
        m_reconnecting = false;
        m_preparing = false;
        const QSignalBlocker blocked(m_toggle);
        m_toggle->setChecked(false);
        m_toggle->setEnabled(true);
        m_toggle->setText(QStringLiteral("Start mining"));
        m_summary->setText(message);
        m_stopping = false;
        m_draining = false;
        if (onFinished) onFinished();
    }

    QString m_state;
    bool m_remote;
    QPushButton* m_toggle;
    QLabel* m_summary;
    QProcessEnvironment m_nextEnvironment;
    QProcess m_process;
    QByteArray m_stderr;
    QTimer m_restart, m_countdown, m_watch;
    QElapsedTimer m_run;
    QDateTime m_launchUtc, m_progressUtc;
    QString m_problem;
    int m_failures{0};
    bool discardLine_{false};
    bool m_stopping{false};
    bool m_draining{false};
    bool m_requested{false};
    bool m_reconnecting{false};
    bool m_preparing{false};
    std::unique_ptr<pgn::mining::NetworkControllerRecovery> m_recovery;
};

} // namespace pgn::app
