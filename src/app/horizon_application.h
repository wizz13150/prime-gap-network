#pragma once

#include "diagnostics/event_costs.h"

#include <QApplication>
#include <QThread>

namespace pgn::app {
// The application, with each event of the window's thread timed: see EventCosts. Objects of other threads pass untouched.
class HorizonApplication final : public QApplication {
public:
    using QApplication::QApplication;

    bool notify(QObject* receiver, QEvent* event) override
    {
        if (!receiver || QThread::currentThread() != thread()) return QApplication::notify(receiver, event);
        return diagnostics::windowEventCosts().measure(receiver, int(event->type()),
                                                       [&] { return QApplication::notify(receiver, event); });
    }
};
} // namespace pgn::app
