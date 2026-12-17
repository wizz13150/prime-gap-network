// Tasks 81 and 82: on an issuer-free chain a Light Miner asks the full node its own gateway found on the
// peer-to-peer network. Horizon reads that gateway, on this computer, and no address from the package.

#include "app/horizon_light_configuration.h"
#include "app/horizon_light_gateway.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QTemporaryDir>

#include <iostream>
#include <stdexcept>

namespace {
int checks = 0;
void need(bool ok, const char* why)
{
    ++checks;
    if (!ok) throw std::runtime_error(why);
}
const QString genesis = QString::fromLatin1(pgn::app::GoldTestnetGenesis);

// A self-signed certificate for 127.0.0.1, made for this test alone (valid until 2036), and its key pin.
const QByteArray certificate = R"(-----BEGIN CERTIFICATE-----
MIIBNzCB3qADAgECAgEHMAoGCCqGSM49BAMCMBsxGTAXBgNVBAMMEFBHTiBIb3Jp
em9uIFdvcmswHhcNMjYxMjAxMDAwMDAwWhcNMzYxMDA5MDAwMDAwWjAbMRkwFwYD
VQQDDBBQR04gSG9yaXpvbiBXb3JrMFkwEwYHKoZIzj0CAQYIKoZIzj0DAQcDQgAE
JL0uyzUrWs1hhqvRm4exw1+fRMjlp9lK/WXMlXhVYuaVG4mvuAP9E3GgXrtBEWjw
mptgAP0QRcA7acv3x4NjeKMTMBEwDwYDVR0RBAgwBocEfwAAATAKBggqhkjOPQQD
AgNIADBFAiEA0NST3g6Zsrrmoysy2iBasxt2bTZ5QYdh/P7WTyqtZ6ICIGcCKZ6a
naTrvE+iemMwAWADbImyYQPF1Yg0z315LqgX
-----END CERTIFICATE-----
)";
const QString pin = QStringLiteral("b1e3e518b52fda5dec416b42323887c7b394d41d98bed187d34853c8b8ee26d4");

void write(const QString& path, const QByteArray& bytes)
{
    need(QDir().mkpath(QFileInfo(path).absolutePath()), "folder");
    QFile file(path);
    need(file.open(QIODevice::WriteOnly | QIODevice::Truncate) && file.write(bytes) == bytes.size(), "write");
}

QByteArray descriptor(const QString& chain, int port, const char* schema = "PGN_HORIZON_LIGHT_LOCAL_V1")
{
    return QJsonDocument(QJsonObject{{"schema", schema}, {"genesis", chain}, {"port", port}}).toJson();
}

