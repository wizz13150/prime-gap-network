#pragma once
// What the moving things of Horizon are made of: dark glass lit from above, steel rings, a light with its tail.
// The chain of the footer, the life of a block and the lists share it, so that they look like one object.
#include "ui/motion_paint.h"

#include <QLinearGradient>
#include <QRadialGradient>

namespace pgn::ui::material {
using motion::faded;

// The dark a plate leaves on what is under it.
inline void shadow(QPainter& p, const QRectF& r, qreal corner, qreal depth, qreal opacity = 1)
{
    if (depth <= 0 || opacity <= 0) return;
    p.setPen(Qt::NoPen);
    for (int k = 3; k > 0; --k) {
        const qreal out = depth * k / 3;
        p.setBrush(QColor(0, 5, 8, int(38 * opacity)));
        p.drawRoundedRect(r.adjusted(-out * .6, depth * .5 - out * .4, out * .6, depth * .5 + out * .7), corner + out * .6, corner + out * .6);
    }
}

// A plate of dark glass. lit: how much of `tint` is in it, from 0 to 1.
inline void plate(QPainter& p, const QRectF& r, qreal corner, const QColor& rim, qreal width, const QColor& tint, qreal lit)
{
    // The glass itself takes the colour, dark: a light laid over the blue one would turn gold into olive.
    const QColor deep = motion::warm(tint);
    const auto mixed = [&](const char* dark, qreal share) { return motion::between(QColor(dark), QColor::fromRgbF(float(deep.redF() * share), float(deep.greenF() * share), float(deep.blueF() * share)), lit); };
    QLinearGradient glass(r.topLeft(), r.bottomLeft());
    glass.setColorAt(0, mixed("#103740", .42));
    glass.setColorAt(.5, mixed("#0a262e", .24));
    glass.setColorAt(1, mixed("#071d25", .13));
    p.setPen(Qt::NoPen);
    p.setBrush(glass);
    p.drawRoundedRect(r, corner, corner);
    // A hairline of light under the upper edge, gone before the corners.
    QLinearGradient hair(r.topLeft(), r.topRight());
    hair.setColorAt(0, QColor(242, 255, 251, 0));
    hair.setColorAt(.3, QColor(242, 255, 251, int(26 + 34 * lit)));
    hair.setColorAt(.7, QColor(242, 255, 251, int(26 + 34 * lit)));
    hair.setColorAt(1, QColor(242, 255, 251, 0));
    p.setPen(QPen(QBrush(hair), 1));
    p.drawLine(QPointF(r.left() + corner, r.top() + 1.5), QPointF(r.right() - corner, r.top() + 1.5));
    if (width <= 0) return;
    QLinearGradient edge(r.topLeft(), r.bottomLeft());
    edge.setColorAt(0, rim);
    edge.setColorAt(1, faded(rim, .62));
    p.setPen(QPen(QBrush(edge), width));
    p.setBrush(Qt::NoBrush);
    p.drawRoundedRect(r, corner, corner);
}

// A place kept for something that has not come yet: hollow, its upper edge in the dark.
inline void well(QPainter& p, const QRectF& r, qreal corner, qreal opacity = 1)
{
    if (opacity <= 0) return;
    QLinearGradient dark(r.topLeft(), r.bottomLeft());
    dark.setColorAt(0, QColor(1, 10, 14, int(190 * opacity)));
    dark.setColorAt(1, QColor(10, 38, 45, int(110 * opacity)));
    QLinearGradient edge(r.topLeft(), r.bottomLeft());
    edge.setColorAt(0, QColor(20, 58, 66, int(120 * opacity)));
    edge.setColorAt(1, QColor(52, 118, 126, int(130 * opacity)));
    p.setPen(QPen(QBrush(edge), 1));
    p.setBrush(dark);
    p.drawRoundedRect(r, corner, corner);
}

// A band of light that crosses a plate once, at 0 before its left edge and at 1 after its right one.
inline void gleam(QPainter& p, const QRectF& r, qreal corner, const QColor& color, qreal at, qreal strength = .5)
{
    if (at <= 0 || at >= 1 || strength <= 0) return;
    const qreal wide = std::clamp(r.width() * .22, 14., 90.), x = motion::between(r.left() - wide, r.right() + wide, at);
    QLinearGradient band(x - wide, 0, x + wide, wide * .5);
    band.setColorAt(0, faded(color, 0));
    band.setColorAt(.5, faded(color, strength * std::min(1., 5 * std::min(at, 1 - at))));
    band.setColorAt(1, faded(color, 0));
    QPainterPath inside;
    inside.addRoundedRect(r, corner, corner);
    p.save();
    p.setClipPath(inside, Qt::IntersectClip);
    p.fillRect(r, band);
    p.restore();
}

// A steel ring seen from the front, closed by `closed`; its dark edge parts it from what it goes through.
inline void ring(QPainter& p, const QRectF& r, qreal closed, const QColor& metal, const QColor& ground = QColor("#061b22"))
{
    if (closed <= 0) return;
    const QRectF now(r.left(), r.center().y() - r.height() / 2 * closed, r.width(), r.height() * closed);
    const qreal round = now.height() / 2;
    p.save();
    p.setOpacity(p.opacity() * std::min(1., closed));
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(ground, 4.2));
    p.drawRoundedRect(now, round, round);
    QLinearGradient steel(now.topLeft(), now.bottomLeft());
    steel.setColorAt(0, motion::between(metal, QColor("#ffffff"), .35));
    steel.setColorAt(.5, metal);
    steel.setColorAt(1, metal.darker(165));
    p.setPen(QPen(QBrush(steel), 1.9));
    p.drawRoundedRect(now, round, round);
    p.restore();
}

