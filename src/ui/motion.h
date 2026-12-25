#pragma once
// The motion of Horizon (Alex, 24 Dec 2026: "show, don't tell", and nothing heavy). Every animation goes through here.
//
// 1. A movement starts from a fact that Horizon just read: never a loop, never a guess, nothing on the first reading.
// 2. The value on screen is exact at once. Only the way it takes its place moves.
// 3. Nothing runs when the widget is hidden, minimised, or when Windows shows no animations: the last image comes at once.
// 4. A movement repaints its own area, not the whole window. Qt drives all of them from one shared timer, which stops
//    with the last one: at rest this costs nothing.
#include "ui/calm_motion.h"

#include <QColor>
#include <QEasingCurve>
#include <QEvent>
#include <QPointer>
#include <QRect>
#include <QVariantAnimation>
#include <QWidget>
#include <algorithm>
#include <functional>
#include <optional>
#include <utility>

namespace pgn::ui::motion {
// Carbon's durations (carbondesignsystem.com, Motion), rounded to what the eye tells apart.
inline constexpr int Appear = 110, Move = 150, Change = 240, Reveal = 400;
inline int durationFactor = 1;

inline QEasingCurve bezier(QPointF a, QPointF b)
{
    QEasingCurve curve(QEasingCurve::BezierSpline);
    curve.addCubicBezierSegment(a, b, {1, 1});
    return curve;
}
inline QEasingCurve standard() { return bezier({.2, 0}, {.38, .9}); }  // moves from one place to another
inline QEasingCurve enter() { return bezier({0, 0}, {.38, .9}); }      // arrives
inline QEasingCurve leave() { return bezier({.2, 0}, {1, .9}); }       // goes away

inline qreal between(qreal from, qreal to, qreal at) { return from + (to - from) * at; }
inline QColor between(const QColor& from, const QColor& to, qreal at)
{
    at = std::clamp(at, 0., 1.);
    return QColor::fromRgbF(float(between(from.redF(), to.redF(), at)), float(between(from.greenF(), to.greenF(), at)),
                            float(between(from.blueF(), to.blueF(), at)), float(between(from.alphaF(), to.alphaF(), at)));
}
// The part of a movement that one of its steps takes: 0 before `from`, 1 after `to` (both 0 to 1).
inline qreal part(qreal at, qreal from, qreal to) { return to > from ? std::clamp((at - from) / (to - from), 0., 1.) : qreal(at >= to); }

// What a view showed before. The first reading is no event; the same value again is none either.
template <class T> class Watched {
public:
    // The value before this one, when it is a real change.
    std::optional<T> change(const T& now)
    {
        if (now_ && *now_ == now) return {};
        return std::exchange(now_, now);
    }
    const std::optional<T>& now() const { return now_; }
    void forget() { now_.reset(); }  // another chain, another wallet: the next reading is a first one
private:
    std::optional<T> now_;
};

// One movement of one widget, from 0 to 1. At rest `at()` is 1: the paint code draws the final image, with no branch.
class Motion final : public QObject {
public:
    explicit Motion(QWidget* on, std::function<QRect()> area = {}) : QObject(on), on_(on), area_(std::move(area))
    {
        run_.setStartValue(0.);
        run_.setEndValue(1.);
        connect(&run_, &QVariantAnimation::valueChanged, this, [this] { step(); });
        connect(&run_, &QVariantAnimation::finished, this, [this] { step(); if (onDone) onDone(); });
        on->installEventFilter(this);
    }
    std::function<void()> onStep;  // instead of repainting `area`: a layout, a scroll position
    std::function<void()> onDone;  // also called when there was nothing to move

    static bool possible(const QWidget* on) { return on && on->isVisible() && !on->window()->isMinimized() && !calmMotion(); }

    void play(int ms = Change, const QEasingCurve& curve = standard())
    {
        run_.stop();
        if (ms <= 0 || !possible(on_)) { step(); if (onDone) onDone(); return; }
        run_.setDuration(ms * durationFactor);
        run_.setEasingCurve(curve);
        run_.start();
    }
    void finish() { if (moving()) { run_.stop(); step(); if (onDone) onDone(); } }
    bool moving() const { return run_.state() != QAbstractAnimation::Stopped; }
    qreal at() const { return moving() ? run_.currentValue().toReal() : 1.; }
    // A test looks at one instant of the movement.
    void hold(int ms) { if (moving()) { run_.pause(); run_.setCurrentTime(ms); } }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (watched == on_ && event->type() == QEvent::Hide) finish();
        return false;
    }

private:
    void step()
    {
        if (!on_) return;
        if (onStep) return onStep();
        if (area_) on_->update(area_()); else on_->update();
    }
    QPointer<QWidget> on_;
    std::function<QRect()> area_;
    QVariantAnimation run_;
};
}  // namespace pgn::ui::motion
