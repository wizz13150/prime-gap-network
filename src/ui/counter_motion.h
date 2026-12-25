#pragma once
// Only what changes moves (Alex, 24 Dec 2026, choice 20A): the digits that differ roll, the line is lit for a second.
// One movement for all the counters of a view. A counter that changes again and again, like the tests of a card, is a
// flow and not an event: it takes its new value without any gesture.
#include "ui/motion_marks.h"

#include <QHash>
#include <QRegion>

namespace pgn::ui {
// The light under a counter that has just changed: strong under its figure, on the right, and gone before its name.
inline void counterLight(QPainter& p, const QRectF& line, const QColor& plain, qreal light)
{
    if (light <= 0) return;
    const QColor color = motion::warm(plain);
    QLinearGradient wash(line.topLeft(), line.topRight());
    wash.setColorAt(0, motion::faded(color, 0));
    wash.setColorAt(.35, motion::faded(color, .05 * light));
    wash.setColorAt(1, motion::faded(color, .34 * light));
    p.setPen(Qt::NoPen);
    p.setBrush(wash);
    p.drawRoundedRect(line, 5, 5);
    QLinearGradient thread(line.topLeft(), line.topRight());
    thread.setColorAt(.4, motion::faded(plain, 0));
    thread.setColorAt(1, motion::faded(plain, .9 * light));
    p.fillRect(QRectF(line.left() + 5, line.bottom() - 1, line.width() - 10, 1), thread);
}
class CounterMotion {
public:
    static constexpr int Roll = 380, Grow = 420, Lit = 1200, Rare = 3000;
    struct Gesture {
        QString from;       // the text before
        qreal before{};     // the length of its bar before
        qreal rolled{1}, grown{1}, light{};
    };
    explicit CounterMotion(QWidget* on) : on_(on), motion_(on)
    {
        motion_.onStep = [this] { if (!pace_.skip(motion_)) on_->update(area_); };
        motion_.onDone = [this] { area_ = {}; };
        clock_.start();
    }
    // Another scope, another chain: what comes next is a first reading.
    void forget() { seen_.clear(); motion_.finish(); }
    // The view reads this counter. `event`: its new value is a fact to show, not a correction.
    void read(const QString& key, const QString& text, qreal bar = 0, bool event = true)
    {
        auto found = seen_.find(key);
        if (found == seen_.end()) { seen_.insert(key, {text, text, bar, bar}); return; }
        auto& one = *found;
        if (one.text == text && one.bar == bar) return;
        const auto now = clock_.elapsed();
        const bool counted = one.text != text, rare = one.changed < 0 || now - one.changed >= Rare;
        if (counted) one.changed = now;
        if (event && rare && counted && motion::Motion::possible(on_)) { one.from = one.text; one.before = one.bar; one.born = now; begin_ = true; }
        one.text = text;
        one.bar = bar;
    }
    qreal bar(const QString& key) const { return seen_.value(key).bar; }
    // Where a moving counter is painted, in the view: the only part that is painted again.
    void place(const QString& key, const QRect& where) { if (gesture(key)) area_ += where; }
    // After the counters are read and placed.
    void settle() { if (begin_) { begin_ = false; motion_.play(Lit, QEasingCurve::Linear); } }
    void clear() { area_ = {}; }

    std::optional<Gesture> gesture(const QString& key) const
    {
        const auto found = seen_.constFind(key);
        if (found == seen_.cend() || found->born < 0 || !(motion_.moving() || begin_)) return {};
        const qreal age = clock_.elapsed() - found->born;
        if (age >= Lit) return {};
        static const auto curve = motion::standard();
        return Gesture{found->from, found->before, motion::part(age, 0, Roll), motion::eased(curve, motion::part(age, 0, Grow)), 1 - motion::part(age, 0, Lit)};
    }
    bool only(const QRegion& asked) const { return motion_.moving() && !area_.isEmpty() && asked.subtracted(area_).isEmpty(); }
    motion::Motion& clock() { return motion_; }

private:
    struct Seen { QString text, from; qreal bar{}, before{}; qint64 changed{-1}, born{-1}; };
    QWidget* on_;
    motion::Motion motion_;
    motion::Pace pace_;
    QElapsedTimer clock_;
    QHash<QString, Seen> seen_;
    QRegion area_;
    bool begin_{};
};
}  // namespace pgn::ui
