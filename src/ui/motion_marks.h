#pragma once
// What tabs 01 and 02 add to the shared drawings of motion_paint.h: the light that crosses a line, a rosette that opens,
// and a pace of thirty images a second.
#include "ui/gap_rosette.h"
#include "ui/motion_paint.h"

#include <QElapsedTimer>

namespace pgn::ui::motion {
// Thirty images a second are enough for an arc, a light or a counter: the step in between is not painted.
struct Pace {
    bool skip(const Motion& motion)
    {
        if (motion.moving() && last_.isValid() && last_.elapsed() < 30) return true;
        last_.start();
        return false;
    }
private:
    QElapsedTimer last_;
};

// The light that crosses a line once, then fades: the gesture of the block list. A bright front runs over the line and
// leaves it tinted; the tint, and the mark on its left edge, go out slowly.
inline void sweep(QPainter& p, const QRectF& line, const QColor& plain, qreal at)
{
    if (at <= 0 || at >= 1 || line.isEmpty()) return;
    const QColor color = warm(plain);
    static const auto run = bezier({.3, .1}, {.3, 1});
    const qreal u = part(at, 0, .5), tail = std::clamp(line.width() * .38, 60., 420.), rest = 1 - soft(part(at, .4, 1));
    const qreal front = line.left() + (line.width() + tail) * eased(run, u);
    const QColor bright = between(color, QColor("#ffffff"), .35);
    QLinearGradient light(front - tail, 0, front, 0);
    light.setColorAt(0, faded(color, .15 * rest));
    light.setColorAt(.7, faded(color, .15 * rest + .13 * (1 - u)));
    light.setColorAt(.97, faded(bright, .15 * rest + .3 * (1 - u * .6)));
    light.setColorAt(1, faded(bright, 0));
    p.fillRect(QRectF(line.left(), line.top(), std::min(line.width(), front - line.left()), line.height()), light);
    // A thread of light along the lower edge, under the front only.
    if (u < 1) {
        QLinearGradient thread(front - tail * .7, 0, front, 0);
        thread.setColorAt(0, faded(bright, 0));
        thread.setColorAt(.9, faded(bright, .85));
        thread.setColorAt(1, faded(bright, 0));
        const qreal from = std::max(line.left(), front - tail * .7), to = std::min(line.right(), front);
        if (to > from) p.fillRect(QRectF(from, line.bottom() - 1.2, to - from, 1.2), thread);
    }
    QLinearGradient mark(0, line.top(), 0, line.bottom());
    mark.setColorAt(0, faded(color, .35 * rest));
    mark.setColorAt(.5, faded(plain, rest));
    mark.setColorAt(1, faded(color, .35 * rest));
    p.fillRect(QRectF(line.left(), line.top(), 3, line.height()), mark);
}
// The rosette of the tables, `height` high around `at`; `open` is the part of its folds already unfolded.
inline void rosette(QPainter& p, MeritTier tier, const QPointF& at, qreal height, qreal open = 1)
{
    if (height <= 0 || open <= 0) return;
    const qreal scale = height / 28;
    p.save();
    p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    p.translate(at.x() - 12 * scale, at.y() - 14 * scale);
    p.scale(scale, scale);
    if (open >= 1) {
        const auto icon = gapRosetteIcon(tier, false).pixmap(QSize(24, 28), 3.);
        p.drawPixmap(QRectF(0, 0, 24, 28), icon, QRectF(icon.rect()));
        p.restore();
        return;
    }
    const QColor base = meritColor(tier);
    const auto wheel = [](int fold) {
        const qreal angle = fold * M_PI / 16 - M_PI / 2, radius = fold % 2 ? 8.2 : 10.;
        return QPointF(12 + std::cos(angle) * radius, 10.5 + std::sin(angle) * radius);
    };
    p.setPen(Qt::NoPen);
    const qreal ribbon = part(open, .6, 1);
    p.setBrush(faded(base.darker(125), ribbon));
    p.drawPolygon(QPolygonF{{7, 15}, {4, 26}, {9, 23}, {12, 26}, {13, 16}});
    p.setBrush(faded(base.darker(110), ribbon));
    p.drawPolygon(QPolygonF{{12, 16}, {13, 26}, {17, 23}, {21, 26}, {17, 15}});
    for (int fold = 0, folds = qRound(32 * part(open, 0, .8)); fold < folds; ++fold) {
        p.setBrush(fold % 2 ? base.darker(112) : base.lighter(113));
        p.drawPolygon(QPolygonF{{12, 10.5}, wheel(fold), wheel(fold + 1)});
    }
    p.setPen(QPen(base.lighter(135), .8));
    p.setBrush(QColor("#10272c"));
    p.drawEllipse(QPointF(12, 10.5), 5.7, 5.7);
    p.setPen(Qt::NoPen);
    p.setBrush(base);
    p.drawEllipse(QPointF(12, 10.5), 2.3, 2.3);
    p.restore();
}
}  // namespace pgn::ui::motion