// A circular gauge. The track is always present, including before a reading.
inline void progressRing(QPainter& p, const QRectF& r, qreal fraction, const QColor& color)
{
    const qreal radius = r.width() / 2;
    const qreal stroke = std::clamp(radius / 6, 4., 9.);
    p.save();
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(faded(color, .26), 1));
    for (int i = 0; i < 48; ++i) {
        const qreal angle = std::acos(-1.) * i / 24;
        const QPointF direction(std::sin(angle), -std::cos(angle));
        p.drawLine(r.center() + direction * (radius + stroke / 2 + 3),
                   r.center() + direction * (radius + stroke / 2 + (i % 4 == 0 ? 8 : 5)));
    }
    p.setPen(QPen(faded(color, .16), stroke));
    p.drawEllipse(r);
    if (fraction > 0) {
        p.setPen(QPen(color, stroke, Qt::SolidLine, Qt::RoundCap));
        p.drawArc(r, 90 * 16, -qRound(std::min(fraction, 1.) * 360 * 16));
    }
    p.restore();
}

// A light on its way. at(k) is where it was k images ago (0: now): the tail follows its real path, thinner and darker.
template <class Path> void comet(QPainter& p, const Path& at, const QColor& color, qreal radius, qreal opacity = 1, int tail = 9)
{
    if (opacity <= 0) return;
    QPolygonF one, other;
    for (int k = 0; k <= tail; ++k) {
        const QPointF here = at(k), way = at(std::max(0, k - 1)) - at(k + 1);
        const qreal long_ = std::hypot(way.x(), way.y()), half = radius * .85 * (1 - qreal(k) / tail);
        const QPointF side = long_ < .01 ? QPointF() : QPointF(-way.y(), way.x()) / long_ * half;
        one << here + side;
        other.prepend(here - side);
    }
    const QPointF head = at(0), end = at(tail);
    if (std::hypot(head.x() - end.x(), head.y() - end.y()) > 1) {
        QLinearGradient light(head, end);
        light.setColorAt(0, faded(color, .8 * opacity));
        light.setColorAt(.35, faded(color, .34 * opacity));
        light.setColorAt(1, faded(color, 0));
        p.setPen(Qt::NoPen);
        p.setBrush(light);
        p.drawPolygon(one + other, Qt::WindingFill);
    }
    motion::drawGlow(p, at(0), radius * 4.2, color, .75 * opacity);
    p.setPen(Qt::NoPen);
    p.setBrush(faded(color, opacity));
    p.drawEllipse(at(0), radius, radius);
    p.setBrush(faded(motion::between(color, QColor("#ffffff"), .75), opacity));
    p.drawEllipse(at(0), radius * .5, radius * .5);
}

// Something has arrived: one ring of light opens around a point and goes out.
inline void ripple(QPainter& p, QPointF at, qreal from, qreal to, const QColor& color, qreal u, qreal width = 1.6)
{
    if (u <= 0 || u >= 1) return;
    const qreal out = 1 - std::pow(1 - u, 3.);
    p.setPen(QPen(faded(color, .85 * (1 - u) * (1 - u)), width * (1 - .6 * u)));
    p.setBrush(Qt::NoBrush);
    p.drawEllipse(at, motion::between(from, to, out), motion::between(from, to, out));
}

// The sparks of a Gold: a dozen short strokes leave a point, slow down and go out. Always the same ones.
inline void sparks(QPainter& p, QPointF at, qreal reach, const QColor& color, qreal u, int many = 14)
{
    if (u <= 0 || u >= 1) return;
    const qreal out = 1 - std::pow(1 - u, 2.6);
    for (int k = 0; k < many; ++k) {
        const qreal own = .62 + .38 * std::fmod(k * .618034, 1.), angle = 2 * M_PI * (k + .35 * std::sin(k * 2.4)) / many;
        const QPointF way(std::cos(angle), std::sin(angle));
        const qreal head = reach * own * out, length = reach * .17 * (1 - u) + .6;
        p.setPen(QPen(faded(motion::between(color, QColor("#fffbe0"), 1 - u), (1 - u) * 1.1), 1.7 * (1 - .5 * u), Qt::SolidLine, Qt::RoundCap));
        p.drawLine(at + way * std::max(0., head - length), at + way * head);
    }
}

