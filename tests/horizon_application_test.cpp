// Horizon goes on when the computer has no memory left for a moment, and still stops on any other error.
#include "app/horizon_application.h"

#include <QTimer>

#include <cstdio>
#include <stdexcept>

int main(int argc, char** argv)
{
    pgn::app::HorizonApplication app(argc, argv);
    int went = 0;
    QTimer::singleShot(0, &app, [] { throw std::bad_alloc(); });
    QTimer steady;
    QObject::connect(&steady, &QTimer::timeout, &app, [&] {
        if (++went == 2) throw std::bad_alloc();  // the same timer comes back after its own failure
        if (went == 5) app.exit(0);
    });
    steady.start(5);
    QTimer::singleShot(5000, &app, [&app] { app.exit(1); });
    const int code = app.exec();
    bool other = false;
    try {
        struct Asked : QEvent { Asked() : QEvent(QEvent::User) {} } asked;
        struct Target : QObject { bool event(QEvent*) override { throw std::runtime_error("another error"); } } target;
        QCoreApplication::sendEvent(&target, &asked);
    } catch (const std::runtime_error&) {
        other = true;
    }
    const bool good = code == 0 && went == 5 && app.dropped() == 2 && other;
    std::printf("%s went on %d times, %d actions dropped, another error %s\n", good ? "PASS" : "FAIL", went, app.dropped(), other ? "still told" : "hidden");
    return good ? 0 : 1;
}
