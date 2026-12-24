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

// The light that crosses a line once, then fades: the gesture of the block list.
inline void sweep(QPainter& p, const QRectF& line, const QColor& color, qreal at)
{
    if (at <= 0 || at >= 1) return;
    static const auto arrive = enter();
    const qreal strength = .27 * (1 - part(at, .35, 1));
    p.fillRect(QRectF(line.left(), line.top(), line.width() * eased(arrive, part(at, 0, .35)), line.height()), faded(color, strength));
    p.fillRect(QRectF(line.left(), line.top(), 3, line.height()), faded(color, 3 * strength));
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
