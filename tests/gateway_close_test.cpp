// Closing Horizon while a ticket is in hand: the gateway of this computer serves the miner until its last exchange, then
// stops at once. The two real gateways, with a stand-in for their program and a stand-in for the miner. No network, no
// node, no wallet: readWalletLocalConnection below answers for the node.
#include "app/horizon_gold_gateway.h"
#include "app/horizon_light_gateway.h"
#include "ui/mining_worker_close_guard.h"

#include <QApplication>
#include <QCloseEvent>
#include <QTemporaryDir>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>

namespace {
int checks = 0;
void need(bool ok, const std::string& why)
{
    ++checks;
    if (!ok) throw std::runtime_error(why);
}
const QString genesis = QString::fromLatin1(pgn::app::GoldTestnetGenesis);
QString nodeFile;  // any file: the gateway only checks that the node named one

void write(const QString& path, const QByteArray& bytes)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate) || file.write(bytes) != bytes.size())
        throw std::runtime_error("write " + path.toStdString());
}

template <class Ready> bool waitFor(Ready ready, int ms)
{
    QElapsedTimer clock;
    clock.start();
    while (!ready() && clock.elapsed() < ms) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    return ready();
}

// A gateway answers every question left in its folder, until it is told to stop.
int standIn(int argc, char** argv)
{
    for (int index = 1; index < argc; ++index)
        if (qstrcmp(argv[index], "--help") == 0) {
            std::cout << "--provision-owned-work --peer-listener\n";
            return 0;
        }
    const QDir folder(qEnvironmentVariable("PGN_TEST_GATEWAY_CLOSE"));
    // Shared, and the thread left to itself: a gateway that ends by another way never waits for its input.
    static std::atomic_bool stop{false};
    std::thread([] {
        std::string line;
        std::getline(std::cin, line);
        stop = true;
    }).detach();
    write(folder.filePath("alive"), "1");
    while (!stop) {
        for (const auto& question : folder.entryList({"ask-*"}, QDir::Files)) {
            QFile::remove(folder.filePath(question));
            write(folder.filePath(QString(question).replace("ask-", "answer-")), "1");
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    QFile::remove(folder.filePath("alive"));
    std::fflush(nullptr);
    std::_Exit(0);
}

// A miner that finishes its ticket: one exchange with the gateway every 200 ms, the next one after the answer.
// Three seconds without an answer is an exchange lost.
class Miner final : public QObject {
public:
    explicit Miner(QDir folder) : folder_(std::move(folder))
    {
        connect(&next_, &QTimer::timeout, this, [this] {
            if (asked_) {
                if (QFile::remove(folder_.filePath(QStringLiteral("answer-%1").arg(asked_)))) ++answered;
                else if (++silent_ < 15) return;
                else ++unanswered;
                silent_ = 0;
            }
            if (asked_ == last_) {
                next_.stop();
                running = false;
                if (onDone) onDone();
                return;
            }
            write(folder_.filePath(QStringLiteral("ask-%1").arg(++asked_)), "1");
        });
    }
    void finishTicket(int exchanges)
    {
        last_ = exchanges;
        running = true;
        next_.start(200);
    }
    std::function<void()> onDone;
    bool running = false;
    int answered = 0, unanswered = 0;

private:
    QDir folder_;
    QTimer next_;
    int asked_ = 0, last_ = 0, silent_ = 0;
};

struct Computer {
    QTemporaryDir root;
    QDir folder;
    Computer(const QString& self) : folder(root.path())
    {
#ifdef Q_OS_WIN
        const QString suffix = ".exe";
#else
        const QString suffix;
#endif
        const auto program = folder.filePath("EngineRuntime/light/pgn-light-worker" + suffix);
        need(folder.mkpath("EngineRuntime/light") && folder.mkpath("exchange") && QFile::copy(self, program), "stand-in program");
        folder.cd("exchange");
        nodeFile = folder.filePath("node");
        write(nodeFile, "node");
        qputenv("PGN_TEST_GATEWAY_CLOSE", folder.path().toUtf8());
    }
    bool alive() const { return QFileInfo::exists(folder.filePath("alive")); }
};

// `Gateway` made in a window, as main.cpp does.
QObject* gold(QWidget& window, const Computer& computer, std::function<bool()> used)
{
    auto* gateway = new pgn::app::HorizonGoldGateway(&window, &window, computer.root.path(), computer.root.filePath("gold"), genesis, {});
    if (used) gateway->keepWhile(std::move(used));
    return gateway;
}
QObject* light(QWidget& window, const Computer& computer, std::function<bool()> used)
{
    auto* gateway = new pgn::app::HorizonLightGateway(&window, computer.root.path(), computer.root.filePath("light"), genesis,
        computer.root.path(), computer.root.filePath("node"), computer.root.filePath("miner"));
    if (used) gateway->keepWhile(std::move(used));
    return gateway;
}
using Make = QObject* (*)(QWidget&, const Computer&, std::function<bool()>);

// The whole close, by the window's cross, with the guard main.cpp puts before it: pgn_closing first, then the miner.
void closingWithATicket(Make make, const std::string& name, const QString& self)
{
    Computer computer(self);
    auto window = std::make_unique<QWidget>();
    Miner miner(computer.folder);
    make(*window, computer, [&miner] { return miner.running; });
    window->show();
    need(waitFor([&] { return computer.alive(); }, 20000), name + ": the gateway runs");

    bool aliveAtTheEnd = false;
    miner.onDone = [&] {
        aliveAtTheEnd = computer.alive();
        QTimer::singleShot(0, window.get(), [&window] { window->close(); });
    };
    new pgn::ui::MiningWorkerCloseGuard(window.get(), [&] {
        window->setProperty("pgn_closing", true);
        return !miner.running;
    });
    // 5 s of exchanges: twice the clock by which the gateway used to stop on its own.
    miner.finishTicket(25);
    window->close();
    need(window->isVisible() && computer.alive(), name + ": the window and the gateway wait for the ticket");
    need(waitFor([&] { return !miner.running; }, 20000), name + ": the ticket ends");
    need(miner.unanswered == 0 && miner.answered == 25, name + ": every exchange of the ticket was answered");
    need(aliveAtTheEnd, name + ": the gateway outlives the ticket");
    need(waitFor([&] { return !computer.alive(); }, 1500), name + ": then it stops at once, before the window is released");
    need(!window->isVisible(), name + ": the window is gone");
    waitFor([] { return false; }, 200);
    need(!computer.alive(), name + ": it does not come back");
    QElapsedTimer release;
    release.start();
    window.reset();
    need(release.elapsed() < 400, name + ": nothing is left to wait for");
}

// The proof that this test sees a cut ticket: a gateway nobody told about the miner stops with the exchange in hand.
void withoutKnowingWhoMines(Make make, const std::string& name, const QString& self)
{
    Computer computer(self);
    QWidget window;
    Miner miner(computer.folder);
    make(window, computer, {});
    need(waitFor([&] { return computer.alive(); }, 20000), name + ": the gateway runs");
    miner.finishTicket(5);
    window.setProperty("pgn_closing", true);
    need(waitFor([&] { return miner.unanswered > 0; }, 20000), name + ": a gateway stopped too early leaves the ticket without an answer");
}

// A close that is given up: the gateway that had stopped comes back.
void closeGivenUp(Make make, const std::string& name, const QString& self)
{
    Computer computer(self);
    QWidget window;
    make(window, computer, {});
    need(waitFor([&] { return computer.alive(); }, 20000), name + ": the gateway runs");
    window.setProperty("pgn_closing", true);
    need(waitFor([&] { return !computer.alive(); }, 1500), name + ": nobody mines: it stops at once");
    waitFor([] { return false; }, 3000);
    need(!computer.alive(), name + ": and stays stopped while the window closes");
    window.setProperty("pgn_closing", false);
    need(waitFor([&] { return computer.alive(); }, 10000), name + ": the close was given up: it serves again");
}
} // namespace

namespace pgn::ui {
void readWalletLocalConnection(QWidget*, std::function<void(QJsonObject, QString)> done)
{
    done({{"schema", "PGN_CORE_LOCAL_CONNECTION_V1"}, {"genesis", genesis}, {"rpc_port", 1}, {"cookie_file", nodeFile}}, {});
}
}

int main(int argc, char** argv)
{
    if (argc > 1 && QByteArray(argv[1]).startsWith("--serve-")) return standIn(argc, argv);
    QApplication app(argc, argv);
    QApplication::setQuitOnLastWindowClosed(false);
    const auto self = QCoreApplication::applicationFilePath();
    try {
        closingWithATicket(gold, "full node", self);
        closingWithATicket(light, "Light Miner", self);
        withoutKnowingWhoMines(gold, "full node", self);
        withoutKnowingWhoMines(light, "Light Miner", self);
        closeGivenUp(gold, "full node", self);
        closeGivenUp(light, "Light Miner", self);
    } catch (const std::exception& error) {
        std::cerr << "FAIL after " << checks << " checks: " << error.what() << "\n";
        return 1;
    }
    std::cout << "PASS gateway close: " << checks << " checks\n";
    return 0;
}
