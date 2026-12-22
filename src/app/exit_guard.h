#pragma once
// Closing Horizon always ends (23 Dec 2026). Qt waits without a limit, while the application object is released, for
// the threads of its pools; the disk of ALEX was full when Windows refused one of them, and Horizon stayed in memory
// four minutes with nothing left to do, which also held the installation of an update.
// Declared right after QApplication, this guard is released just before it: the window, the node and every file are
// closed by then. From that moment the process has `limit` to end by itself, or it is ended here.
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <functional>
#include <memory>
#include <mutex>
#include <system_error>
#include <thread>
#include <utility>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace pgn::app {
class ExitGuard {
    struct State {
        std::mutex mutex;
        std::condition_variable wake;
        bool releasing{};
        std::atomic_bool taken{};
        std::atomic_int status{EXIT_FAILURE};
        std::chrono::milliseconds limit{};
        std::function<void(int)> last;
    };
    std::shared_ptr<State> state_;
    static std::shared_ptr<State>& current() { static std::shared_ptr<State> one; return one; }
    [[noreturn]] static void end(int status)
    {
#ifdef _WIN32
        // Not ExitProcess: it runs the end of every library, where a thread that is gone can be waited for again.
        TerminateProcess(GetCurrentProcess(), UINT(status));
#endif
        std::_Exit(status);
    }

public:
    // `last` is what main() would still have done after the release: opening Horizon again when that was asked.
    // The thread is made now, not at the end: the end is when making one may fail.
    explicit ExitGuard(std::chrono::milliseconds limit, std::function<void(int)> last = {})
        : state_(std::make_shared<State>())
    {
        state_->limit = limit;
        state_->last = std::move(last);
        try {
            std::thread([state = state_] {
                {
                    std::unique_lock lock(state->mutex);
                    state->wake.wait(lock, [&] { return state->releasing; });
                }
                std::this_thread::sleep_for(state->limit);
                if (state->taken.exchange(true)) return;
                if (state->last) state->last(state->status);
                end(state->status);
            }).detach();
            current() = state_;
        } catch (const std::system_error&) {}
    }
    ExitGuard(const ExitGuard&) = delete;
    ExitGuard& operator=(const ExitGuard&) = delete;
    ~ExitGuard()
    {
        { const std::lock_guard lock(state_->mutex); state_->releasing = true; }
        state_->wake.notify_all();
    }
    int status(int value) { state_->status = value; return value; }
    // The release is over: main() goes on. When the guard has just taken the end, it is left to finish it.
    static void released()
    {
        const auto state = std::exchange(current(), nullptr);
        if (state && state->taken.exchange(true)) for (;;) std::this_thread::sleep_for(std::chrono::seconds(1));
    }
};
}
