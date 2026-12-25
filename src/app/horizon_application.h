#pragma once

#include "diagnostics/event_costs.h"
#include "diagnostics/flight_recorder.h"

#include <QApplication>
#include <QJsonObject>
#include <QThread>

#include <atomic>
#include <new>

namespace pgn::app {

// A computer with no memory left for a moment (seen on 23 and 24 Dec 2026, while large programs were being built) must
// not close Horizon, its node and its miner: the action that found no memory is dropped, the next ones go on.
// Any other error still ends the program: its state is then unknown, and the crash marker says what it was.
// Each event of the window's thread is timed: see EventCosts. Objects of other threads pass untimed.
class HorizonApplication final : public QApplication {
public:
    using QApplication::QApplication;
    bool notify(QObject* receiver, QEvent* event) override
    {
        if (!receiver || QThread::currentThread() != thread()) return deliver(receiver, event);
        return diagnostics::windowEventCosts().measure(receiver, int(event->type()), [&] { return deliver(receiver, event); });
    }
    int dropped() const { return dropped_.load(); }

private:
    bool deliver(QObject* receiver, QEvent* event)
    {
        try {
            return QApplication::notify(receiver, event);
        } catch (const std::bad_alloc&) {
            dropped_.fetch_add(1);
            try {
                diagnostics::recordTransition("memory", {{"event", "no memory left: an action was dropped"}, {"dropped", dropped_.load()}});
            } catch (...) {
            }
            return false;
        }
    }

    std::atomic<int> dropped_{};
};

} // namespace pgn::app
