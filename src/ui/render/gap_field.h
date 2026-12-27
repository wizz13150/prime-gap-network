#pragma once

#include <QColor>
#include <QImage>
#include <QPointF>
#include <algorithm>
#include <array>
#include <cmath>

namespace pgn::ui {

// The field of the ticket rail: a wide pale line, the mist between its two edges, a thin line. It is drawn sixteen times a
// second while gaps arrive. A painter strokes the 256 segments as any path, which took two thirds of the rail on 27 Dec
// 2026; the two edges run from left to right, so each column is worked out by itself, to the same image.
struct GapField {
    static constexpr int Segments = 128;
    using Edge = std::array<QPointF, Segments + 1>;  // from left to right, evenly spaced
    struct Stop { double at; QColor color; };

    Edge top, bottom;
    std::array<Stop, 4> mist;  // across the field, the first at 0 and the last at 1
    QColor wide, thin;
    double wideWidth = 8, thinWidth = .9;

    // On a transparent image, whose pixel ratio is taken into account.
    void draw(QImage& image) const
    {
        const double ratio = image.devicePixelRatio(), left = top.front().x() * ratio, right = top.back().x() * ratio;
        const double step = (right - left) / Segments;
        if (step <= 0) return;
        const int stride = int(image.bytesPerLine() / sizeof(QRgb));
        auto* pixels = reinterpret_cast<QRgb*>(image.bits());
        const auto wideInk = ink(wide), thinInk = ink(thin);
        std::array<Ink, 4> mistInk;
        for (std::size_t i = 0; i < mist.size(); ++i) mistInk[i] = ink(mist[i].color);
        for (int x = std::max(0, int(std::floor(left))); x < std::min(image.width(), int(std::ceil(right))); ++x) {
            const double at = std::clamp((x + .5 - left) / step, 0., double(Segments));
            const int segment = std::min(int(at), Segments - 1);
            const auto edge = [&](const Edge& points) {
                const double from = points[segment].y() * ratio, rise = points[segment + 1].y() * ratio - from;
                return Line{from + rise * (at - segment), std::hypot(1., rise / step)};
            };
            const Line up = edge(top), down = edge(bottom);
            const double u = at / Segments;
            std::size_t part = 0;
            while (part + 2 < mist.size() && u > mist[part + 1].at) ++part;
            const auto fog = mix(mistInk[part], mistInk[part + 1], (u - mist[part].at) / (mist[part + 1].at - mist[part].at));
            const double within = std::min<double>(x + 1, right) - std::max<double>(x, left);
            const double wideHalf = wideWidth * ratio / 2, thinHalf = thinWidth * ratio / 2;
            const int first = std::max(0, int(std::floor(std::min(up.y - wideHalf * up.stretch, down.y - wideHalf * down.stretch))));
            const int last = std::min(image.height() - 1, int(std::floor(std::max(up.y + wideHalf * up.stretch, down.y + wideHalf * down.stretch))));
            const QRgb inside = pack(fog);
            for (int y = first; y <= last; ++y) {
                const double pale = lines(y, up, down, wideHalf), line = lines(y, up, down, thinHalf), fill = overlap(y, up.y, down.y);
                auto& pixel = pixels[std::ptrdiff_t(y) * stride + x];
                if (pale <= 0 && line <= 0 && fill >= 1 && within >= 1) { pixel = inside; continue; }
                Ink sum{};
                over(sum, wideInk, pale * within);
                over(sum, fog, fill * within);
                over(sum, thinInk, line * within);
                pixel = pack(sum);
            }
        }
    }

private:
    struct Line { double y, stretch; };  // where the edge crosses the column, and how much its slope widens a line there
    struct Ink { double r, g, b, a; };   // premultiplied, 0 to 255

    static Ink ink(const QColor& color)
    {
        const double a = color.alphaF();
        return {color.redF() * a * 255, color.greenF() * a * 255, color.blueF() * a * 255, a * 255};
    }
    static Ink mix(const Ink& a, const Ink& b, double part)
    {
        return {std::lerp(a.r, b.r, part), std::lerp(a.g, b.g, part), std::lerp(a.b, b.b, part), std::lerp(a.a, b.a, part)};
    }
    static void over(Ink& under, const Ink& on, double cover)
    {
        const double left = 1 - on.a * cover / 255;
        under = {on.r * cover + under.r * left, on.g * cover + under.g * left, on.b * cover + under.b * left, on.a * cover + under.a * left};
    }
    static QRgb pack(const Ink& ink)
    {
        const auto level = [](double value) { return int(value + .5); };
        return qRgba(level(ink.r), level(ink.g), level(ink.b), level(ink.a));
    }
    // How much of the row lies between the two heights.
    static double overlap(int row, double from, double to) { return std::max(0., std::min<double>(row + 1, to) - std::max<double>(row, from)); }
    // How much of the row the two lines cover together, as a painter counts it at the tips, where they meet.
    static double lines(int row, const Line& up, const Line& down, double half)
    {
        return std::min(1., overlap(row, up.y - half * up.stretch, up.y + half * up.stretch) +
                            overlap(row, down.y - half * down.stretch, down.y + half * down.stretch));
    }
};

}  // namespace pgn::ui
