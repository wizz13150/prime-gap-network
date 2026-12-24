#pragma once

#include "diagnostics/flight_recorder.h"

#include <QApplication>
#include <QJsonObject>

#include <atomic>
#include <new>

namespace pgn::app {

// A computer with no memory left for a moment (seen on 23 and 24 Dec 2026, while large programs were being built) must
// not close Horizon, its node and its miner: the action that found no memory is dropped, the next ones go on.
// Any other error still ends the program: its state is then unknown, and the crash marker says what it was.
class HorizonApplication final : public QApplication {
public:
    using QApplication::QApplication;
    bool notify(QObject* receiver, QEvent* event) override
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
    int dropped() const { return dropped_.load(); }

private:
    std::atomic<int> dropped_{};
};

} // namespace pgn::app
