#pragma once

#include "ui/motion.h"

#include <QTimer>
#include <QWidget>
#include <functional>
#include <utility>

namespace gallery {

class Scene : public QWidget {
public:
    void play(std::function<void()> start, int durationMs)
    {
        start_ = std::move(start);
        durationMs_ = durationMs;
    }

    void later(int ms, std::function<void()> action)
    {
        QTimer::singleShot(ms * speedFactor_, this, std::move(action));
    }

    void start(int speedFactor, std::function<void()> finished)
    {
        speedFactor_ = speedFactor;
        pgn::ui::motion::durationFactor = speedFactor;
        finished_ = std::move(finished);
        if (durationMs_ >= 0) finishIn(durationMs_);
        if (start_) start_();
    }

    void finishIn(int ms)
    {
        later(ms, [this] { if (finished_) std::exchange(finished_, {})(); });
    }

    int speedFactor() const { return speedFactor_; }

private:
    std::function<void()> start_;
    std::function<void()> finished_;
    int durationMs_ = 1000;
    int speedFactor_ = 1;
};

Scene* chainNetworkScene(int number);
Scene* walletSocialScene(int number);
Scene* miningToolsScene(int number);
Scene* numberLensScene(int number);

}  // namespace gallery
