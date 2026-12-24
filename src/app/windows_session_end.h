#pragma once
// Windows shuts down, restarts or signs the user out (24 Dec 2026). Windows ends a program as soon as it has answered
// WM_ENDSESSION. Horizon answered at once, and its node died in the middle of its work, ended with Horizon by Horizon's
// own job (horizon_child_job.h). So Horizon answers only once its node has stopped by itself. The time is Windows' to
// give: it shows the reason below and waits, or ends everything; `limit` only keeps a node that never stops from
// holding the computer.
#include <QAbstractNativeEventFilter>
#include <QByteArray>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QTimer>
#include <functional>
#include <utility>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace pgn::app {
inline constexpr int SessionEndLimitMs{90000};
inline constexpr int SessionEndCloseMs{3000}; // once the node has stopped, for the rest of the close

// What is done, apart from the messages of Windows. `begin` asks the node to stop and Horizon to close, and returns;
// `nodeStopped` is asked until it says yes. Quitting the application also ends the wait.
class SessionEnd final {
public:
    SessionEnd(std::function<void()> begin, std::function<bool()> nodeStopped, int limitMs = SessionEndLimitMs,
               int closeMs = SessionEndCloseMs)
        : begin_(std::move(begin)), nodeStopped_(std::move(nodeStopped)), limitMs_(limitMs), closeMs_(closeMs) {}
    // Windows says it once to every window of Horizon: the first one waits, the others have nothing to add. True for the
    // one that waited.
    bool ended()
    {
        if (started_) return false;
        started_ = true;
        begin_();
        QEventLoop waiting;
        QElapsedTimer total, stopped;
        total.start();
        QTimer look;
        QObject::connect(&look, &QTimer::timeout, &waiting, [&] {
            if (!stopped.isValid() && nodeStopped_()) stopped.start();
            if ((stopped.isValid() && stopped.elapsed() >= closeMs_) || total.elapsed() >= limitMs_) waiting.quit();
        });
        look.start(20);
        waiting.exec();
        return true;
    }

private:
    std::function<void()> begin_;
    std::function<bool()> nodeStopped_;
    int limitMs_, closeMs_;
    bool started_{};
};

// Installed on the application once its window exists. Does nothing on another system.
class WindowsSessionEnd final : public QAbstractNativeEventFilter {
public:
    WindowsSessionEnd(std::function<quintptr()> window, SessionEnd end) : window_(std::move(window)), end_(std::move(end))
    {
#ifdef _WIN32
        // Horizon first, the programs it started after it (they keep the usual 0x280): Windows must not end the node
        // while Horizon is stopping it.
        SetProcessShutdownParameters(0x3FF, 0);
#endif
    }
    bool nativeEventFilter(const QByteArray&, void* message, qintptr* result) override
    {
#ifdef _WIN32
        const auto* received = static_cast<const MSG*>(message);
        if (received->message == WM_QUERYENDSESSION) {
            // Yes, but not at once: with a reason Windows waits longer than its usual five seconds.
            ShutdownBlockReasonCreate(reinterpret_cast<HWND>(window_()), L"PGN Horizon is stopping its node safely.");
            if (result) *result = TRUE;
            return true;
        }
        if (received->message == WM_ENDSESSION) {
            // The reason stays until the wait is over: another window is told meanwhile. Then Qt says that Horizon ends.
            const bool waited = received->wParam && end_.ended();
            if (waited || !received->wParam) ShutdownBlockReasonDestroy(reinterpret_cast<HWND>(window_()));
            if (result) *result = 0;
            return !waited;
        }
#else
        Q_UNUSED(message);
        Q_UNUSED(result);
#endif
        return false;
    }

private:
    std::function<quintptr()> window_;
    SessionEnd end_;
};
} // namespace pgn::app
