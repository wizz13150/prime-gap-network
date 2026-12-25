#pragma once
// The mining cards in motion (Alex, 24 Dec 2026, choices 14A and 15A).
//
// The canvas paints all its cards eight times a second, and that is much more than an arc needs. So a movement has its own
// short way: between two full paintings, only the squares of the arcs that slide are painted again, on the plain ground of
// their card. The figure inside an arc is always the last measurement, never a value between two.
#include "ui/motion_marks.h"
#include "ui/motion_material.h"
#include "ui/render/horizon_device_visuals.h"

#include <QElapsedTimer>
#include <QHash>
#include <QPoint>
#include <QRegion>
#include <QVector>
#include <cmath>

namespace pgn::ui {
class GaugeSlides {
public:
    struct Ring {
        QString key, value, label;
        QPointF center;
        qreal radius{}, labelWidth{};
        QColor color, valueColor;
        bool measured{}, splitUnits{};
        QBrush card;       // the plain ground of the card, under the arc
        qreal opacity{1};  // a card that is not the selected one is dimmed
        QRectF strip;      // the cards scroll inside this strip
    };
    static constexpr int Slide = 340, Rise = 700, Apart = 110;

    explicit GaugeSlides(QWidget* canvas) : canvas_(canvas), motion_(canvas)
    {
        motion_.onStep = [this] {
            if (pace_.skip(motion_)) return;
            if (region_.isEmpty()) canvas_->update(); else canvas_->update(region_);
        };
    }
    // A full painting begins; it calls show() for each gauge, then settle().
    void begin() { rings_.clear(); fresh_.clear(); }
    bool sliding() const { return motion_.moving(); }
    // The part of the arc to draw now, for this measurement.
    qreal show(Ring ring, qreal target)
    {
        auto found = shown_.find(ring.key);
        if (found == shown_.end()) { shown_.insert(ring.key, {target, target, ring.measured}); return target; }
        auto& arc = *found;
        const bool rises = !arc.measured && ring.measured && rising_;
        if (!ring.measured || (!arc.measured && !rises)) { arc = {target, target, ring.measured}; return target; }
        const qreal now = rises ? 0. : at(arc);
        if (target != arc.to || rises) {
            // A change that the eye cannot see (less than two pixels along the arc) moves nothing.
            const bool seen = std::abs(target - now) * 1.5 * M_PI * ring.radius >= 2.;
            if (!seen || !motion::Motion::possible(canvas_)) { if (moving(arc)) arc.to = target; else arc = {target, target, true}; return at(arc); }
            // The arcs of one card rise one after the other.
            const auto card = ring.key.left(ring.key.lastIndexOf(':') + 1);
            const auto risen = std::count_if(fresh_.keyBegin(), fresh_.keyEnd(), [&](const auto& key) { return key.startsWith(card); });
            fresh_.insert(ring.key, {now, target, rises ? int(risen) + 1 : 0});
        } else if (!moving(arc)) return target;
        rings_.append(std::move(ring));
        return now;
    }
    void settle()
    {
        region_ = {};
        for (const auto& ring : rings_) region_ += box(ring);
        if (fresh_.isEmpty()) return;
        // One movement for all: what was already sliding goes on from where it is.
        int length = Slide;
        for (auto& arc : shown_) { arc.from = at(arc); arc.starts = 0; arc.lasts = Slide; }
        for (auto next = fresh_.cbegin(); next != fresh_.cend(); ++next) {
            const int starts = next->rank ? (next->rank - 1) * Apart : 0, lasts = next->rank ? Rise : Slide;
            shown_[next.key()] = {next->from, next->to, true, starts, lasts};
            length = std::max(length, starts + lasts);
        }
        fresh_.clear();
        length_ = length;
        motion_.play(length, QEasingCurve::Linear);
    }
    // Nothing but arcs to paint again?
    bool only(const QRegion& asked) const { return motion_.moving() && !region_.isEmpty() && asked.subtracted(region_).isEmpty(); }
    void paint(QPainter& p, const QBrush& ground) const
    {
        for (const auto& ring : rings_) {
            const auto arc = shown_.constFind(ring.key);
            if (arc == shown_.cend()) continue;
            p.save();
            p.setClipRect(QRectF(box(ring)) & ring.strip);
            p.fillRect(box(ring), ground);
            p.setOpacity(ring.opacity);
            p.fillRect(box(ring), ring.card);
            HorizonDeviceVisuals::gauge(p, ring.center, ring.radius, at(*arc), ring.color, ring.value, ring.label, ring.labelWidth, 4., 7,
                                        false, ring.valueColor, nullptr, ring.splitUnits);
            // The end of an arc on its way is the brightest point of it.
            if (const qreal u = way(*arc); u > 0 && u < 1) {
                const qreal turn = (225. - 270. * std::clamp(at(*arc), 0., 1.)) * M_PI / 180., light = std::sin(M_PI * std::sqrt(u));
                const QPointF tip = ring.center + QPointF(std::cos(turn), -std::sin(turn)) * ring.radius;
                p.setClipRect(QRectF(box(ring)) & ring.strip);
                motion::drawGlow(p, tip, 8, ring.color, light);
                p.setPen(Qt::NoPen);
                p.setBrush(motion::faded(QColor("#ffffff"), .9 * light));
                p.drawEllipse(tip, 2.4, 2.4);
            }
            p.restore();
        }
    }
    // A card starts, or has just started: its arcs rise from nothing instead of appearing full.
    void starting(bool now)
    {
        if (now) rise_.start();
        rising_ = rise_.isValid() && rise_.elapsed() < 5000;
    }
    motion::Motion& clock() { return motion_; }

private:
    struct Arc { qreal from{}, to{}; bool measured{}; int starts{}, lasts{Slide}; };
    struct Next { qreal from{}, to{}; int rank{}; };
    static QRect box(const Ring& ring)
    {
        const qreal r = ring.radius + 5;
        return QRectF(ring.center.x() - r, ring.center.y() - r, 2 * r, 2 * r).toAlignedRect();
    }
    bool moving(const Arc& arc) const { return motion_.moving() && arc.from != arc.to; }
    qreal way(const Arc& arc) const { return moving(arc) ? motion::part(motion_.at() * length_, arc.starts, arc.starts + arc.lasts) : 1.; }
    qreal at(const Arc& arc) const
    {
        if (!moving(arc)) return arc.to;
        static const auto curve = motion::standard();
        const qreal time = motion_.at() * length_;
        return motion::between(arc.from, arc.to, curve.valueForProgress(motion::part(time, arc.starts, arc.starts + arc.lasts)));
    }
    QWidget* canvas_;
    motion::Motion motion_;
    QHash<QString, Arc> shown_;
    QHash<QString, Next> fresh_;
    QVector<Ring> rings_;
    QRegion region_;
    int length_{Slide};
    bool rising_{};
    QElapsedTimer rise_;
    motion::Pace pace_;
};

// 15A: the outline of the card being started closes, one part for each real step that ends. Closed, it turns from amber
// to the colour of the card and leaves; the arcs then rise.
class StartupOutline {
public:
    static constexpr int Close = 320, Ready = 500, Leave = 600;
    explicit StartupOutline(QWidget* canvas) : motion_(canvas)
    {
        motion_.onStep = [this, canvas] { if (!pace_.skip(motion_)) canvas->update(); };
    }
    static bool starting(const QPoint& steps) { return steps.y() > 0 && steps.x() < steps.y(); }
    // {steps done, steps}; {0, 0} when nothing starts.
    void observe(const QPoint& steps)
    {
        const auto before = steps_.change(steps);
        if (!before) return;
        if (!starting(*before) || steps.x() <= before->x()) { from_ = steps.x(); last_ = false; motion_.finish(); return; }
        from_ = before->x();
        last_ = steps.x() == steps.y();
        motion_.play(last_ ? Close + Ready + Leave : Close, QEasingCurve::Linear);
    }
    // While it tells the steps, nothing else goes round the card.
    bool tells() const { return steps_.now().value_or(QPoint()).y() > 0; }
    void paint(QPainter& p, const QRectF& card, const QColor& color) const
    {
        const auto steps = steps_.now().value_or(QPoint());
        if (steps.y() <= 0 || (steps.x() == steps.y() && !(last_ && motion_.moving()))) return;
        static const auto curve = motion::standard();
        const qreal time = motion_.at() * (last_ ? Close + Ready + Leave : Close);
        const qreal closed = motion::between(from_, steps.x(), curve.valueForProgress(motion::part(time, 0, Close))) / steps.y();
        const qreal ready = last_ ? motion::part(time, Close, Close + Ready) : 0., left = last_ ? motion::part(time, Close + Ready, Close + Ready + Leave) : 0.;
        p.save();
        const auto light = motion::faded(motion::between(QColor("#ffc85a"), color, ready), 1 - left);
        motion::drawEdge(p, card, 17, 0, closed, motion::faded(light, .22), 7, true);
        motion::drawEdge(p, card, 17, 0, closed, light, 2.4, true);
        // Its end runs ahead, white hot; it goes out when the step has ended.
        if (motion_.moving() && closed > 0 && time < Close + 120) {
            const qreal hot = motion::bump(time, -40, Close + 120);
            for (const auto& [length, strength] : {std::pair{.05, .35}, {.022, .6}, {.008, 1.}})
                motion::drawEdge(p, card, 17, std::max(0., closed - length), closed, motion::faded(QColor("#fff6dd"), strength * hot), 2.6, true);
        }
        // Closed: the card has started, and a light goes over it once.
        if (last_) {
            material::gleam(p, card, 17, motion::between(color, QColor("#ffffff"), .5), motion::part(time, Close + 40, Close + Ready + 260), .3);
            if (const qreal out = motion::part(time, Close, Close + Ready + 100); out > 0 && out < 1) {
                p.setPen(QPen(motion::faded(color, .7 * (1 - out)), 2 * (1 - out) + .4));
                p.setBrush(Qt::NoBrush);
                p.drawRoundedRect(card.adjusted(-7 * out, -7 * out, 7 * out, 7 * out), 17 + 7 * out, 17 + 7 * out);
            }
        }
        p.restore();
    }
    motion::Motion& clock() { return motion_; }

private:
    motion::Motion motion_;
    motion::Watched<QPoint> steps_;
    motion::Pace pace_;
    int from_{};
    bool last_{};
};
}  // namespace pgn::ui
