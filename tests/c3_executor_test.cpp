// The paired GPU executor (app/horizon_c3_executor.h) builds PowerShell commands that run
// over SSH on another computer, from a JSON file in the light state folder. Every value
// from that file ends up inside the command, so each one must be refused unless it matches
// its narrow pattern: no quote, no percent sign, no relative or dotted path. This test feeds
// good and bad descriptors and decodes the commands that come out.
// (Code audit, interface I10: the executor had no test.)
#include "app/horizon_c3_executor.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <functional>
#include <iostream>
#include <stdexcept>

namespace {

const QString Genesis = QString(64, 'a');
const QString EngineHash = QString(32, 'b') + QString(32, 'c');
const QString WorkerHash = QString(32, 'd') + QString(32, 'e');
const QString Ticket = QString(32, 'f') + QString(32, '1');

int checks = 0;
void need(bool condition, const std::string& why)
{
    ++checks;
    if (!condition) throw std::runtime_error(why);
}

QString decoded(const pgn::app::HorizonC3Command& command)
{
    const auto raw = QByteArray::fromBase64(command.arguments.last().toLatin1());
    QString script;
    for (int i = 0; i + 1 < raw.size(); i += 2)
        script.append(QChar(ushort(uchar(raw[i]) | (uchar(raw[i + 1]) << 8))));
    return script;
}

struct Fixture {
    QTemporaryDir dir;
    QString knownHosts, identity;

    Fixture()
    {
        need(dir.isValid(), "temporary folder");
        knownHosts = dir.filePath("known_hosts");
        identity = dir.filePath("id_ed25519");
        for (const auto& path : {knownHosts, identity}) {
            QFile file(path);
            need(file.open(QIODevice::WriteOnly) && file.write("x\n") == 2, "fixture file");
        }
    }

    QJsonObject descriptor() const
    {
        return QJsonObject{{"schema", "PGN_C3_EXECUTION_HOST_V1"}, {"genesis", Genesis},
                           {"destination", "miner@gpu-host.example"}, {"computer", "GPUHOST"},
                           {"host_key_alias", "gpu-host"}, {"bundle", "C:/PGN Horizon/app"},
                           {"engine_sha256", EngineHash}, {"gpu", "GPU-0a1b2c3d-1111-2222-3333-444455556666"},
                           {"workspace", "C:/Users/miner/AppData/Local/PGN/light"}, {"worker_sha256", WorkerHash},
                           {"known_hosts", knownHosts}, {"identity", identity}};
    }

    std::optional<pgn::app::HorizonC3Executor> load(const QJsonObject& value) const
    {
        return loadRaw(QJsonDocument(value).toJson(QJsonDocument::Compact));
    }