void configuration()
{
    QTemporaryDir dir;
    const QDir state(dir.filePath("runtime/light-gateway"));
    // A package that names a gateway of another machine, with its fallbacks.
    write(dir.filePath("EngineRuntime/light/gateway.json"),
          QJsonDocument(QJsonObject{{"schema", "PGN_HORIZON_LIGHT_GATEWAY_V1"}, {"genesis", genesis},
              {"origin", "https://door.invalid:8444"}, {"pin", QString(64, 'b')},
              {"fallbacks", QJsonArray{QJsonObject{{"origin", "https://other.invalid:8444"}, {"pin", QString(64, 'c')}}}}}).toJson());
    const auto packaged = pgn::app::lightLaunchEnvironment(dir.path(), genesis, {}, false);
    need(packaged.contains("PGN_HORIZON_LIGHT_FALLBACKS"), "fixture read");
    // The package is read as before: a gateway of another chain, without TLS or without a full pin is refused.
    QFile saved(dir.filePath("EngineRuntime/light/gateway.json"));
    need(saved.open(QIODevice::ReadOnly), "package");
    const auto named = saved.readAll();
    saved.close();
    need(packaged.value("PGN_HORIZON_LIGHT_ORIGIN") == "https://door.invalid:8444", "a gateway named for this chain");
    need(!pgn::app::lightLaunchEnvironment(dir.path(), QString(64, 'd'), {}, false).contains("PGN_HORIZON_LIGHT_ORIGIN"), "of another chain");
    for (const auto& [before, after] : {std::pair<QByteArray, QByteArray>{"https://door", "http://door"}, {QByteArray(64, 'b'), "short"}}) {
        write(saved.fileName(), QByteArray(named).replace(before, after));
        need(!pgn::app::lightLaunchEnvironment(dir.path(), genesis, {}, false).contains("PGN_HORIZON_LIGHT_ORIGIN"), "a bad gateway is refused");
    }
    write(saved.fileName(), QJsonDocument(QJsonObject{{"schema", "PGN_HORIZON_LIGHT_GATEWAY_V1"}, {"genesis", genesis}}).toJson());
    need(!pgn::app::lightLaunchEnvironment(dir.path(), genesis, {}, false).contains("PGN_HORIZON_LIGHT_ORIGIN"), "the chain alone names nobody");
    need(QFile::remove(saved.fileName()), "remove");
    need(!pgn::app::lightLaunchEnvironment(dir.path(), genesis, {}, false).contains("PGN_HORIZON_LIGHT_ORIGIN"), "no package file");
    write(saved.fileName(), named);

    auto environment = packaged;
    const auto nowhere = [&] {
        environment = packaged;
        return !pgn::app::preferLightGateway(environment, state.path(), genesis) && !environment.contains("PGN_HORIZON_LIGHT_ORIGIN") &&
               !environment.contains("PGN_HORIZON_LIGHT_PIN") && !environment.contains("PGN_HORIZON_LIGHT_CA") &&
               !environment.contains("PGN_HORIZON_LIGHT_FALLBACKS");
    };
    need(nowhere(), "no full node found yet: nobody to ask, not even an address of the package");
    write(state.filePath("light.json"), descriptor(genesis, 30331));
    need(nowhere(), "no certificate yet");
    write(state.filePath("gateway-cert.pem"), certificate);
    need(nowhere(), "a certificate without its key is not this gateway's");
    write(state.filePath("gateway-key.pem"), "key");
    for (const auto& bad : {descriptor(QString(64, 'b'), 30331), descriptor(genesis, 0), descriptor(genesis, 70000),
                            descriptor(genesis, 30331, "X"), QByteArray("{"), QByteArray(5000, ' ')}) {
        write(state.filePath("light.json"), bad);
        need(nowhere(), "bad descriptor");
    }
    write(state.filePath("light.json"), descriptor(genesis, 30331));
    environment = packaged;
    need(pgn::app::preferLightGateway(environment, state.path(), genesis), "the gateway of this computer");
    need(environment.value("PGN_HORIZON_LIGHT_ORIGIN") == "https://127.0.0.1:30331", "on this computer only");
    need(environment.value("PGN_HORIZON_LIGHT_PIN") == pin, "its own key");
    need(QFileInfo(environment.value("PGN_HORIZON_LIGHT_CA")) == QFileInfo(state.filePath("gateway-cert.pem")), "its own certificate");
    need(!environment.contains("PGN_HORIZON_LIGHT_FALLBACKS"), "no machine named by a package is left");
    need(!environment.contains("PGN_HORIZON_OWNED_WORK_DISCOVERY"), "a Light Miner has no node of its own");

    // The full node's own gateway still reads as before, through the same certificate check.
    write(state.filePath("serve.json"), QJsonDocument(QJsonObject{{"schema", "PGN_HORIZON_GOLD_GATEWAY_V1"}, {"genesis", genesis},
        {"port", 30330}, {"local_work", true}, {"early_audit", QJsonObject{{"wallet", "horizon-work"}, {"address", "tpgn1x"}}}}).toJson());
    auto owned = packaged;
    need(pgn::app::preferOwnedGoldWork(owned, state.path(), genesis), "a full node reads its own gateway");
    need(owned.value("PGN_HORIZON_LIGHT_ORIGIN") == "https://127.0.0.1:30330" && owned.value("PGN_HORIZON_LIGHT_PIN") == pin &&
         owned.value("PGN_HORIZON_OWNED_WORK_DISCOVERY") == "1" && owned.contains("PGN_HORIZON_VERIFIED_WORK_BOOTSTRAP"), "unchanged");
}

