// How a part that opens under a line, or lies among others, is told from what follows it (Alex, 25 Dec 2026: "the same
// colour, I do not see where it ends"). One look for the whole application: a ground one tone lighter than the page, an
// edge on the left that ties it to the line it belongs to, and a rule that closes it.
#pragma once

#include <QPainter>
#include <QRect>

namespace pgn::ui::openPart {
inline constexpr QRgb Ground = 0xff0a2630, Edge = 0xff4bc9b0, Close = 0xff245e69;
inline constexpr int EdgeWidth = 3, CloseHeight = 2;

inline void paint(QPainter& p, const QRect& area)
{
    p.fillRect(area, QColor::fromRgba(Ground));
    p.fillRect(QRect(area.left(), area.top(), EdgeWidth, area.height()), QColor::fromRgba(Edge));
    p.fillRect(QRect(area.left(), area.bottom() - CloseHeight + 1, area.width(), CloseHeight), QColor::fromRgba(Close));
}
}
