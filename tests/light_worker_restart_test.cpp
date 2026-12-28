#include "app/horizon_card_workers.h"
#include "app/horizon_light_worker.h"
#if __has_include("app/horizon_error_boxes.h")
#include "app/horizon_error_boxes.h"
#define PGN_HAS_ERROR_BOXES
#endif

#include <QApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QTemporaryDir>
#include <QThread>

#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <vector>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

// This program also plays the mining worker: it fails as told by its environment.
static int worker()
{
    const auto mode = qEnvironmentVariable("PGN_FIXTURE_MODE");
    QFile launches(qEnvironmentVariable("PGN_FIXTURE_LOG"));
    if (!launches.open(QIODevice::ReadWrite | QIODevice::Append)) return 3;
    const qint64 previous = launches.size() / 7;
    launches.write("launch\n");
    launches.close();
    const auto say = [](const char* message, const char* extra = "") {
        std::cout << R"({"schema":"PGN_LIGHT_WORKER_V1","message":")" << message << '"' << extra << '}' << std::endl;
    };
    const auto failures = qEnvironmentVariableIntValue("PGN_FIXTURE_FAILURES");
    if (previous < failures) {
        if (mode == "admission") {
            say("Light Miner needs attention · GPU is busy");
            return 78;
        }
        if (mode == "engine") {
            say("Light Miner needs attention · CalledProcessError");
            return 1;
        }
        if (mode == "gateway") {
            say("Light Miner needs attention · WorkConnectionError");
            return 1;
        }
        if (mode == "silent") return 7;
        if (mode == "crash") {
#ifdef Q_OS_WIN
            // A real access violation, only when no error box can open on the screen.
            if (!(GetErrorMode() & SEM_NOGPFAULTERRORBOX)) return 8;
#endif
            int* volatile nothing = nullptr;
            *nothing = 1;
        }
        if (mode == "brief-run") QThread::msleep(400);
        if (mode == "brief-run") return 1;
    }
    if (mode == "exchange")
        say("", R"(,"gateway_exchange":{"host":"node.example","port":8443,"seconds":0.25,"refused":false})");
    say("Computing", R"(,"phase":"computing")");
    if (mode == "clean") return 0;
    std::string command;
    const bool stop = bool(std::getline(std::cin, command)) && command == "stop";
    QFile received(qEnvironmentVariable("PGN_FIXTURE_LOG") + ".command");
    if (received.open(QIODevice::WriteOnly)) received.write(command.c_str());
    received.close();
    return mode == "stop-fails" ? 1 : stop ? 0 : 3;
}

static int failed = 0;
static void check(bool condition, const QString& what)
{
    if (condition) return;
    ++failed;
    std::cout << "FAIL " << what.toStdString() << std::endl;
}

// Lets the same scenarios run against a worker that has no automatic restart.
template <class Worker> static void hurry(Worker& worker, int first, int longest, int lasting)
{
    if constexpr (requires { worker.firstRestartMs; }) {
        worker.firstRestartMs = first;
        worker.longestRestartMs = longest;
        worker.lastingRunMs = lasting;
    }
}

