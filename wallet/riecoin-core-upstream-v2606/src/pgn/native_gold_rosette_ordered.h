// Copyright (c) 2026 The PGN developers. MIT.
#pragma once

#include <util/threadpool.h>

#include <algorithm>
#include <array>
#include <cassert>
#include <exception>
#include <future>
#include <optional>
#include <system_error>
#include <thread>
#include <utility>

namespace pgn::core {

// The chainstate manager owns the workers and starts and joins them outside
// cs_main. The bounded proof barrier never needs the script or HTTP pools.
class NativeGoldRosetteWork {
public:
    static constexpr std::size_t WINDOW = 16;

private:
    inline static thread_local bool s_executing = false;
    std::optional<ThreadPool> m_pool;
    // One proof per processor of this computer, the caller's included.
    const std::size_t m_width{std::clamp<std::size_t>(std::thread::hardware_concurrency(), 4, WINDOW)};

public:
    class Scope {
        bool m_outer = !std::exchange(s_executing, true);

    public:
        Scope() = default;
        Scope(const Scope&) = delete;
        Scope& operator=(const Scope&) = delete;
        ~Scope() { s_executing = !m_outer; }
    };

    NativeGoldRosetteWork()
    {
        m_pool.emplace("goldrosette");
        try {
            m_pool->Start(m_width - 1);
        } catch (const std::system_error&) {
            // ThreadPool is already constructed and joins even a partial start.
            m_pool.reset();
        }
    }

    bool CanDispatch() const { return m_pool.has_value() && !s_executing; }

    std::size_t Width() const { return m_width; }

    void Stop() { m_pool.reset(); }

    template <typename Run>
    void RunWindow(std::size_t size, const Run& run)
    {
        static_assert(noexcept(run(std::size_t{})));
        assert(m_pool && s_executing && size != 0 && size <= WINDOW);

        std::array<std::future<void>, WINDOW - 1> pending;
        for (std::size_t slot = 0; slot + 1 < size; ++slot) {
            auto queued = m_pool->Submit([&run, slot] {
                Scope worker;
                run(slot);
            });
            if (queued) {
                pending[slot] = std::move(*queued);
                continue;
            }
            run(slot);
        }
        run(size - 1);
        // Even later failures must drain before the prepared inputs disappear.
        // The task records exceptions in its own slot without throwing here.
        for (auto& future : pending) {
            if (future.valid()) future.get();
        }
    }
};

// Only prepare and consume can consult validation state. A preparation
// failure cannot overtake the outcomes of already-prepared earlier claims.
// `quick` says that a prepared claim costs less than waking a worker for it: a window of those stays on this thread.
template <typename Prepare, typename Verify, typename Consume, typename Quick>
bool VerifyNativeGoldRosetteInOrder(std::size_t count, NativeGoldRosetteWork* work,
                                    const Prepare& prepare, const Verify& verify, const Consume& consume, const Quick& quick)
{
    if (!work || !work->CanDispatch() || count < 2) {
        for (std::size_t index = 0; index < count; ++index) {
            auto prepared = prepare(index);
            if (!prepared || !consume(index, verify(index, *prepared))) return false;
        }
        return true;
    }

    NativeGoldRosetteWork::Scope caller;
    using Prepared = decltype(prepare(std::size_t{}));
    using Result = decltype(verify(std::size_t{}, *std::declval<Prepared&>()));
    constexpr auto window = NativeGoldRosetteWork::WINDOW;
    struct Outcome {
        std::optional<Result> result;
        std::exception_ptr error;
    };
    for (std::size_t first = 0; first < count;) {
        std::array<Prepared, window> prepared{};
        std::array<Outcome, window> outcomes{};
        std::exception_ptr preparation_error;
        const auto size = std::min(work->Width(), count - first);
        std::size_t ready = 0;
        try {
            for (; ready < size; ++ready) {
                auto next = prepare(first + ready);
                if (!next) break;
                prepared[ready].emplace(std::move(*next));
            }
        } catch (...) {
            preparation_error = std::current_exception();
        }

        if (ready != 0) {
            const auto judge = [&](std::size_t slot) noexcept {
                auto& outcome = outcomes[slot];
                try {
                    outcome.result.emplace(verify(first + slot, *prepared[slot]));
                } catch (...) {
                    outcome.error = std::current_exception();
                }
            };
            std::size_t known = 0;
            while (known < ready && quick(*prepared[known])) ++known;
            if (known == ready) {
                for (std::size_t slot = 0; slot < ready; ++slot) judge(slot);
            } else {
                work->RunWindow(ready, judge);
            }
        }
        for (std::size_t slot = 0; slot < ready; ++slot) {
            auto& outcome = outcomes[slot];
            if (outcome.error) std::rethrow_exception(outcome.error);
            if (!consume(first + slot, std::move(*outcome.result))) return false;
        }
        if (preparation_error) std::rethrow_exception(preparation_error);
        if (ready != size) return false;
        first += size;
    }
    return true;
}

} // namespace pgn::core