// A small solid block, its upper face in the light. `size` is half its width.
inline void cube(QPainter& p, QPointF at, qreal size, const QColor& color, qreal opacity = 1)
{
    if (opacity <= 0 || size <= 0) return;
    const qreal w = size, h = size * .55, d = size * 1.15;
    const QPointF top = at + QPointF(0, -d), right = at + QPointF(w, h - d), left = at + QPointF(-w, h - d), middle = at + QPointF(0, 2 * h - d);
    const QPointF down(0, d);
    p.save();
    p.setOpacity(p.opacity() * opacity);
    p.setPen(Qt::NoPen);
    p.setBrush(motion::between(color, QColor("#ffffff"), .28));
    p.drawPolygon(QPolygonF{top, right, middle, left});
    p.setBrush(color.darker(165));
    p.drawPolygon(QPolygonF{left, middle, middle + down, left + down});
    p.setBrush(color.darker(270));
    p.drawPolygon(QPolygonF{right, middle, middle + down, right + down});
    p.setPen(QPen(faded(motion::between(color, QColor("#ffffff"), .55), .9), std::max(.8, size * .13), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(Qt::NoBrush);
    p.drawPolygon(QPolygonF{top, right, right + down, middle + down, left + down, left});
    p.restore();
}

// A bead: a disc that takes the light from above, on its left.
inline void bead(QPainter& p, QPointF at, qreal radius, const QColor& color, const QPen& edge = Qt::NoPen)
{
    if (radius <= 0) return;
    QRadialGradient round(at - QPointF(radius * .32, radius * .42), radius * 1.5);
    round.setColorAt(0, motion::between(color, QColor(255, 255, 255, color.alpha()), .5));
    round.setColorAt(.42, color);
    round.setColorAt(1, color.darker(165));
    p.setPen(edge);
    p.setBrush(round);
    p.drawEllipse(at, radius, radius);
}

// `thin`: the thread of light, less of it where words are written over the liquid.
// Something liquid that fills `level` of a box: deeper at its surface, which moves by `swell` and carries a thread of light.
inline void liquid(QPainter& p, const QRectF& r, qreal corner, const QColor& plain, qreal level, qreal strength, qreal swell, qreal phase, qreal thin = 1)
{
    if (level <= .005 || strength <= 0) return;
    const QColor color = motion::warm(plain);
    const qreal top = r.bottom() - r.height() * level;
    QPolygonF surface;
    for (int i = 0; i <= 28; ++i) {
        const qreal u = i / 28.;
        surface << QPointF(r.left() + r.width() * u, top + swell * (std::sin(u * 8.2 + phase) + .5 * std::sin(u * 15 - phase * 1.6)) * std::sin(M_PI * std::min(1., level * 1.02)));
    }
    QPolygonF body = surface;
    body << r.bottomRight() << r.bottomLeft();
    QLinearGradient deep(0, top, 0, r.bottom());
    deep.setColorAt(0, faded(color, .40 * strength));
    deep.setColorAt(.45, faded(color, .17 * strength));
    deep.setColorAt(1, faded(color, .07 * strength));
    QPainterPath inside;
    inside.addRoundedRect(r, corner, corner);
    p.save();
    p.setClipPath(inside, Qt::IntersectClip);
    p.setPen(Qt::NoPen);
    p.setBrush(deep);
    p.drawPolygon(body);
    QLinearGradient mist(0, top - 14, 0, top);
    mist.setColorAt(0, faded(color, 0));
    mist.setColorAt(1, faded(color, .2 * strength));
    p.fillRect(QRectF(r.left(), top - 14, r.width(), 14 - swell), mist);
    const QColor bright = motion::between(color, QColor("#ffffff"), .45);
    QLinearGradient thread(r.topLeft(), r.topRight());
    thread.setColorAt(0, faded(bright, .15 * strength));
    thread.setColorAt(.5, faded(bright, .95 * strength * thin));
    thread.setColorAt(1, faded(bright, .15 * strength));
    p.setPen(QPen(QBrush(thread), 1.6));
    p.setBrush(Qt::NoBrush);
    p.drawPolyline(surface);
    p.restore();
}

// Mint to gold through pale light, never through lime.
inline QColor golden(const QColor& from, qreal u)
{
    const QColor pale("#f4f3c4"), gold("#ffd700");
    return motion::between(motion::between(from, pale, u), motion::between(pale, gold, u), u);
}
}  // namespace pgn::ui::material
