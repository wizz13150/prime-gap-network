#pragma once

#include "wallet/wallet_refusals.h"
#include "app/horizon_c3_executor.h"
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QObject>
#include <QProcess>
#include <QTimer>

#include <functional>
#include <utility>
#include <vector>

namespace pgn::app {

class HorizonLightWallet final : public QObject {
public:
    // "commitPayment" and "retryPayment" join to a failure what the wallet's program says it holds: {"pending": bool}, a
    // signed payment without an answer. Nothing is joined when the program stopped without a word.
    using Reply = std::function<void(QJsonValue, QString)>;
    // Adjusts the environment of each operation on this computer. An issuer-free full node
    // names its own gateway, which it provisions after Horizon starts (plan 81).
    std::function<void(QProcessEnvironment&)> prepareEnvironment;

    HorizonLightWallet(QObject* parent, const QString& root, const QString& state, const QString& genesis,
                       const QProcessEnvironment& environment,
                       const std::optional<HorizonC3Command>& paired = {})
        : QObject(parent), m_paired(paired.has_value()), m_state(state), m_environment(environment)
    {
        m_process.setProgram(QDir(root).filePath(QStringLiteral("EngineRuntime/light/pgn-light-worker"
#ifdef Q_OS_WIN
            ".exe"
#endif
        )));
        m_process.setProcessEnvironment(environment);
        m_process.setArguments({"--wallet", "--state-root", state, "--genesis", genesis, "--bundle",
                                QDir(root).filePath("EngineRuntime")});
        if (paired) {
            m_process.setProgram(paired->program);
            m_process.setArguments(paired->arguments);
        }
        connect(&m_process, &QProcess::started, this, [this] {
            m_process.write(m_message);
            m_process.closeWriteChannel();
            m_message.clear();
        });
        connect(&m_process, &QProcess::readyReadStandardError, this, [this] { m_process.readAllStandardError(); });
        connect(&m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart) finish({{"pending", false}}, tr("Could not start the protected wallet provider."));
        });
        connect(&m_process, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
                [this](int, QProcess::ExitStatus exit) {
            const auto bytes = m_process.readAllStandardOutput();
            const auto result = QJsonDocument::fromJson(bytes).object();
            if (bytes.size() > 32768 || exit != QProcess::NormalExit ||
                result.value("schema") != "PGN_LIGHT_WALLET_RESULT_V1") {
                finish({}, tr("The wallet operation was interrupted."));
                return;
            }
            finish(result, result.value("error").toString());
        });
    }

    bool busy() const { return !m_operation.isEmpty(); }
    void observeHead(const QString& tip)
    {
        if (m_paired || tip.isEmpty() || tip == m_observedHead || afterIdle) return;
        const auto vault = QDir(m_state).filePath(QStringLiteral(
#ifdef Q_OS_WIN
            "work-key.dpapi"
#else
            "work-key.secret-ref"
#endif
        ));
        if (!QFileInfo(vault).isFile() || !QFileInfo(m_process.program()).isExecutable()) return;
        m_observedHead = tip;
        m_historyRefreshPending = true;
        requestSummary();
    }

    bool finishBeforeClose(std::function<void()> close)
    {
        if (!busy()) return true;
        if (afterIdle) return false;
        afterIdle = std::move(close);
        if (m_operation == "summary") {
            m_process.terminate();
            QTimer::singleShot(750, this, [this] {
                if (afterIdle && m_operation == "summary" && m_process.state() != QProcess::NotRunning)
                    m_process.kill();
            });
        }
        return false;
    }

    void request(const QString& method, const QJsonArray& args, Reply reply)
    {
        // A payment that was not even asked cannot have left.
        const QJsonValue unasked = method == "commitPayment" ? QJsonObject{{"pending", false}} : QJsonValue{};
        if (afterIdle) {
            reply(unasked, tr("The wallet is closing."));
            return;
        }
        if (!QFileInfo(m_process.program()).isExecutable()) {
            reply(unasked, tr("The protected wallet provider is unavailable."));
            return;
        }
        if (method == "getwalletinfo" || method == "getbalances" ||
            method == "listtransactions" || method == "listreceivedbyaddress") {
            m_reads.emplace_back(method, std::move(reply));
            requestSummary();
            return;
        }
        if (busy()) {
            reply(unasked, tr(pgn::wallet::refusal::MiningBusy));
            return;
        }
        QJsonObject payload;
        QString operation;
        if (method == "getnewaddress") operation = "create";
        else if (method == "miningIdentity" && args.isEmpty()) operation = "identity";
        else if (method == "socialIdentity" && args.isEmpty()) operation = "social_identity";
        else if (method == "signSocial" && args.size() == 2) {
            operation = "sign_social";
            payload = {{"script", args.at(0)}, {"message_hex", args.at(1)}};
        }
        else if ((method == "signPublicName" || method == "signProfileBinding") && args.size() == 3) {
            operation = method == "signProfileBinding" ? "sign_profile_binding" : "sign_public_name";
            payload = {{"script", args.at(0)}, {"side", args.at(1)}, {"certificate", args.at(2)}};
        }
        else if (method == "quotePayment" && args.size() == 2) {
            operation = "quote";
            payload = {{"recipient", args.at(0)}, {"amount_atomic", args.at(1)}};
        } else if (method == "commitPayment" && args.size() == 1 && args.at(0).isObject()) {
            operation = "pay";
            payload = args.at(0).toObject();
        } else if (method == "retryPayment") operation = "retry";
        else {
            reply({}, tr("The wallet operation is unavailable."));
            return;
        }
        m_action = std::move(reply);
        run(operation, std::move(payload));
    }

