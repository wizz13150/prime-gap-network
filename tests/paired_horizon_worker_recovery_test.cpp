#include "app/horizon_light_worker.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QTemporaryDir>
#include <QThread>

#include <iostream>
#include <stdexcept>
#include <vector>

static void require(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}

static int transport(const QStringList& arguments, qsizetype modeIndex)
{
    const auto mode = arguments.at(modeIndex + 1);
    QFile launches(arguments.at(modeIndex + 2));
    if (!launches.open(QIODevice::ReadWrite | QIODevice::Append)) return 3;
    const bool first = launches.size() == 0;
    launches.write("launch\n");
    launches.close();

    if (mode == "auth") {
        std::cerr << "Permission denied (publickey)." << std::endl;
        return 255;
    }
    if (mode == "drop" && first) {
        std::cerr << "ssh: connect to host paired port 22: Connection timed out" << std::endl;
        return 255;
    }
    std::cout << R"({"schema":"PGN_LIGHT_WORKER_V1","phase":"computing","message":"Computing"})" << std::endl;
    if (mode == "drop-live" && first) {
        std::cerr << "client_loop: send disconnect: Broken pipe" << std::endl;
        return 255;
    }
    std::string command;
    return std::getline(std::cin, command) && command == "stop" ? 0 : 3;
}

int main(int argc, char** argv) try
{
    QStringList arguments;
    for (int i = 1; i < argc; ++i) arguments.append(QString::fromLocal8Bit(argv[i]));
    const auto modeIndex = arguments.indexOf("--fixture-mode");
    if (modeIndex >= 0) return transport(arguments, modeIndex);
    QApplication app(argc, argv);
    QTemporaryDir temp;
    require(temp.isValid(), "Could not create the test directory");
    auto program = temp.filePath("ssh"
#ifdef Q_OS_WIN
                                 ".exe"
#endif
    );
    require(QFile::copy(QCoreApplication::applicationFilePath(), program), "Could not stage the transport fixture");

    const auto wait = [&](auto predicate, int deadline = 4200) {
        QElapsedTimer timer;
        timer.start();
        while (!predicate() && timer.elapsed() < deadline) {
            app.processEvents();
            QThread::msleep(4);
        }
        return predicate();
    };
    for (const QString mode : {"drop-and-resume", "drop-live", "drop-and-stop", "auth"}) {
        QPushButton button;
        QLabel status;
        const auto launches = temp.filePath(mode + ".log");
        const auto fixtureMode = mode == "auth" || mode == "drop-live" ? mode : QStringLiteral("drop");
        pgn::app::HorizonLightWorker worker(
            &app, temp.path(), temp.filePath(mode), {}, &button, &status, QProcessEnvironment::systemEnvironment(),
            pgn::app::HorizonC3Command{program, {"--fixture-mode", fixtureMode, launches}});
        std::vector<int> delays;
        int finished = 0;
        int observations = 0;
        worker.onReconnecting = [&](int delay) { delays.push_back(delay); };
        worker.onFinished = [&] { ++finished; };
        worker.onObservation = [&](const QJsonObject&) { ++observations; };
        require(worker.start(), "Start request was refused");
        if (mode == "auth") {
            require(wait([&] { return finished == 1; }), "Authentication refusal was not terminal");
            require(!worker.requested() && delays.empty(), "Authentication refusal scheduled a retry");
        } else {
            require(wait([&] { return worker.reconnecting(); }), "Transport loss did not schedule recovery");
            require(worker.requested() && delays.size() == 1, "Transport loss discarded ON or repeated scheduling");
            if (mode == "drop-and-stop") {
                worker.requestStop();
            } else {
                const int expectedObservations = mode == "drop-live" ? 2 : 1;
                require(wait([&] { return observations == expectedObservations; }),
                        "Worker did not resume through the replacement transport");
                require(worker.requested() && !worker.reconnecting() && finished == 0, "Recovery looked like a stop");
                worker.requestStop();
            }
            require(wait([&] { return finished == 1; }), "Explicit OFF did not end worker recovery");
        }
        require(!worker.requested(), "OFF failed to clear the requested state");
        require(!wait([&] { return worker.running() || worker.reconnecting(); }, 1200), "Worker reopened after stopping");
        QFile received(launches);
        require(received.open(QIODevice::ReadOnly), "No transport was launched");
        const int expected = mode == "drop-and-resume" || mode == "drop-live" ? 2 : 1;
        require(received.readAll().count('\n') == expected, "Unexpected duplicate transport");
    }
    std::cout << "PASS paired Horizon worker recovery, explicit OFF, authentication refusal" << std::endl;
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << std::endl;
    return 1;
}
