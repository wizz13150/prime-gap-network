// RB4: the light wallet history went blank while the wallet activity was being read
// (24 blocks per page). The last complete history and balances must stay shown, and
// the reading must go on page after page until it reaches the chain head.
#include "app/horizon_light_wallet.h"
#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QFileInfo>
#include <QFile>
#include <QTemporaryDir>
#include <algorithm>
#include <cstdio>
#include <iostream>

static int failures = 0;
static void check(bool okay, const char* label) {
    if (okay) return;
    ++failures;
    std::cerr << "FAIL " << label << '\n';
}

// The fake wallet provider: answers each call with the next line of a script file
// (the last line repeats), and counts the calls.
static int fakeWorker(const QString& script, const QString& counter) {
    QFile in;
    if (in.open(stdin, QIODevice::ReadOnly)) in.readAll();
    QFile count(counter);
    int calls = 0;
    if (count.open(QIODevice::ReadOnly)) calls = count.readAll().trimmed().toInt();
    count.close();
    if (!count.open(QIODevice::WriteOnly | QIODevice::Truncate)) return 2;
    count.write(QByteArray::number(calls + 1));
    QFile file(script);
    if (!file.open(QIODevice::ReadOnly)) return 2;
    const auto lines = file.readAll().split('\n');
    QList<QByteArray> answers;
    for (const auto& line : lines)
        if (!line.trimmed().isEmpty()) answers.append(line.trimmed());
    const auto answer = answers.value(std::min<qsizetype>(calls, answers.size() - 1));
    std::fwrite(answer.constData(), 1, answer.size(), stdout);
    return 0;
}

static QByteArray summary(int through, int height, bool complete) {
    QJsonObject inner{{"scanned_through", through}, {"chain_height", height}};
    if (complete) {
        inner.insert("available_atomic", "500");
        inner.insert("immature_atomic", "0");
        inner.insert("entries", QJsonArray{QJsonObject{{"kind", "receive"}, {"txid", QString(64, 'a')},
                                                       {"amount_atomic", "500"}, {"time", 1}, {"confirmations", 3},
                                                       {"coinbase", false}}});
    }
    return QJsonDocument(QJsonObject{{"schema", "PGN_LIGHT_WALLET_RESULT_V1"}, {"address", "pgn1test"},
                                     {"summary", inner}}).toJson(QJsonDocument::Compact);
}

struct Answer {
    QJsonValue value;
    QString error;
};

static Answer ask(pgn::app::HorizonLightWallet& wallet, const QString& method, const QJsonArray& args = {}) {
    Answer answer;
    QEventLoop loop;
    bool done = false;
    wallet.request(method, args, [&](QJsonValue value, QString error) {
        answer = {value, error};
        done = true;
        loop.quit();
    });
    QTimer::singleShot(15000, &loop, &QEventLoop::quit);
    if (!done) loop.exec();
    check(done, "the wallet answers");
    return answer;
}

static void waitIdle(pgn::app::HorizonLightWallet& wallet) {
    for (int i = 0; i < 300 && wallet.busy(); ++i) {
        QEventLoop loop;
        QTimer::singleShot(50, &loop, &QEventLoop::quit);
        loop.exec();
    }
}

static int calls(const QString& counter) {
    QFile count(counter);
    return count.open(QIODevice::ReadOnly) ? count.readAll().trimmed().toInt() : 0;
}

static void write(const QString& path, const QList<QByteArray>& answers) {
    QFile file(path);
    check(file.open(QIODevice::WriteOnly | QIODevice::Truncate), "the test writes its answers");
    for (const auto& answer : answers) file.write(answer + '\n');
}

static qint64 trusted(const QJsonValue& balances) {
    return balances.toObject().value("mine").toObject().value("_pgn_atomic").toObject().value("trusted")
        .toString().toLongLong();
}

static bool stageFakeWalletWorker(const QTemporaryDir& directory) {
    auto program = directory.filePath(QStringLiteral("EngineRuntime/light/pgn-light-worker"));
#ifdef Q_OS_WIN
    program += QStringLiteral(".exe");
#endif
    return QDir().mkpath(QFileInfo(program).path()) && QFile::copy(QCoreApplication::applicationFilePath(), program);
}

static int runFakeWalletWorker() {
    const auto script = qEnvironmentVariable("PGN_FAKE_WALLET_SCRIPT");
    return script.isEmpty() ? 3 : fakeWorker(script, qEnvironmentVariable("PGN_FAKE_WALLET_COUNTER"));
}

static QProcessEnvironment fakeWalletEnvironment(const QString& script, const QString& counter) {
    auto environment = QProcessEnvironment::systemEnvironment();
    environment.insert("PGN_FAKE_WALLET_SCRIPT", script);
    environment.insert("PGN_FAKE_WALLET_COUNTER", counter);
    return environment;
}