private:
    void run(const QString& operation, QJsonObject payload = {})
    {
        m_operation = operation;
        payload.insert("operation", operation);
        m_message = QJsonDocument(payload).toJson(QJsonDocument::Compact) + '\n';
        if (prepareEnvironment && !m_paired) {
            auto environment = m_environment;
            prepareEnvironment(environment);
            m_process.setProcessEnvironment(environment);
        }
        m_process.start();
    }

    void requestSummary()
    {
        if (busy() || (m_reads.empty() && !m_historyRefreshPending)) return;
        m_historyRefreshPending = false;
        run("summary");
    }

    QJsonValue accountResult(const QString& method, const QJsonObject& result)
    {
        const auto summary = result.value("summary").toObject();
        const auto address = result.value("address").toString();
        const auto through = summary.value("scanned_through").toInteger(-1);
        const auto height = summary.value("chain_height").toInteger(-1);
        if (method == "getwalletinfo") {
            const auto protection = m_paired ? tr("Wallet keys protected on the paired computer") :
                                               tr("Wallet keys protected on this computer");
            const auto status = address.isEmpty() ? tr("Set up a receiving address in Receive.") :
                through != height ? tr("Reading confirmed wallet activity · %1 / %2 blocks").arg(through).arg(height) :
                protection;
            return QJsonObject{{"account_status", status}, {"payment_pending", result.value("pending")}};
        }
        if (method == "getbalances") {
            const QJsonObject exact{{"trusted", summary.value("available_atomic")},
                                    {"immature", summary.value("immature_atomic")}};
            return QJsonObject{{"mine", QJsonObject{{"_pgn_atomic", exact}}}};
        }
        if (method == "listreceivedbyaddress") {
            return address.isEmpty() ? QJsonValue(QJsonArray{}) :
                QJsonValue(QJsonArray{QJsonObject{{"label", tr("Local wallet")}, {"address", address}}});
        }
        QJsonArray entries;
        for (const auto& item : summary.value("entries").toArray()) {
            const auto entry = item.toObject();
            const bool sent = entry.value("kind") == "spend";
            const auto confirmations = entry.value("confirmations");
            const auto category = sent ? QString("send") : !entry.value("coinbase").toBool() ? QString("receive") :
                confirmations.toInteger() >= 101 ? QString("generate") : QString("immature");
            const auto amount = entry.value("amount_atomic").toString();
            entries.append(QJsonObject{{"category", category}, {"txid", entry.value("txid")},
                {"address", sent ? QString{} : address}, {"time", entry.value("time")},
                {"confirmations", confirmations}, {"_pgn_atomic", QJsonObject{{"amount", sent && amount != "0" ? "-" + amount : amount}}}});
        }
        return entries;
    }

    void finish(const QJsonObject& result, const QString& error)
    {
        const auto operation = std::exchange(m_operation, {});
        if (operation == "summary") {
            auto reads = std::exchange(m_reads, {});
            // Wallet activity is read 24 blocks at a time, and a partial page has no history and no balances.
            // Keep the last complete answer on screen until the reading reaches the chain head again.
            const auto summary = result.value("summary").toObject();
            const auto through = summary.value("scanned_through").toInteger(-1);
            const auto height = summary.value("chain_height").toInteger(-1);
            const bool reading = error.isEmpty() && through != height;
            if (error.isEmpty() && !reading) m_lastComplete = result;
            // Read the next page at once instead of at the next block, as long as each page moves forward.
            if (reading && through > m_readingThrough) m_historyRefreshPending = true;
            m_readingThrough = reading ? through : -1;
            for (const auto& [method, reply] : reads) {
                if (!error.isEmpty()) reply({}, error);
                else if (reading && method == "listtransactions")
                    reply({}, tr("Still reading confirmed wallet activity (%1 / %2 blocks); "
                                 "the last verified entries stay shown").arg(through).arg(height));
                else if (reading && method == "getbalances" && !m_lastComplete.isEmpty())
                    reply(accountResult(method, m_lastComplete), {});
                else reply(accountResult(method, result), {});
            }
        } else if (m_action) {
            auto reply = std::exchange(m_action, {});
            if (operation == "social_identity" || operation == "sign_social" || operation == "sign_public_name" ||
                operation == "sign_profile_binding") {
                reply(error.isEmpty() ? QJsonValue(result) : QJsonValue{}, error);
            } else {
                const auto key = (operation == "create" || operation == "identity") ? "address"
                                 : operation == "quote" ? "quote" : "txid";
                const bool payment = operation == "pay" || operation == "retry";
                reply(error.isEmpty() || !payment ? result.value(key) : result.contains("pending") ? QJsonValue(QJsonObject{{"pending", result.value("pending")}}) : QJsonValue{}, error);
            }
        }
        if (afterIdle) QTimer::singleShot(0, this, std::exchange(afterIdle, {}));
        else requestSummary();
    }

    const bool m_paired;
    const QString m_state;
    const QProcessEnvironment m_environment;
    QString m_observedHead;
    bool m_historyRefreshPending{};
    QJsonObject m_lastComplete;
    qint64 m_readingThrough{-1};
    QProcess m_process;
    QByteArray m_message;
    QString m_operation;
    std::function<void()> afterIdle;
    Reply m_action;
    std::vector<std::pair<QString, Reply>> m_reads;
};

} // namespace pgn::app
