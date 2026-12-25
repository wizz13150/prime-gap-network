#pragma once
// Small drawings shared by the moving parts of Horizon: digits that roll, a word that takes the place of another,
// a check mark being drawn, a light running along a border. At u = 1 each one is the plain final image.
#include "ui/motion.h"

#include <QFontMetricsF>
#include <QPainter>
#include <QPainterPath>
#include <QString>
#include <QtMath>
#include <algorithm>
#include <cmath>

namespace pgn::ui::motion {
inline qreal soft(qreal x) { x = std::clamp(x, 0., 1.); return x * x * (3 - 2 * x); }
inline qreal eased(const QEasingCurve& curve, qreal x) { return curve.valueForProgress(std::clamp(x, 0., 1.)); }
// 0, up to 1, back to 0: something that shines once.
inline qreal bump(qreal at, qreal from, qreal to) { return at <= from || at >= to ? 0. : std::sin(M_PI * (at - from) / (to - from)); }
inline QColor faded(QColor color, qreal opacity) { color.setAlphaF(float(color.alphaF() * std::clamp(opacity, 0., 1.))); return color; }

// Gold laid thin over dark blue turns olive. Its light, and the glass it colours, are the same gold a little warmer.
inline QColor warm(const QColor& color)
{
    const int hue = color.hsvHue();
    return hue < 44 || hue > 60 ? color : QColor::fromHsv(39, int(color.hsvSaturation() * .86), color.value(), color.alpha());
}

// Only the digits that differ roll, the last one first. Both numbers are real readings: nothing in between is shown.
inline void rollText(QPainter& p, const QRectF& box, const QString& from, const QString& to, qreal u, const QColor& color, bool right = false)
{
    const QFontMetricsF metrics(p.font());
    const auto flags = Qt::AlignVCenter | Qt::AlignLeft | Qt::TextDontClip;
    const qreal width = metrics.horizontalAdvance(to), x = right ? box.right() - width : box.left();
    p.setPen(color);
    if (u >= 1 || from == to) return p.drawText(QRectF(x, box.top(), width, box.height()), flags, to);
    const qreal rise = metrics.height();
    for (int i = 0; i < to.size(); ++i) {
        const auto j = i - (to.size() - from.size());  // the same place counted from the right
        const QChar old = j >= 0 && j < from.size() ? from[j] : QChar(' ');
        const QRectF cell(x + metrics.horizontalAdvance(to.left(i)), box.top(), metrics.horizontalAdvance(to[i]), box.height());
        if (old == to[i]) { p.setPen(color); p.drawText(cell, flags, QString(to[i])); continue; }
        const qreal v = soft(u * 1.25 - (to.size() - 1 - i) * .09);
        p.save();
        p.setClipRect(QRectF(cell.left() - 1, box.center().y() - rise / 2, cell.width() + 2, rise), Qt::IntersectClip);
        p.setPen(faded(color, 1 - v));
        p.drawText(cell.translated(0, -rise * v), flags, QString(old));
        p.setPen(faded(color, v));
        p.drawText(cell.translated(0, rise * (1 - v)), flags, QString(to[i]));
        p.restore();
    }
}

// A word leaves upwards while the next one takes its place.
inline void swapText(QPainter& p, const QRectF& box, int flags, const QString& from, const QString& to, qreal u, const QColor& before, const QColor& now)
{
    if (u >= 1 || from == to) { p.setPen(now); p.drawText(box, flags, to); return; }
    const qreal rise = QFontMetricsF(p.font()).height() * .6;
    p.save();
    p.setClipRect(box, Qt::IntersectClip);
    if (u < .625) { p.setPen(faded(before, 1 - u * 1.6)); p.drawText(box.translated(0, -rise * u), flags, from); }
    if (u > .375) { p.setPen(faded(now, u * 1.6 - .6)); p.drawText(box.translated(0, rise * (1 - u)), flags, to); }
    p.restore();
}

// A check mark, drawn by a hand: short stroke, long stroke.
inline void drawCheck(QPainter& p, QPointF at, qreal size, qreal u, const QColor& color, qreal width = 1.8)
{
    if (u <= 0) return;
    const QPointF a = at + QPointF(-4.4, .2) * size, b = at + QPointF(-1.4, 3.4) * size, c = at + QPointF(4.8, -3.6) * size;
    QPainterPath path(a);
    path.lineTo(a + (b - a) * part(u, 0, .36));
    if (u > .36) path.lineTo(b + (c - b) * part(u, .36, 1));
    p.setPen(QPen(color, width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(Qt::NoBrush);
    p.drawPath(path);
}

// A soft light around a point.
inline void drawGlow(QPainter& p, QPointF at, qreal radius, const QColor& color, qreal opacity)
{
    if (opacity <= 0 || radius <= 0) return;
    QRadialGradient light(at, radius);
    light.setColorAt(0, faded(color, opacity * .8));
    light.setColorAt(.4, faded(color, opacity * .3));
    light.setColorAt(1, faded(color, 0));
    p.fillRect(QRectF(at.x() - radius, at.y() - radius, 2 * radius, 2 * radius), light);
}

// The part of a rounded border between two points of its turn (0 to 1), from the middle of the top, clockwise.
inline void drawEdge(QPainter& p, const QRectF& r, qreal corner, qreal from, qreal to, const QColor& color, qreal width = 2)
{
    if (to <= from) return;
    const qreal d = 2 * corner;
    QPainterPath path(QPointF(r.center().x(), r.top()));
    path.arcTo(QRectF(r.right() - d, r.top(), d, d), 90, -90);
    path.arcTo(QRectF(r.right() - d, r.bottom() - d, d, d), 0, -90);
    path.arcTo(QRectF(r.left(), r.bottom() - d, d, d), 270, -90);
    path.arcTo(QRectF(r.left(), r.top(), d, d), 180, -90);
    path.closeSubpath();
    const qreal turn = path.length() / width;  // dashes are counted in pen widths
    QPen pen(color, width, Qt::CustomDashLine, Qt::FlatCap);
    pen.setDashPattern({std::max(.001, (to - from) * turn), 2 * turn});
    pen.setDashOffset(-from * turn);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);
    p.drawPath(path);
}
}  // namespace pgn::ui::motion