int main(int argc, char** argv) {
    // Launched as the wallet provider of this computer: it answers only in a prepared environment.
    if (argc > 1 && QByteArray(argv[1]) == "--wallet") return runFakeWalletWorker();
    QCoreApplication app(argc, argv);
    QTemporaryDir dir;
    if (!dir.isValid() || !stageFakeWalletWorker(dir)) {
        std::cerr << "FAIL staging the fake wallet provider\n";
        return 2;
    }
    const auto script = dir.filePath("answers.txt"), counter = dir.filePath("calls.txt");
    const auto environment = fakeWalletEnvironment(script, counter);

    {
        pgn::app::HorizonLightWallet wallet(nullptr, dir.path(), dir.path(), QString(64, '0'), environment);
        write(script, {summary(10, 10, true)});
        const auto history = ask(wallet, "listtransactions");
        check(history.error.isEmpty() && history.value.toArray().size() == 1, "a complete reading shows the history");
        check(trusted(ask(wallet, "getbalances").value) == 500, "a complete reading shows the balance");
        waitIdle(wallet);

        // The chain head moved far ahead (after an update, or a branch change): pages of 24 blocks.
        QFile::remove(counter);
        write(script, {summary(4, 60, false), summary(28, 60, false), summary(52, 60, false), summary(60, 60, true)});
        const auto reading = ask(wallet, "listtransactions");
        check(!reading.error.isEmpty(), "a partial page does not replace the history with an empty list");
        check(reading.error.contains("4 / 60"), "the history says how far the reading went");
        waitIdle(wallet);
        check(calls(counter) == 4, "the reading goes on page after page until the chain head");
        QFile::remove(counter);
        write(script, {summary(4, 60, false)});
        const auto balance = ask(wallet, "getbalances");
        check(balance.error.isEmpty() && trusted(balance.value) == 500, "the last complete balance stays shown");
        waitIdle(wallet);
    }
    {
        // A page that does not move forward is not read again at once (no endless loop).
        QFile::remove(counter);
        pgn::app::HorizonLightWallet wallet(nullptr, dir.path(), dir.path(), QString(64, '0'), environment);
        write(script, {summary(0, 60, false)});
        ask(wallet, "listtransactions");
        waitIdle(wallet);
        check(calls(counter) == 2, "a stalled page is read once more, then waits");
        // A wallet with no complete reading yet has no balance to show.
        const auto exact = ask(wallet, "getbalances").value.toObject().value("mine").toObject()
                               .value("_pgn_atomic").toObject().value("trusted");
        check(!exact.isString(), "no balance is invented before the first complete reading");
        waitIdle(wallet);
    }
    {
        // Plan 81: the wallet of this computer prepares the environment of each operation, because an
        // issuer-free full node provisions its own gateway after Horizon starts.
        QFile::remove(counter);
        pgn::app::HorizonLightWallet wallet(nullptr, dir.path(), dir.path(), QString(64, '0'), {});
        int prepared = 0;
        wallet.prepareEnvironment = [&](QProcessEnvironment& environment) {
            ++prepared;
            environment.insert("PGN_FAKE_WALLET_SCRIPT", script);
            environment.insert("PGN_FAKE_WALLET_COUNTER", counter);
        };
        write(script, {summary(10, 10, true)});
        const auto history = ask(wallet, "listtransactions");
        check(history.error.isEmpty() && history.value.toArray().size() == 1, "a prepared operation reads the history");
        waitIdle(wallet);
        check(prepared >= 1 && prepared == calls(counter), "each operation runs in a freshly prepared environment");
    }
    {
        // After a payment that failed, Horizon must know whether it may have left: the wallet's program tells what it holds.
        pgn::app::HorizonLightWallet wallet(nullptr, dir.path(), dir.path(), QString(64, '0'), environment);
        const auto answered = [&](const QJsonObject& fields) {
            QFile::remove(counter);
            QJsonObject answer = fields;
            answer.insert("schema", "PGN_LIGHT_WALLET_RESULT_V1");
            write(script, {QJsonDocument(answer).toJson(QJsonDocument::Compact)});
            const auto told = ask(wallet, "commitPayment", {QJsonObject{{"recipient", "tpgn1test"}}});
            waitIdle(wallet);
            return told;
        };
        for (const bool holds : {true, false}) {
            const auto told = answered({{"error", "any sentence"}, {"pending", holds}});
            check(told.error == "any sentence" && told.value.toObject().value("pending") == QJsonValue(holds), "a failed payment tells what the wallet holds");
        }
        check(!answered({{"error", "any sentence"}}).value.isObject(), "a wallet that does not say it is not made to say no");
        check(answered({{"txid", QString(64, 'c')}}).value == QJsonValue(QString(64, 'c')), "a payment that left gives its transaction");
        QFile::remove(counter);
        write(script, {"not an answer"});
        const auto stopped = ask(wallet, "commitPayment", {QJsonObject{{"recipient", "tpgn1test"}}});
        check(!stopped.error.isEmpty() && !stopped.value.isObject(), "a program that stops leaves the question open");
        waitIdle(wallet);
        write(script, {summary(10, 10, true)});
        bool busy = false;
        wallet.request("getbalances", {}, [](QJsonValue, QString) {});
        wallet.request("commitPayment", {QJsonObject{}}, [&](QJsonValue value, QString error) { busy = !error.isEmpty() && value.toObject().value("pending") == QJsonValue(false); });
        check(busy, "a payment asked while the wallet is busy has not left");
        waitIdle(wallet);
    }
    if (failures == 0) std::cout << "PASS light wallet reading\n";
    return failures == 0 ? 0 : 1;
}
