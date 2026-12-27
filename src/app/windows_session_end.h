#pragma once
// Windows shuts down, restarts or signs the user out (24 Dec 2026). Windows ends a program as soon as it has answered
// WM_ENDSESSION. Horizon answered at once, and its node died in the middle of its work, ended with Horizon by Horizon's
// own job (horizon_child_job.h). So Horizon answers only once its node and its miners have stopped by themselves. The time is Windows' to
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
inline constexpr int SessionEndCloseMs{3000}; // once they have stopped, for the rest of the close

// What is done, apart from the messages of Windows. `begin` asks the node to stop and Horizon to close, and returns;
// `workEnded` is asked until it says yes. Quitting the application also ends the wait.
class SessionEnd final {
public:
    SessionEnd(std::function<void()> begin, std::function<bool()> workEnded, int limitMs = SessionEndLimitMs,
               int closeMs = SessionEndCloseMs)
        : begin_(std::move(begin)), workEnded_(std::move(workEnded)), limitMs_(limitMs), closeMs_(closeMs) {}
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
            if (!stopped.isValid() && workEnded_()) stopped.start();
            if ((stopped.isValid() && stopped.elapsed() >= closeMs_) || total.elapsed() >= limitMs_) waiting.quit();
        });
        look.start(20);
        waiting.exec();
        return true;
    }

private:
    std::function<void()> begin_;
    std::function<bool()> workEnded_;
    int limitMs_, closeMs_;
    bool started_{};
};

// Installed on the application once its window exists. Does nothing on another system.
// Qt offscreen needs its own native session listener.
class WindowsSessionEnd final : public QAbstractNativeEventFilter {
public:
    WindowsSessionEnd(std::function<quintptr()> window, SessionEnd end, bool offscreen = false)
        : window_(std::move(window)), end_(std::move(end))
    {
#ifdef _WIN32
        // Horizon first, the programs it started after it (they keep the usual 0x280): Windows must not end the node
        // while Horizon is stopping it.
        const BOOL notifiedFirst = SetProcessShutdownParameters(0x3FF, 0);
        if (!offscreen) return;
        ready_ = false;
        if (!notifiedFirst) return;

        instance_ = GetModuleHandleW(nullptr);
        WNDCLASSW definition{};
        definition.lpfnWndProc = &windowProc;
        definition.hInstance = instance_;
        definition.lpszClassName = WindowClass;
        registered_ = RegisterClassW(&definition) != 0;
        if (!registered_) return;

        // Only a top-level window receives broadcast messages. Leave it hidden throughout its lifetime.
        hidden_ = CreateWindowExW(WS_EX_TOOLWINDOW, WindowClass, L"PGN Horizon", WS_OVERLAPPED,
                                  0, 0, 0, 0, nullptr, nullptr, instance_, this);
        ready_ = hidden_ != nullptr;
#else
        Q_UNUSED(offscreen);
#endif
    }

    ~WindowsSessionEnd() override
    {
#ifdef _WIN32
        if (hidden_) DestroyWindow(hidden_);
        if (registered_) UnregisterClassW(WindowClass, instance_);
#endif
    }

    bool ready() const { return ready_; }

    bool nativeEventFilter(const QByteArray&, void* message, qintptr* result) override
    {
#ifdef _WIN32
        const auto* received = static_cast<const MSG*>(message);
        if (received->message == WM_QUERYENDSESSION) {
            // Yes, but not at once: with a reason Windows waits longer than its usual five seconds.
            query(reinterpret_cast<HWND>(window_()));
            if (result) *result = TRUE;
            return true;
        }
        if (received->message == WM_ENDSESSION) {
            // The reason stays until the wait is over: another window is told meanwhile. Then Qt says that Horizon ends.
            const bool waited = finish(received->wParam);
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
    bool ready_{true};

#ifdef _WIN32
    static constexpr wchar_t WindowClass[] = L"PGNHorizonSessionEnd";
    HINSTANCE instance_{};
    HWND hidden_{};
    bool registered_{};

    static void query(HWND window)
    {
        ShutdownBlockReasonCreate(window, L"PGN Horizon is stopping its node safely.");
    }

    bool finish(WPARAM ending, HWND window = nullptr)
    {
        const bool waited = ending && end_.ended();
        if (waited || !ending) ShutdownBlockReasonDestroy(window ? window : reinterpret_cast<HWND>(window_()));
        return waited;
    }

    static LRESULT CALLBACK windowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
    {
        switch (message) {
        case WM_NCCREATE: {
            const auto* creation = reinterpret_cast<const CREATESTRUCTW*>(lParam);
            SetLastError(ERROR_SUCCESS);
            if (!SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(creation->lpCreateParams)) &&
                GetLastError() != ERROR_SUCCESS) return FALSE;
            break;
        }
        case WM_QUERYENDSESSION:
            query(window);
            return TRUE;
        case WM_ENDSESSION:
            if (auto* session = reinterpret_cast<WindowsSessionEnd*>(GetWindowLongPtrW(window, GWLP_USERDATA)))
                session->finish(wParam, window);
            return 0;
        case WM_CLOSE:
            return 0;
        }
        return DefWindowProcW(window, message, wParam, lParam);
    }
#endif
};
} // namespace pgn::app
