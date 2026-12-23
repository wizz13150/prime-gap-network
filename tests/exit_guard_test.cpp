// Closing Horizon always ends, even when Qt waits for a thread that will never answer (app/exit_guard.h).
#include "app/exit_guard.h"
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QProcess>
#include <QSemaphore>
#include <QThreadPool>
#include <iostream>
#include <stdexcept>

static void check(bool value, const char* what) { if (!value) throw std::runtime_error(what); }
static void again(int status) { std::cout << "last " << status << std::endl; }
static int closing(int argc, char** argv, bool stuck, int status)
{
    static QSemaphore never;
    QCoreApplication app(argc, argv);
    pgn::app::ExitGuard guard(std::chrono::milliseconds(700), again);
    if (stuck) QThreadPool::globalInstance()->start([] { never.acquire(); });
    return guard.status(status);
}
int main(int argc, char** argv)
{
    if (argc == 3) {
        const int status = closing(argc, argv, std::string_view(argv[1]) == "--stuck", std::atoi(argv[2]));
        pgn::app::ExitGuard::released();
        std::cout << "main" << std::endl;
        // Longer than the limit: a closing that ended by itself is never cut afterwards.
        std::this_thread::sleep_for(std::chrono::milliseconds(1200));
        return status;
    }
    try {
        QCoreApplication app(argc, argv);
        const auto run = [&](const QString& how, int status) {
            QProcess child; QElapsedTimer time; time.start();
            child.start(app.applicationFilePath(), {how, QString::number(status)});
            check(child.waitForFinished(20000), "a closing never ended");
            check(child.exitStatus() == QProcess::NormalExit && child.exitCode() == status, "the exit code was lost");
            return std::pair(child.readAllStandardOutput().simplified(), time.elapsed());
        };
        for (const int status : {0, 5}) {
            const auto [stuck, after] = run("--stuck", status);
            check(stuck == "last " + QByteArray::number(status), "a stuck closing did not end by the guard, with its last action once");
            check(after >= 700, "a closing was cut before its limit");
            check(run("--clean", status).first == "main", "a closing that ends by itself was taken by the guard");
        }
        std::cout << "exit guard: PASS" << std::endl;
        return 0;
    } catch (const std::exception& error) { std::cerr << error.what() << std::endl; return 1; }
}