int main(int argc, char** argv)
{
    if (qEnvironmentVariableIsSet("PGN_FIXTURE_MODE")) return worker();
#ifdef Q_OS_WIN
    SetErrorMode(0); // A terminal may have passed its own choice on.
#endif
#ifdef PGN_HAS_ERROR_BOXES
    pgn::app::endCrashedProgramsAtOnce();
#endif
    QApplication app(argc, argv);
    QTemporaryDir temp;
    const auto suffix = QStringLiteral(
#ifdef Q_OS_WIN
        ".exe"
#endif
    );
    const auto program = temp.filePath("EngineRuntime/light/pgn-light-worker" + suffix);
    if (!QDir().mkpath(QFileInfo(program).path()) || !QFile::copy(QCoreApplication::applicationFilePath(), program)) {
        std::cout << "Could not stage the fake worker" << std::endl;
        return 1;
    }
    const auto wait = [&](auto predicate, int deadline = 20000) {
        QElapsedTimer timer;
        timer.start();
        while (!predicate() && timer.elapsed() < deadline) {
            app.processEvents();
            QThread::msleep(2);
        }
        return bool(predicate());
    };

    struct Run {
        QPushButton button;
        Run() { button.setCheckable(true); }
        QLabel status;
        QString log;
        std::vector<int> delays;
        QStringList messages;
        int finished{0}, computing{0};
        bool allowed{true};
        std::unique_ptr<pgn::app::HorizonLightWorker> worker;
        int launches() const
        {
            QFile file(log);
            return file.open(QIODevice::ReadOnly) ? int(file.readAll().count('\n')) : 0;
        }
    };
    int number = 0;
    const auto prepare = [&](const QString& mode, int failures, int first = 60, int longest = 400, int lasting = 60000) {
        auto run = std::make_unique<Run>();
        run->log = temp.filePath(QString("launches-%1.log").arg(++number));
        auto environment = QProcessEnvironment::systemEnvironment();
        environment.insert("PGN_FIXTURE_MODE", mode);
        environment.insert("PGN_FIXTURE_LOG", run->log);
        environment.insert("PGN_FIXTURE_FAILURES", QString::number(failures));
        run->worker = std::make_unique<pgn::app::HorizonLightWorker>(
            nullptr, temp.path(), temp.filePath("state"), "00", &run->button, &run->status, environment);
        hurry(*run->worker, first, longest, lasting);
        auto* it = run.get();
        run->worker->onReconnecting = [it](int delay) {
            it->delays.push_back(delay);
            it->messages.append(it->status.text());
        };
        run->worker->onFinished = [it] { ++it->finished; };
        run->worker->onObservation = [it](const QJsonObject& packet) { it->computing += packet.value("phase") == "computing"; };
        run->worker->canReconnect = [it] { return it->allowed; };
        return run;
    };
    const auto stop = [&](Run& run, const QString& name) {
        run.worker->requestStop();
        check(wait([&] { return run.finished == 1; }), name + ": OFF did not stop the miner");
        const int launches = run.launches();
        wait([] { return false; }, 700);
        check(run.launches() == launches && !run.worker->running() && !run.worker->requested() &&
                  !run.worker->reconnecting() && !run.button.isChecked() && run.finished == 1,
              name + ": the miner came back after OFF");
    };

    for (const QString mode : {"engine", "gateway", "silent", "crash"}) {
        auto run = prepare(mode, 3);
        run->worker->start();
        check(wait([&] { return run->computing == 1; }), mode + ": mining did not resume after three failures");
        check(run->finished == 0 && run->worker->requested() && !run->worker->reconnecting() && run->button.isChecked(),
              mode + ": the failures turned mining OFF");
        check(run->delays == std::vector<int>({60, 120, 240}), mode + ": the wait does not double");
        const auto expected = QString(mode == "engine" ? "GPU engine crashed" : mode == "gateway" ? "Gateway refused the request" :
                                      mode == "silent" ? "Miner stopped (code 7)" :
#ifdef Q_OS_WIN
                                                         "Miner crashed (0xC0000005)") +
#else
                                                         "Miner crashed (0x0000000B)") +
#endif
                              " · retrying in 1 s";
        check(run->messages.value(0) == expected, mode + ": message is \"" + run->messages.value(0) + '"');
        check(run->messages.value(2) == expected + " (3)", mode + ": third message is \"" + run->messages.value(2) + '"');
        stop(*run, mode);
    }
    {
        auto run = prepare("admission", 1, 20, 40);
        run->worker->start();
        check(wait([&] { return run->finished || run->computing; }), "admission: first launch did not settle");
        wait([] { return false; }, 300);
        check(run->finished == 1 && run->launches() == 1 && run->delays.empty() &&
              run->worker->admissionRefused() && !run->worker->requested() && !run->button.isChecked(),
              "admission: refusal was retried without a new request");
        run->finished = 0;
        check(run->worker->start() && wait([&] { return run->computing == 1; }) && run->launches() == 2 &&
              !run->worker->admissionRefused(), "admission: manual retry did not start");
        stop(*run, "admission retry");
    }
    {
        auto run = prepare("engine", 1000, 20, 60);
        run->worker->start();
        check(wait([&] { return run->launches() >= 12; }, 20000), "endless failure: the miner gave up");
        check(run->worker->requested() && run->delays.size() > 2 && run->delays.at(0) == 20 && run->delays.at(1) == 40 &&
                  run->delays.back() == 60, "endless failure: the wait is not bounded");
        stop(*run, "endless failure");
    }
    {
        auto run = prepare("engine", 0);
        check(QFile::rename(program, program + ".away"), "missing program: could not set it aside");
        run->worker->start();
        wait([] { return false; }, 300);
        check(run->worker->requested() && run->finished == 0, "missing program: the miner gave up");
        QFile::rename(program + ".away", program);
        check(wait([&] { return run->computing == 1; }), "missing program: mining did not resume when it came back");
        stop(*run, "missing program");
    }
    {
        auto run = prepare("engine", 1, 60000, 60000);
        run->worker->start();
        check(wait([&] { return run->worker->reconnecting(); }), "OFF during the wait: no wait");
        stop(*run, "OFF during the wait");
        check(run->launches() == 1 && run->status.text() == "Light Miner stopped", "OFF during the wait: not a plain stop");
    }
    {
        auto run = prepare("engine", 1, 60000, 60000);
        run->worker->start();
        check(wait([&] { return run->worker->reconnecting(); }), "ON during the wait: no wait");
        run->worker->start();
        check(wait([&] { return run->computing == 1; }), "ON during the wait: the miner did not start at once");
        stop(*run, "ON during the wait");
    }
    {
        auto run = prepare("engine", 1, 40, 40);
        run->allowed = false;
        run->worker->start();
        check(wait([&] { return run->worker->reconnecting(); }), "guard: no wait");
        wait([] { return false; }, 400);
        check(run->launches() == 1 && run->worker->requested(), "guard: the miner ignored a closing or updating Horizon");
        run->allowed = true;
        check(wait([&] { return run->computing == 1; }), "guard: mining did not resume when allowed again");
        stop(*run, "guard");
    }
    {
        auto run = prepare("brief-run", 3, 60, 400, 200);
        run->worker->start();
        check(wait([&] { return run->computing == 1; }), "lasting run: mining did not resume");
        check(run->delays == std::vector<int>({60, 60, 60}), "lasting run: the wait did not start over");
        stop(*run, "lasting run");
    }
    {
        // The miner times each exchange with its full node; Horizon takes it as a measure, not a step.
        auto run = prepare("exchange", 0);
        QList<pgn::ui::GatewayExchange> exchanges;
        int observed = 0;
        run->worker->onGatewayExchange = [&](const pgn::ui::GatewayExchange& exchange) { exchanges.append(exchange); };
        run->worker->onObservation = [&, it = run.get()](const QJsonObject& packet) {
            ++observed;
            it->computing += packet.value("phase") == "computing";
        };
        run->worker->start();
        check(wait([&] { return run->computing == 1; }), "exchange: did not start");
        check(exchanges.size() == 1 && exchanges.value(0).host == "node.example" &&
                  qFuzzyCompare(exchanges.value(0).seconds, 0.25) && !exchanges.value(0).refused,
              "exchange: the timed exchange did not reach Horizon");
        check(observed == 1 && run->status.text() == "Computing", "exchange: the measure was taken for a step of the miner");
        stop(*run, "exchange");
    }
    {
        // Plan 81: a node still preparing its own gateway is a wait, not a failure.
        auto run = prepare("engine", 0);
        run->worker->preparingCheckMs = 40;
        bool ready = false;
        int asked = 0;
        run->worker->beforeLaunch = [&](QProcessEnvironment&) {
            ++asked;
            return ready ? QString{} : QStringLiteral("Preparing this node's gateway");
        };
        run->worker->start();
        check(wait([&] { return asked >= 5; }), "preparing: Horizon did not look again");
        check(run->launches() == 0 && run->worker->preparing() && run->worker->requested() && run->button.isChecked() &&
                  run->finished == 0, "preparing: the wait was not held as an ON request");
        check(run->delays == std::vector<int>({0}), "preparing: the wait was counted as reconnections");
        check(run->status.text() == "Preparing this node's gateway" && !pgn::ui::miningMessageIsProblem(run->status.text()),
              "preparing: shown as a problem, \"" + run->status.text() + '"');
        ready = true;
        check(wait([&] { return run->computing == 1; }), "preparing: mining did not start once the node was ready");
        check(!run->worker->preparing() && run->launches() == 1, "preparing: still waiting after the start");
        stop(*run, "preparing");
    }
    {
        // A failure, then this node is not ready at the next try: the old countdown never writes over the wait.
        auto run = prepare("engine", 1, 60, 400);
        run->worker->preparingCheckMs = 40;
        bool ready = false;
        run->worker->beforeLaunch = [&](QProcessEnvironment&) {
            if (run->launches() == 0) return QString{};
            return ready ? QString{} : QStringLiteral("Preparing this node's gateway");
        };
        run->worker->start();
        check(wait([&] { return run->worker->preparing(); }), "failure then preparing: no wait");
        bool steady = true;
        wait([&] {
            steady = steady && run->status.text() == "Preparing this node's gateway";
            return false;
        }, 1500);
        check(steady, "failure then preparing: an old countdown wrote over the wait, \"" + run->status.text() + '"');
        ready = true;
        check(wait([&] { return run->computing == 1; }), "failure then preparing: mining did not start once ready");
        stop(*run, "failure then preparing");
    }
    {
        auto run = prepare("engine", 0);
        run->worker->preparingCheckMs = 40;
        run->worker->beforeLaunch = [](QProcessEnvironment&) { return QStringLiteral("Preparing this node's gateway"); };
        run->worker->start();
        check(wait([&] { return run->worker->preparing(); }), "OFF while preparing: no wait");
        stop(*run, "OFF while preparing");
        check(run->launches() == 0 && !run->worker->preparing() && run->status.text() == "Light Miner stopped",
              "OFF while preparing: not a plain stop");
    }
    {
        auto run = prepare("stop-fails", 0);
        run->worker->start();
        check(wait([&] { return run->computing == 1; }), "OFF with an error: did not start");
        stop(*run, "OFF with an error");
    }
    {
        auto run = prepare("clean", 0);
        run->worker->start();
        check(wait([&] { return run->finished == 1; }), "finished work: not finished");
        wait([] { return false; }, 300);
        check(run->launches() == 1 && !run->worker->requested(), "finished work: the miner was launched again");
    }
    {
        // Every other card waits for this node's own gateway like the attached one, then mines there (WIZZ, 24 Dec 2026).
        const auto log = temp.filePath("launches-card.log");
        const QString card = "GPU-33f44d5c-91e4-6ab6-1e45-8c93135fd265";
        QDir().mkpath(temp.filePath("cards"));
        pgn::app::HorizonCardWorkers cards(nullptr, temp.path(), temp.filePath("cards"), "00");
        cards.environment = [&] {
            auto environment = QProcessEnvironment::systemEnvironment();
            environment.insert("PGN_FIXTURE_MODE", "engine");
            environment.insert("PGN_FIXTURE_FAILURES", "0");
            return environment;
        };
        bool ready = false;
        int computing = 0, stopped = 0;
        QStringList events;
        cards.preparingCheckMs = 50;
        cards.beforeLaunch = [&](QProcessEnvironment& environment) {
            if (!ready) return QStringLiteral("Preparing this node's gateway");
            environment.insert("PGN_FIXTURE_LOG", log);  // stands for the address of the gateway
            return QString{};
        };
        cards.onObservation = [&](const QString& id, const QJsonObject& packet) { computing += id == card && packet.value("phase") == "computing"; };
        cards.onDiagnostic = [&](const QString& id, const QString& event, const QJsonObject&) { if (id == card) events << event; };
        cards.onAllStopped = [&] { ++stopped; };
        check(cards.start(card, 86).isEmpty(), "a second card was refused");
        wait([] { return false; }, 300);
        check(cards.running(card) && !cards.anyRunning() && !QFile::exists(log), "a second card did not wait for the gateway");
        ready = true;
        check(wait([&] { return computing == 1; }), "a second card did not mine once the gateway was ready");
        check(events.contains("launched"), "the launch of a second card left no trace");
        const auto state = [&] { return cards.worker(card)->cardState({{"ticket_id", "t"}, {"work_role", "search"}}, "e", true, true); };
        check(state().value("pgn_device_enabled") == true && state().value("pgn_device_drain_available") == true,
              "a second card does not say it can stop after its ticket");
        check(cards.drain(card), "a second card refused to stop after its ticket");
        check(state().value("pgn_device_draining") == true,
              "a second card does not say it ends with this ticket");
        cards.stop(card);
        check(wait([&] { return stopped == 1; }) && !cards.running(card), "a second card did not stop");
    }
    std::cout << (failed ? "FAILED light worker restart" : "PASS light worker restart") << std::endl;
    return failed ? 1 : 0;
}
