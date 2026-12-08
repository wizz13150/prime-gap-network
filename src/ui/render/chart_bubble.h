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

// Draws the bubble beside `anchor`, inside `bounds`; returns where it went.
inline QRectF PaintChartBubble(QPainter& painter, const QRectF& bounds, const QPointF& anchor,
                               const QString& title, const std::vector<ChartBubbleRow>& rows)
{
    const QFont titleFont = ChartTextFont(ChartBubbleFontPx + 1, true), labelFont = ChartTextFont(), valueFont = ChartNumberFont();
    const QFontMetricsF titleMetrics(titleFont), labelMetrics(labelFont), valueMetrics(valueFont);
    const double pad = 10., gap = 14., line = std::max(labelMetrics.height(), valueMetrics.height()) + 3.;
    double labels = 0., values = 0.;
    for (const auto& row : rows) {
        labels = std::max(labels, labelMetrics.horizontalAdvance(row.label));
        values = std::max(values, valueMetrics.horizontalAdvance(row.value));
    }
    const double width = std::min(bounds.width(), std::max(titleMetrics.horizontalAdvance(title), labels + gap + values) + 2. * pad);
    const double height = std::min(bounds.height(), titleMetrics.height() + 4. + line * double(rows.size()) + 2. * pad);
    double left = anchor.x() + 14.;
    if (left + width > bounds.right()) left = anchor.x() - 14. - width;
    left = std::clamp(left, bounds.left(), std::max(bounds.left(), bounds.right() - width));
    const double top = std::clamp(anchor.y() - height / 2., bounds.top(), std::max(bounds.top(), bounds.bottom() - height));
    const QRectF box(left, top, width, height);

    painter.save();
    painter.setClipping(false);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QPen(QColor("#256573"), 1));
    painter.setBrush(QColor(4, 17, 24, 246));
    painter.drawRoundedRect(box, 8, 8);
    painter.setClipRect(box.adjusted(pad - 2., pad - 2., -pad + 2., -pad + 2.));
    painter.setFont(titleFont);
    painter.setPen(QColor("#e8fffb"));
    double y = box.top() + pad;
    painter.drawText(QRectF(box.left() + pad, y, width - 2. * pad, titleMetrics.height()), Qt::AlignLeft | Qt::AlignVCenter, title);
    y += titleMetrics.height() + 4.;
    for (const auto& row : rows) {
        painter.setFont(labelFont);
        painter.setPen(QColor("#9fc4c4"));
        painter.drawText(QRectF(box.left() + pad, y, labels, line), Qt::AlignLeft | Qt::AlignVCenter, row.label);
        painter.setFont(valueFont);
        painter.setPen(row.color);
        painter.drawText(QRectF(box.left() + pad + labels + gap, y, width - 2. * pad - labels - gap, line),
                         Qt::AlignRight | Qt::AlignVCenter, row.value);
        y += line;
    }
    painter.restore();
    return box;
}
}
