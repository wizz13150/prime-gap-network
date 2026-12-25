#pragma once
#include "ui/startup_picture.h"

#include <QGuiApplication>
#include <QIcon>
#include <QScreen>
#include <QString>

#include <functional>
#include <memory>
#include <utility>

namespace pgn::ui {
// The window on screen, moved by its own thread: opening Horizon keeps the interface thread busy for seconds at a time,
// and a picture drawn by it would stand still (startup_screen.cpp).
class StartupScreen {
public:
    virtual ~StartupScreen() = default;
    virtual void show(const StartupPicture& picture, int step) = 0;
    virtual void leave() = 0;   // Fades out without holding the interface.
    static std::unique_ptr<StartupScreen> open(const QRect& place, qreal ratio);
};

// Counts real startup milestones, never elapsed time or blockchain sync.
class StartupWindow final {
    bool enabled_{};
    qreal ratio_{1};
    QRect place_;
    StartupPicture picture_;
    std::unique_ptr<StartupScreen> screen_;
public:
    explicit StartupWindow(bool minimized) : enabled_(!minimized)
    {
        const auto* screen = QGuiApplication::primaryScreen();
        if (!enabled_ || !screen) return;
        ratio_ = screen->devicePixelRatio();
        place_ = QRect(0, 0, StartupPicture::Width, StartupPicture::Height);
        place_.moveCenter(screen->availableGeometry().center());
        picture_.mark = StartupPicture::roundMark(QImage(QStringLiteral(":/frontier/app-icon.png")), ratio_);
    }
    // The first-start assistant shows the steps in its own card: this window then stays
    // hidden and passes each step on. `finished` runs once, when the main window is up.
    std::function<void(const QString&)> mirror;
    std::function<void()> finished;
    QString version;
    void step(int reached, const QString& detail)
    {
        if (mirror) { mirror(detail); return; }
        if (!enabled_ || place_.isEmpty()) return;
        picture_.write(detail, version, ratio_);
        if (!screen_) screen_ = StartupScreen::open(place_, ratio_);
        screen_->show(picture_, reached);
    }
    void finish()
    {
        if (screen_) screen_->leave();
        if (const auto done = std::exchange(finished, nullptr)) done();
    }
};
}
