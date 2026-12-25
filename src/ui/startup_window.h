#pragma once
#include "ui/startup_picture.h"

#include <QEasingCurve>
#include <QGuiApplication>
#include <QIcon>
#include <QScreen>
#include <QString>

#include <functional>
#include <memory>
#include <utility>

namespace pgn::ui {
// What ends a launch (mockup C): the waterline leaves the card and opens to the whole edge under the navigation of Horizon,
// in 190 ms, from the light of the dawn to the colour that edge keeps; the card fades behind it.
struct StartupTravel {
    static constexpr int Ms = 190, Thick = 1;
    QRectF from, to;
    static QEasingCurve ease()
    {
        QEasingCurve curve(QEasingCurve::BezierSpline);
        curve.addCubicBezierSegment({.35, .03}, {.24, 1}, {1, 1});
        return curve;
    }
    QRectF line(qreal u) const
    {
        const qreal k = motion::eased(ease(), u);
        const auto mid = [k](qreal a, qreal b) { return a + (b - a) * k; };
        return {mid(from.x(), to.x()), mid(from.y(), to.y()), mid(from.width(), to.width()), qreal(Thick)};
    }
    static QColor color(qreal u)
    {
        const QColor a("#69efc5"), b("#123740");
        const qreal k = motion::eased(ease(), u);
        const auto mid = [k](int x, int y) { return int(std::lround(x + (y - x) * k)); };
        return {mid(a.red(), b.red()), mid(a.green(), b.green()), mid(a.blue(), b.blue())};
    }
};

// The window on screen, moved by its own thread: opening Horizon keeps the interface thread busy for seconds at a time,
// and a picture drawn by it would stand still (startup_screen.cpp).
class StartupScreen {
public:
    virtual ~StartupScreen() = default;
    virtual void show(const StartupPicture& picture, int step) = 0;
    // Fades out without holding the interface. edge: the line under the navigation, empty when nothing should travel.
    virtual void leave(const QRect& edge) = 0;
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
        place_ = QRect(0, 0, StartupPicture::Width + 2 * StartupPicture::Margin, StartupPicture::Height + 2 * StartupPicture::Margin);
        place_.moveCenter(screen->availableGeometry().center());
        picture_.mark = StartupPicture::roundMark(QImage(QStringLiteral(":/frontier/app-icon.png")));
        picture_.shadow = StartupPicture::cardShadow(ratio_);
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
    void finish(const QRect& edge = {})
    {
        if (screen_) screen_->leave(calmMotion() ? QRect{} : edge);
        if (const auto done = std::exchange(finished, nullptr)) done();
    }
};
}
