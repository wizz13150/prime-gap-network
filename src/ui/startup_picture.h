#pragma once
// The picture of a launch: the mark of Horizon rises over the waterline, one height for each real step (Alex, 25 Dec 2026,
// mockup C). It rises when a step is reached, never with the clock.
#include "ui/motion_paint.h"

#include <QImage>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QRadialGradient>
#include <algorithm>
#include <cmath>

namespace pgn::ui {
struct StartupPicture {
    static constexpr int Width = 452, Height = 168, Steps = 6;
    static constexpr qreal Water = 82.5;
    QImage mark;   // the round mark, on black
    QImage words;  // title, step and version, written by the interface thread

    static QImage roundMark(const QImage& icon, qreal ratio)
    {
        const int side = int(std::lround(66 * ratio));
        const QImage scaled = icon.scaledToWidth(std::min(icon.width(), int(std::lround(side * 512 / 390.))), Qt::SmoothTransformation);
        const qreal unit = scaled.width() / 512.;
        QImage out(side, side, QImage::Format_ARGB32_Premultiplied);
        out.fill(Qt::black);
        QPainter p(&out);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.drawImage(QRectF(0, 0, side, side), scaled, QRectF(66 * unit, 69 * unit, 390 * unit, 390 * unit));
        return out;
    }

    void write(const QString& step, const QString& version, qreal ratio)
    {
        words = QImage(QSize(int(std::lround(Width * ratio)), int(std::lround(Height * ratio))), QImage::Format_ARGB32_Premultiplied);
        words.setDevicePixelRatio(ratio);
        words.fill(Qt::transparent);
        QPainter p(&words);
        p.setRenderHint(QPainter::TextAntialiasing);
        const auto text = [&p](const QRectF& box, int flags, int size, int weight, const char* color, const QString& value) {
            QFont font(QStringLiteral("Segoe UI"));
            font.setPixelSize(size);
            font.setWeight(QFont::Weight(weight));
            font.setStyleStrategy(QFont::NoSubpixelAntialias);
            p.setFont(font);
            p.setPen(QColor(color));
            p.drawText(box, flags, p.fontMetrics().elidedText(value, Qt::ElideRight, int(box.width())));
        };
        text({20, 91, Width - 40., 30}, Qt::AlignCenter, 21, QFont::DemiBold, "#e8fffb", QStringLiteral("PGN Horizon"));
        text({20, 126, Width - 40., 20}, Qt::AlignCenter, 13, QFont::Normal, "#b1d3d9", step);
        text({Width - 170., 15, 150, 18}, Qt::AlignRight | Qt::AlignVCenter, 12, QFont::Normal, "#94bbc0", version);
    }

    // height: the steps reached, from 0 to 6, on its way between two of them. breath: 0 to 1.
    void paint(QPainter& p, qreal height, qreal breath) const
    {
        const auto halo = [&p](QPointF at, qreal rx, qreal ry, const QColor& color, qreal opacity) {
            if (opacity <= 0) return;
            QRadialGradient light(0, 0, 1);
            light.setColorAt(0, motion::faded(color, opacity));
            light.setColorAt(.42, motion::faded(color, .37 * opacity));
            light.setColorAt(1, motion::faded(color, 0));
            p.save();
            p.translate(at);
            p.scale(rx, ry);
            p.fillRect(QRectF(-1, -1, 2, 2), light);
            p.restore();
        };
        const auto beam = [&p](qreal from, qreal to, const QColor& color, qreal width) {
            QLinearGradient line(from, 0, to, 0);
            for (const auto& [at, light] : {std::pair{0., 0.}, {.17, .4}, {.5, 1.}, {.83, .4}, {1., 0.}}) line.setColorAt(at, motion::faded(color, light));
            p.setPen(QPen(QBrush(line), width));
            p.drawLine(QPointF(from, Water), QPointF(to, Water));
        };
        p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
        const QRectF frame(.5, .5, Width - 1, Height - 1);
        QLinearGradient night(0, 0, Width, Height);
        night.setColorAt(0, QColor("#08242c"));
        night.setColorAt(.52, QColor("#061b23"));
        night.setColorAt(1, QColor("#04151d"));
        p.setPen(QPen(QColor("#2b5b63"), 1));
        p.setBrush(night);
        p.drawRoundedRect(frame, 12, 12);

        const qreal x = Width / 2., risen = std::clamp(height / Steps, 0., 1.), light = .28 + .57 * risen + .12 * breath;
        p.save();
        p.setClipRect(QRectF(1, 1, Width - 2, Water - 1));
        halo({x, Water}, 213, 28 + risen * 58, QColor(38, 189, 196), light * .51);
        halo({x, Water}, 117, 15 + risen * 34, QColor(73, 244, 184), light * .62);
        if (!mark.isNull()) {
            const QPointF centre(x, Water + 18 - risen * 54);
            QPainterPath round;
            round.addEllipse(centre, 33, 33);
            p.save();
            p.setClipPath(round, Qt::IntersectClip);
            p.setCompositionMode(QPainter::CompositionMode_Screen);
            p.drawImage(QRectF(centre.x() - 33, centre.y() - 33, 66, 66), mark);
            p.restore();
        }
        halo({x, Water}, 102, 12, QColor(106, 254, 216), .33 + .18 * breath);
        p.restore();
        halo({x, Water + 1}, 158, 6, QColor(112, 247, 213), .2 + .22 * breath);
        beam(1, Width - 1, QColor(110, 241, 207), 1);
        beam(115, 337, QColor(237, 255, 234), 1.3);
        if (!words.isNull()) p.drawImage(QPointF(0, 0), words);
    }
};
}
