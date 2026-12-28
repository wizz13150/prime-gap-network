#include "app/windows_session_end.h"
#include "ui/mining_audit_close.h"
#include <QApplication>
#include <QFile>
#include <QMainWindow>
#include <QTextStream>
using namespace pgn;
namespace {
int failures{};
void check(bool held, const char* what)
{
    if (held) return;
    ++failures;
    QTextStream(stderr) << "FAILED: " << what << '\n';
}
}
// Argument: src/app/main.cpp, where the answer to Windows is installed.
int main(int argc, char** argv)
{
    QApplication application(argc, argv);
    application.setQuitOnLastWindowClosed(false);
    QElapsedTimer clock;
    {
        int begun{};
        bool stopped{};
        app::SessionEnd end([&] { ++begun; QTimer::singleShot(300, &application, [&] { stopped = true; }); },
                            [&] { return stopped; }, 5000, 50);
        clock.start();
        end.ended();
        check(stopped && begun == 1, "Windows is answered only once the node has stopped by itself");
        check(clock.elapsed() < 4000, "and as soon as it has");
        clock.start();
        end.ended();
        check(begun == 1 && clock.elapsed() < 50, "the same message to another window of Horizon starts nothing again");
    }
    {
        app::SessionEnd end([] {}, [] { return false; }, 400, 50);
        clock.start();
        end.ended();
        check(clock.elapsed() >= 390 && clock.elapsed() < 4000, "a node that never stops does not hold the computer");
    }
    {
        app::SessionEnd end([&] { QTimer::singleShot(100, &application, &QCoreApplication::quit); }, [] { return false; }, 5000, 50);
        clock.start();
        QTimer::singleShot(0, &application, [&] { end.ended(); });
        application.exec();
        check(clock.elapsed() < 4000, "once Horizon has closed there is nothing left to wait for");
    }
    {
        // An ordinary close waits minutes for the last audit openings: not when Windows is leaving.
        QMainWindow window;
        window.show();
        int workerStops{};
        new ui::MiningWorkerCloseGuard(&window, [&] { ++workerStops; return true; });
        new ui::MiningAuditClose(&window, [] { return true; }, [](std::function<void(int)>) {}, [](const QString&) {}, [] {});
        check(!window.close() && !workerStops, "an ordinary close waits for the audit openings");
        window.setProperty("pgn_session_ending", true);
        check(window.close() && workerStops == 1, "the end of the session does not");
    }
    QFile source(argc > 1 ? QString::fromLocal8Bit(argv[1]) : QString{});
    const auto text = source.open(QIODevice::ReadOnly) ? source.readAll() : QByteArray{};
    check(text.contains("installNativeEventFilter(&sessionEnd)"), "Horizon listens to the end of the session");
    check(text.contains("*gatewayStillUsed=[others=*gatewayStillUsed,worker=QPointer(stream)]"), "a second card does not hide the first one");
    check(text.contains("return *nodeStopped&&!(*gatewayStillUsed&&(*gatewayStillUsed)())"), "and answers Windows once the node and every miner have ended");
    if (!failures) QTextStream(stdout) << "windows-session-end: ok\n";
    return failures;
}
