#pragma once
// The picture of a launch: the mark of Horizon rises over the waterline, one height for each real step (Alex, 25 Dec 2026,
// mockup C). The drawing is the mockup's own code (chargement.html, sunrise, halo, beam, paint and its .panel), carried over
// line by line: the same numbers, the same order. It rises when a step is reached, never with the clock.
#include "ui/motion_paint.h"

#include <QImage>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QRadialGradient>
#include <algorithm>
#include <cmath>
#include <vector>

namespace pgn::ui {
struct StartupPicture {
    static constexpr int Width = 452, Height = 168, Steps = 6;
    static constexpr int Margin = 44;  // Around the card, for its shadow.
    static constexpr qreal Water = 82.5;
    QImage mark;    // the round mark, on black
    QImage words;   // title, step and version, written by the interface thread
    QImage shadow;  // under the card, margins included

    // The mockup's stage: the first step finds the mark under the water, the last one shows it whole.
    static qreal stage(int step) { return step >= Steps ? 6 : std::max(0, step - 1); }

    // drawImage(mark, 66, 69, 390, 390, ...): the round part of the icon, at its own size, on black.
    static QImage roundMark(const QImage& icon)
    {
        QImage out(icon.size(), QImage::Format_ARGB32_Premultiplied);
        out.fill(Qt::black);
        QPainter(&out).drawImage(0, 0, icon);
        return out;
    }
    // ... reduced for the exact place it takes: made for another half point it would be blurred twice.
    QImage markAt(QPointF corner, qreal ratio, QPoint* at) const
    {
        const qreal unit = mark.width() / 512., step = 390 * unit / (66 * ratio);  // source points in one point of the screen
        const QPointF device = corner * ratio;
        *at = QPoint(int(std::floor(device.x())), int(std::floor(device.y())));
        const int side = int(std::ceil(66 * ratio)) + 1;
        const QRectF part(66 * unit - (device.x() - at->x()) * step, 69 * unit - (device.y() - at->y()) * step, side * step, side * step);
        return mark.copy(part.toRect()).scaled(side, side, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    }

    // box-shadow:0 14px 28px #00000038,0 3px 7px #00000033
    static QImage cardShadow(qreal ratio)
    {
        const auto blurred = [](qreal scale, qreal blur, qreal down, qreal strength) {
            const int w = int(std::lround((Width + 2 * Margin) * scale)), h = int(std::lround((Height + 2 * Margin) * scale));
            QImage shape(w, h, QImage::Format_Alpha8);
            shape.fill(0);
            {
                QPainter p(&shape);
                p.setRenderHint(QPainter::Antialiasing);
                p.scale(scale, scale);
                p.setPen(Qt::NoPen);
                p.setBrush(Qt::black);
                p.drawRoundedRect(QRectF(Margin, Margin + down, Width, Height), 12, 12);
            }
            const qreal sigma = blur / 2 * scale;
            const int reach = int(std::ceil(3 * sigma));
            std::vector<float> bell(size_t(2 * reach + 1));
            float sum = 0;
            for (int k = -reach; k <= reach; ++k) sum += bell[size_t(k + reach)] = float(std::exp(-k * k / (2 * sigma * sigma)));
            std::vector<float> across(size_t(w) * size_t(h));
            for (int y = 0; y < h; ++y) {
                const uchar* line = shape.constScanLine(y);
                for (int x = 0; x < w; ++x) {
                    float all = 0;
                    for (int k = std::max(-reach, -x); k <= std::min(reach, w - 1 - x); ++k) all += bell[size_t(k + reach)] * line[x + k];
                    across[size_t(y) * size_t(w) + size_t(x)] = all / sum;
                }
            }
            QImage out(w, h, QImage::Format_ARGB32_Premultiplied);
            for (int y = 0; y < h; ++y) {
                auto* line = reinterpret_cast<QRgb*>(out.scanLine(y));
                for (int x = 0; x < w; ++x) {
                    float all = 0;
                    for (int k = std::max(-reach, -y); k <= std::min(reach, h - 1 - y); ++k) all += bell[size_t(k + reach)] * across[size_t(y + k) * size_t(w) + size_t(x)];
                    line[x] = qRgba(0, 0, 0, int(std::lround(all / sum * strength)));
                }
            }
            return out;
        };
        QImage out(QSize(int(std::lround((Width + 2 * Margin) * ratio)), int(std::lround((Height + 2 * Margin) * ratio))), QImage::Format_ARGB32_Premultiplied);
        out.fill(Qt::transparent);
        QPainter p(&out);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.drawImage(out.rect(), blurred(ratio, 7, 3, 0x33 / 255.));
        p.drawImage(out.rect(), blurred(ratio / 2, 28, 14, 0x38 / 255.));  // so soft that half the points say it all
        p.end();
        out.setDevicePixelRatio(ratio);
        return out;
    }

    void write(const QString& step, const QString& version, qreal ratio)
    {
        words = QImage(QSize(int(std::lround(Width * ratio)), int(std::lround(Height * ratio))), QImage::Format_ARGB32_Premultiplied);
        words.setDevicePixelRatio(ratio);
        words.fill(Qt::transparent);
        QPainter p(&words);
        p.setRenderHint(QPainter::TextAntialiasing);
        const auto text = [&p](const QRectF& box, int flags, int size, int weight, qreal spacing, const char* color, const QString& value) {
            QFont font(QStringLiteral("Segoe UI"));
            font.setPixelSize(size);
            font.setWeight(QFont::Weight(weight));
            font.setHintingPreference(QFont::PreferVerticalHinting);
            font.setStyleStrategy(QFont::NoSubpixelAntialias);
            if (spacing != 0) font.setLetterSpacing(QFont::AbsoluteSpacing, spacing);
            p.setFont(font);
            p.setPen(QColor(color));
            p.drawText(box, flags, QFontMetricsF(font).elidedText(value, Qt::ElideRight, box.width()));
        };
        text({20, 91, Width - 40., 30}, Qt::AlignCenter, 21, QFont::DemiBold, -.3, "#e8fffb", QStringLiteral("PGN Horizon"));
        text({20, 126, Width - 40., 20}, Qt::AlignCenter, 13, QFont::Normal, 0, "#b1d3d9", step);
        text({Width - 170., 16, 150, 17}, Qt::AlignRight | Qt::AlignVCenter, 12, QFont::Normal, 0, "#94bbc0", version);
        p.end();
        // The mockup's letters are light on dark, and a browser gives such letters more body than Qt does.
        for (int y = 0; y < words.height(); ++y) {
            auto* line = reinterpret_cast<QRgb*>(words.scanLine(y));
            for (int x = 0; x < words.width(); ++x) {
                const int alpha = qAlpha(line[x]);
                if (alpha == 0 || alpha == 255) continue;
                const qreal more = 255 * std::pow(alpha / 255., .6) / alpha;
                line[x] = qRgba(int(qRed(line[x]) * more), int(qGreen(line[x]) * more), int(qBlue(line[x]) * more), int(alpha * more));
            }
        }
    }

    // stage: 0 to 6, as in the mockup. breath: 0 to 1.
    void paint(QPainter& p, qreal stage, qreal breath) const
    {
        const auto halo = [](QPainter& c, QPointF at, qreal rx, qreal ry, const QColor& color, qreal opacity) {
            QRadialGradient light(0, 0, 1);
            light.setColorAt(0, motion::faded(color, opacity));
            light.setColorAt(.42, motion::faded(color, .37 * opacity));
            light.setColorAt(1, motion::faded(color, 0));
            c.save();
            c.translate(at);
            c.scale(rx, ry);
            c.fillRect(QRectF(-1, -1, 2, 2), light);
            c.restore();
        };
        const auto beam = [](QPainter& c, qreal from, qreal to, qreal y, const QColor& color, qreal width) {
            QLinearGradient line(from, 0, to, 0);
            for (const auto& [at, light] : {std::pair{0., 0.}, {.17, .4}, {.5, 1.}, {.83, .4}, {1., 0.}}) line.setColorAt(at, motion::faded(color, light));
            c.setPen(QPen(QBrush(line), width, Qt::SolidLine, Qt::FlatCap));
            c.drawLine(QPointF(from, y), QPointF(to, y));
        };
        const qreal ratio = words.isNull() ? 1. : words.devicePixelRatio();
        QImage card(QSize(int(std::lround(Width * ratio)), int(std::lround(Height * ratio))), QImage::Format_ARGB32_Premultiplied);
        card.setDevicePixelRatio(ratio);
        {
            QPainter c(&card);
            c.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
            // paint: linear-gradient from corner to corner, as a canvas lays it.
            QLinearGradient night(0, 0, Width, Height);
            night.setColorAt(0, QColor("#08242c"));
            night.setColorAt(.52, QColor("#061b23"));
            night.setColorAt(1, QColor("#04151d"));
            c.fillRect(QRectF(0, 0, Width, Height), night);
            // sunrise(c, n, p)
            const qreal y = Water, x = Width / 2., l = std::clamp(stage / 6, 0., 1.), light = .28 + .57 * l + .12 * breath;
            c.save();
            // The clip of the canvas is soft: the half line above y = 82.5 is lit by half.
            QImage sky(card.size(), QImage::Format_ARGB32_Premultiplied);
            sky.setDevicePixelRatio(ratio);
            {
                sky.fill(Qt::transparent);
                QPainter s(&sky);
                s.setRenderHints(c.renderHints());
                s.drawImage(QPointF(0, 0), card.copy());
                halo(s, {x, y}, 213, 28 + l * 58, QColor(38, 189, 196), light * .51);
                halo(s, {x, y}, 117, 15 + l * 34, QColor(73, 244, 184), light * .62);
                if (!mark.isNull()) {
                    const QPointF centre(x, y + 18 - l * 54);
                    s.save();
                    s.setCompositionMode(QPainter::CompositionMode_Screen);
                    s.setPen(Qt::NoPen);
                    QPoint place;
                    QBrush disc(markAt(centre - QPointF(33, 33), ratio, &place));
                    disc.setTransform(QTransform::fromScale(1 / ratio, 1 / ratio).translate(place.x(), place.y()));
                    s.setBrush(disc);
                    s.drawEllipse(centre, 33, 33);
                    s.restore();
                }
                halo(s, {x, y}, 102, 12, QColor(106, 254, 216), .33 + .18 * breath);
            }
            QBrush above(sky);
            above.setTransform(QTransform::fromScale(1 / ratio, 1 / ratio));
            sky.setDevicePixelRatio(1);
            above.setTextureImage(sky);
            c.setPen(Qt::NoPen);
            c.setBrush(above);
            c.drawRect(QRectF(0, 0, Width, y));
            c.restore();
            halo(c, {x, y + 1}, 158, 6, QColor(112, 247, 213), .2 + .22 * breath);
            beam(c, 0, Width, y, QColor(110, 241, 207), 1);
            beam(c, 115, 337, y, QColor(237, 255, 234), 1.5);  // 1.3 in the mockup: a browser lights the neighbours by whole quarters
            if (!words.isNull()) c.drawImage(QPointF(0, 0), words);
            // .panel:after, its border and the light on its upper edge, then the round corners of the panel.
            QPainterPath outer, inner, lower;
            outer.addRoundedRect(QRectF(0, 0, Width, Height), 12, 12);
            inner.addRoundedRect(QRectF(1, 1, Width - 2, Height - 2), 11, 11);
            lower.addRoundedRect(QRectF(1, 2, Width - 2, Height - 2), 11, 11);
            c.fillPath(inner - lower, QColor(0xca, 0xee, 0xef, 0x0b));
            c.fillPath(outer - inner, QColor("#2b5b63"));
            QImage shape(card.size(), QImage::Format_ARGB32_Premultiplied);
            shape.setDevicePixelRatio(ratio);
            shape.fill(Qt::transparent);
            {
                QPainter s(&shape);
                s.setRenderHint(QPainter::Antialiasing);
                s.fillPath(outer, Qt::black);
            }
            c.setCompositionMode(QPainter::CompositionMode_DestinationIn);
            c.drawImage(QPointF(0, 0), shape);
        }
        if (!shadow.isNull()) p.drawImage(QPointF(-Margin, -Margin), shadow);
        // .panel: its own ground, then what it holds, both rounded: together they make the edge of the corners.
        p.save();
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor("#061820"));
        p.drawRoundedRect(QRectF(0, 0, Width, Height), 12, 12);
        p.restore();
        p.drawImage(QPointF(0, 0), card);
    }
};
}
