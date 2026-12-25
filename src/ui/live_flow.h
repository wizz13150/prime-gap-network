#pragma once
// Exchanges that cross the links of a picture while it is open (Alex, 25 Dec 2026: "on doit voir les communications
// reelles dans l'animation en temps reel"). A dot is always something that was counted: an exchange that was just read
// (send), or a rate that a node announced, replayed at that rate (setRate). The denser the dots, the more requests: the
// convention of Kiali's traffic animation (kiali.io/docs/features/topology, Traffic Animation).
// Nothing runs when the widget is hidden, minimised, or when Windows shows no animations.
#include "ui/motion.h"

#include <QElapsedTimer>
#include <QEvent>
#include <QTimer>
#include <QWidget>
#include <algorithm>
#include <cmath>
#include <functional>
#include <vector>

namespace pgn::ui {
class LiveFlow final : public QObject {
public:
    static constexpr int CrossMs = 1600, FrameMs = 33, MostDots = 160;
    static constexpr double MostPerSecond = 6;  // beyond this the eye sees a line: the figure beside it says the rest
    struct Dot { int link{}; bool back{}; double at{}, size{}; bool news{}; };

    explicit LiveFlow(QWidget* on) : QObject(on), on_(on)
    {
        timer_.setInterval(FrameMs);
        timer_.setTimerType(Qt::PreciseTimer);
        connect(&timer_, &QTimer::timeout, this, [this] { step(int(clock_.restart())); });
        on->installEventFilter(this);
    }
    std::function<void()> onStep;

    // The links are the nodes of the picture, in its order. perMinute < 0: nothing announced.
    void setRates(const std::vector<double>& perMinute)
    {
        rates_.resize(perMinute.size());
        for (std::size_t i = 0; i < perMinute.size(); ++i) rates_[i].perSecond = std::min(MostPerSecond, std::max(0., perMinute[i]) / 60);
        run();
    }
    // Another set of nodes: the dots under way belong to links that moved.
    void reset() { sent_.clear(); rates_.clear(); run(); }
    // One exchange that was just counted. Several of one reading leave one after the other: their order is not known.
    void send(int link, bool back, qint64 bytes, int delayMs = 0, bool news = false)
    {
        if (!motion::Motion::possible(on_) || sent_.size() >= std::size_t(MostDots)) return;
        sent_.push_back({link, back, double(-delayMs), 2.2 + std::min(2.4, std::log10(1. + double(std::max<qint64>(0, bytes)) / 200.)), news});
        run();
    }
    bool running() const { return timer_.isActive(); }
    // A test looks at the picture some milliseconds later.
    void step(int ms)
    {
        if (!motion::Motion::possible(on_)) { sent_.clear(); timer_.stop(); return; }
        ms = std::clamp(ms, 0, timer_.interval() + 250);  // after a pause the dots go on from where they were
        for (auto& dot : sent_) dot.at += ms;
        for (std::size_t i = 0; i < rates_.size(); ++i) {
            auto& rate = rates_[i];
            if (rate.perSecond <= 0) continue;
            rate.due += rate.perSecond * ms / 1000.;
            for (; rate.due >= 1; rate.due -= 1)
                if (sent_.size() < std::size_t(MostDots)) sent_.push_back({int(i), false, 0, 2.6, false});
        }
        std::erase_if(sent_, [](const Dot& dot) { return dot.at >= CrossMs; });
        if (onStep) onStep();
        run();
    }
    // Where each dot is on its link, 0 to 1.
    template <class Draw> void each(Draw&& draw) const
    {
        for (const auto& dot : sent_) if (dot.at >= 0) draw(dot, dot.at / CrossMs);
    }
    std::size_t dots() const { return sent_.size(); }
    std::size_t flowing() const { return std::size_t(std::count_if(sent_.begin(), sent_.end(), [](const Dot& dot) { return dot.at >= 0; })); }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (watched == on_ && event->type() == QEvent::Hide) { sent_.clear(); timer_.stop(); }
        if (watched == on_ && event->type() == QEvent::Show) QTimer::singleShot(0, this, [this] { run(); });
        return false;
    }

private:
    struct Rate { double perSecond{}, due{.5}; };
    void run()
    {
        const bool busy = !sent_.empty() || std::any_of(rates_.begin(), rates_.end(), [](const Rate& rate) { return rate.perSecond > 0; });
        if (!busy || !motion::Motion::possible(on_)) return timer_.stop();
        // Between two dots nothing moves: the next look is when the next one leaves.
        int next = FrameMs;
        if (sent_.empty()) {
            next = 60'000;
            for (const auto& rate : rates_) if (rate.perSecond > 0) next = std::min(next, int(1000 * (1 - rate.due) / rate.perSecond) + 1);
            next = std::max(next, int(FrameMs));
        }
        if (!timer_.isActive()) { clock_.start(); timer_.start(next); }
        else if (timer_.interval() != next) timer_.setInterval(next);
    }
    QWidget* on_;
    QTimer timer_;
    QElapsedTimer clock_;
    std::vector<Dot> sent_;
    std::vector<Rate> rates_;
};
}  // namespace pgn::ui
