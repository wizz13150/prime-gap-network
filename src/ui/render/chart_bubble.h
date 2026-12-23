#pragma once
#include <QColor>
#include <QFont>
#include <QFontMetricsF>
#include <QPainter>
#include <QString>
#include <algorithm>
#include <vector>

namespace pgn::ui {
// The exact-value bubble of the wallet charts. It is painted by the chart
// itself, so it follows the pointer at once, and its text is 12 px or more.
struct ChartBubbleRow {
    QString label, value;
    QColor color{QColor("#e8fffb")};
};

inline constexpr int ChartBubbleFontPx = 12;

inline QFont ChartTextFont(int pixels = ChartBubbleFontPx, bool strong = false)
{
    QFont font("Segoe UI");
    font.setPixelSize(pixels);
    if (strong) font.setWeight(QFont::DemiBold);
    return font;
}

inline QFont ChartNumberFont(int pixels = ChartBubbleFontPx)
{
    QFont font("Cascadia Mono");
    font.setStyleHint(QFont::Monospace);
    font.setPixelSize(pixels);
    return font;
}
}