void fullNodeSetting()
{
    const auto arguments = [](const QJsonObject& config) { return pgn::app::goldGatewayFeatureArguments(config); };
    need(arguments({}) == QStringList{}, "without the setting a full node is launched as before");
    need(arguments({{"light_miners", false}}) == QStringList{}, "and when it says no");
    need(arguments({{"light_miners", true}}) == QStringList{"--light-miners"}, "only its owner turns it on");
    need(!arguments({{"light_miners", "no"}}), "anything else is refused, like every other setting");
}

// The gateway's program is started at once, kept running, and stopped with Horizon.
void supervision(const QString& self)
{
    QTemporaryDir dir;
#ifdef Q_OS_WIN
    const QString suffix = ".exe";
#else
    const QString suffix;
#endif
    const auto program = dir.filePath("EngineRuntime/light/pgn-light-worker" + suffix);
    need(QDir().mkpath(QFileInfo(program).absolutePath()) && QFile::copy(self, program), "stand-in worker");
    const auto state = dir.filePath("runtime/light-gateway");
    write(state + "/light.json", descriptor(genesis, 41234));
    qputenv("PGN_TEST_LIGHT_GATEWAY", state.toUtf8());
    const auto lines = [&state] {
        QFile file(state + "/starts.txt");
        return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()).split('\n', Qt::SkipEmptyParts) : QStringList{};
    };
    const auto wait = [&](int count) {
        QElapsedTimer clock;
        clock.start();
        while (lines().size() < count && clock.elapsed() < 20000) QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
        need(lines().size() >= count, "the gateway's program has been started");
    };
    {
        QWidget window;
        pgn::app::HorizonLightGateway gateway(&window, dir.path(), state, genesis, dir.path(), dir.filePath("node"), dir.filePath("miner"));
        need(!QFileInfo::exists(state + "/light.json"), "the file of an earlier session is never read");
        wait(1);
        const auto first = lines().first();
        need(first.startsWith("--serve-light --genesis " + genesis), "its mode and its chain");
        need(first.contains("--core " + QDir(dir.path()).absoluteFilePath("Core/pgn-core" + suffix)), "the packaged Core");
        need(first.contains("--peers-file " + QDir(dir.path()).absoluteFilePath("node/testnet/peers.dat")), "the node's address book");
        need(first.contains("--protected-work-state " + QDir(dir.path()).absoluteFilePath("miner")), "where the key is");
        need(first.endsWith("--port 41234"), "the port it had, when it is still free");
        wait(2);  // the stand-in ends by itself the first time
        need(!QFileInfo::exists(state + "/stopped.txt"), "still running");
    }
    need(QFileInfo::exists(state + "/stopped.txt"), "told to stop, and waited for");
    need(lines().size() == 2, "started twice in all");
    qunsetenv("PGN_TEST_LIGHT_GATEWAY");
}

int standIn(int argc, char** argv)
{
    const QDir state(qEnvironmentVariable("PGN_TEST_LIGHT_GATEWAY"));
    QStringList arguments;
    for (int index = 1; index < argc; ++index) arguments.append(QString::fromLocal8Bit(argv[index]));
    QFile starts(state.filePath("starts.txt"));
    const bool first = !starts.exists();
    if (!starts.open(QIODevice::WriteOnly | QIODevice::Append)) return 2;
    starts.write(arguments.join(' ').toUtf8() + "\n");
    starts.close();
    if (first) return 3;
    std::string line;
    std::getline(std::cin, line);
    QFile stopped(state.filePath("stopped.txt"));
    return line == "stop" && stopped.open(QIODevice::WriteOnly) ? 0 : 4;
}
}  // namespace

int main(int argc, char** argv)
{
    if (argc > 1 && qstrcmp(argv[1], "--serve-light") == 0) return standIn(argc, argv);
    QApplication app(argc, argv);
    try {
        configuration();
        fullNodeSetting();
        supervision(QCoreApplication::applicationFilePath());
    } catch (const std::exception& error) {
        std::cerr << "FAIL after " << checks << " checks: " << error.what() << "\n";
        return 1;
    }
    std::cout << "PASS light gateway configuration: " << checks << " checks\n";
    return 0;
}