    std::optional<pgn::app::HorizonC3Executor> loadRaw(const QByteArray& raw) const
    {
        QFile file(dir.filePath("execution-host.json"));
        need(file.open(QIODevice::WriteOnly | QIODevice::Truncate) && file.write(raw) == raw.size(), "descriptor");
        file.close();
        return pgn::app::horizonC3Executor(dir.path(), Genesis);
    }
};

void acceptedDescriptor(const Fixture& f, const QString& transport)
{
    const auto executor = f.load(f.descriptor());
    need(executor.has_value(), "a valid descriptor is accepted");

    const auto hardware = executor->hardware();
    need(hardware.program == transport, "the verified transport runs");
    const auto& args = hardware.arguments;
    for (const auto* option : {"BatchMode=yes", "StrictHostKeyChecking=yes", "ConnectTimeout=6", "ConnectionAttempts=1"})
        need(args.contains(QString::fromLatin1(option)), std::string("ssh option ") + option);
    need(args.first() == "-T", "no terminal");
    need(args.contains("UserKnownHostsFile=" + QFileInfo(f.knownHosts).absoluteFilePath()), "pinned known hosts");
    need(args.contains("-i") && args.contains(QFileInfo(f.identity).absoluteFilePath()), "explicit identity");
    need(args.contains("HostKeyAlias=gpu-host"), "host key alias");
    const int at = args.indexOf("miner@gpu-host.example");
    need(at > 0 && args.mid(at + 1, 4) == QStringList{"powershell.exe", "-NoProfile", "-NonInteractive", "-EncodedCommand"},
         "PowerShell runs an encoded command only");

    const auto script = decoded(hardware);
    need(script.startsWith("$ErrorActionPreference='Stop';"), "errors stop the remote script");
    need(script.contains("if($env:COMPUTERNAME -ne 'GPUHOST'){throw 'Unexpected compute host'}"), "host name checked");
    need(script.contains("$engine='C:/PGN Horizon/app/network/horizon-engine-host.exe'"), "engine path");
    need(script.contains("-ne '" + EngineHash + "'"), "engine hash checked before it runs");
    need(script.indexOf("Get-FileHash") < script.indexOf("& $engine --hardware"), "hash before run");

    const auto mining = executor->mining(Genesis);
    const auto wallet = executor->wallet(Genesis);
    need(mining && wallet, "worker commands");
    const auto miningScript = decoded(*mining), walletScript = decoded(*wallet);
    need(miningScript.contains("-ne '" + WorkerHash + "'") && walletScript.contains("-ne '" + WorkerHash + "'"),
         "worker hash checked");
    need(miningScript.contains("$profileObject.gpu -ne 'GPU-0a1b2c3d-1111-2222-3333-444455556666'"), "profile GPU");
    need(miningScript.contains("$pair.genesis -ne $genesis"), "gateway pairing genesis");
    need(!miningScript.contains("--wallet") && walletScript.contains("& $worker --wallet --state-root"),
         "only the wallet command asks for the wallet");

    const auto report = executor->report(Ticket);
    need(report && decoded(*report).contains("C:/Users/miner/AppData/Local/PGN/light/tickets/" + Ticket +
                                              "/network-report.json"), "report path");
    for (const auto& bad : {Ticket.toUpper(), Ticket.left(63), Ticket + "0", Ticket.left(63) + "'",
                            QString("../") + Ticket.left(61)})
        need(!executor->report(bad), "a malformed ticket never reaches the command");
}

void everyFieldIsNarrow(const Fixture& f)
{
    const auto base = f.descriptor();
    const auto refused = [&](const QString& name, const QJsonObject& value) {
        need(!f.load(value).has_value(), ("refused: " + name).toStdString());
    };
    const auto with = [&](const char* key, const QJsonValue& v) { auto copy = base; copy.insert(key, v); return copy; };
    const auto without = [&](const char* key) { auto copy = base; copy.remove(key); return copy; };

    refused("schema", with("schema", "PGN_C3_EXECUTION_HOST_V2"));
    refused("genesis", with("genesis", QString(64, 'b')));
    for (const auto* bad : {"gpu-host.example", "miner@", "mi'ner@gpu", "miner@gpu host", "miner@-gpu", "miner@gpu;calc",
                            "@gpu", "miner@gpu'"})
        refused(QString("destination ") + bad, with("destination", bad));
    for (const auto* bad : {"", "GPU'HOST", "GPU HOST", "GPU$HOST"})
        refused(QString("computer ") + bad, with("computer", bad));
    refused("computer of 64 characters", with("computer", QString(64, 'A')));
    for (const auto* bad : {"gpu host", "-gpu", "gpu'", "gpu;x"})
        refused(QString("host key alias ") + bad, with("host_key_alias", bad));
    for (const auto* bad : {"PGN/app", "C:\\PGN\\app", "C:/PGN/../Windows", "C:/PGN/./app", "C:/PGN/app/",
                            "C:/P'GN", "C:/PGN%1", "C:/PGN$env", "C:/PGN;calc", "\\\\server/share", "C:/PGN//app"})
        refused(QString("bundle ") + bad, with("bundle", bad));
    for (const auto* bad : {"C:/a/../b", "C:/a'b", "relative/path", "C:/a%2"})
        refused(QString("workspace ") + bad, with("workspace", bad));
    refused("engine hash upper case", with("engine_sha256", EngineHash.toUpper()));
    refused("engine hash short", with("engine_sha256", EngineHash.left(63)));
    refused("worker hash upper case", with("worker_sha256", WorkerHash.toUpper()));
    refused("workspace without worker hash", without("worker_sha256"));
    refused("worker hash without workspace", without("workspace"));
    for (const auto* bad : {"GPU-0a1b2c3d", "gpu-0a1b2c3d-1111-2222-3333-444455556666",
                            "GPU-0a1b2c3d-1111-2222-3333-44445555666'", "GPU-0a1b2c3d-1111-2222-3333-4444555566667"})
        refused(QString("gpu ") + bad, with("gpu", bad));
    refused("known hosts missing", with("known_hosts", f.dir.filePath("absent")));
    refused("known hosts relative", with("known_hosts", "known_hosts"));
    refused("no known hosts", without("known_hosts"));
    refused("identity relative", with("identity", "id_ed25519"));
    refused("identity missing", with("identity", f.dir.filePath("absent")));

    // Optional fields may be absent: no identity, no alias, no remote workspace.
    auto minimal = without("identity");
    minimal.remove("host_key_alias");
    minimal.remove("workspace");
    minimal.remove("worker_sha256");
    const auto executor = f.load(minimal);
    need(executor.has_value(), "the minimal descriptor is accepted");
    need(!executor->hardware().arguments.contains("-i"), "no identity option without an identity");
    need(!executor->mining(Genesis) && !executor->wallet(Genesis) && !executor->report(Ticket),
         "no worker or report without a workspace");

    need(!f.loadRaw(QByteArray(4097, ' ')).has_value(), "a descriptor over 4 KiB is refused");
    need(!f.loadRaw("not json").has_value(), "a descriptor that is not JSON is refused");
    QFile::remove(f.dir.filePath("execution-host.json"));
    need(!pgn::app::horizonC3Executor(f.dir.path(), Genesis).has_value(), "no descriptor, no pairing");
}

#ifdef Q_OS_WIN
void transportIsVerified(const Fixture& f, const QString& transport, const QString& sha)
{
    qputenv("PGN_HORIZON_C3_TRANSPORT_SHA256", QString(64, '0').toLatin1());
    need(!f.load(f.descriptor()).has_value(), "a transport with another hash is refused");
    qputenv("PGN_HORIZON_C3_TRANSPORT_SHA256", sha.toUpper().toLatin1());
    need(!f.load(f.descriptor()).has_value(), "the expected hash must be lower case");
    qputenv("PGN_HORIZON_C3_TRANSPORT_SHA256", sha.toLatin1());
    qputenv("PGN_HORIZON_C3_TRANSPORT", QFileInfo(transport).fileName().toLocal8Bit());
    need(!f.load(f.descriptor()).has_value(), "a relative transport is refused");
    qputenv("PGN_HORIZON_C3_TRANSPORT", f.dir.filePath("absent.exe").toLocal8Bit());
    need(!f.load(f.descriptor()).has_value(), "a missing transport is refused");
    qputenv("PGN_HORIZON_C3_TRANSPORT", transport.toLocal8Bit());
}
#endif

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    try {
        Fixture f;
        QString transport;
#ifdef Q_OS_WIN
        // Stand-in transport: this test program itself, verified by its own hash.
        transport = QFileInfo(QCoreApplication::applicationFilePath()).absoluteFilePath();
        QFile self(transport);
        need(self.open(QIODevice::ReadOnly), "read own executable");
        const auto sha = QString::fromLatin1(QCryptographicHash::hash(self.readAll(), QCryptographicHash::Sha256).toHex());
        qputenv("PGN_HORIZON_C3_TRANSPORT", transport.toLocal8Bit());
        qputenv("PGN_HORIZON_C3_TRANSPORT_SHA256", sha.toLatin1());
        transportIsVerified(f, transport, sha);
#else
        transport = QStandardPaths::findExecutable("ssh");
        if (transport.isEmpty()) {
            std::cout << "c3 executor: skipped, no ssh on this computer\n";
            return 0;
        }
#endif
        acceptedDescriptor(f, transport);
        everyFieldIsNarrow(f);
    } catch (const std::exception& error) {
        std::cerr << "FAIL after " << checks << " checks: " << error.what() << "\n";
        return 1;
    }
    std::cout << "c3 executor: " << checks << " checks passed\n";
    return 0;
}
