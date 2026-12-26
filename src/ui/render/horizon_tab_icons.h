#pragma once
#include <QColor>
#include <QIcon>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPolygonF>
#include <functional>

// The small drawings of the tabs and of their pages: one line, one weight, on a square of 24, in the ink of the tab
// that carries them (mint when it is shown). The house of Home set the hand; every other one follows it.
namespace pgn::ui {
enum class TabIcon { None, Home, Pgn, Wallet, Social, Mining, Tickets, Lens, Benchmark, Diagnostics, Coins, Network, Vanity, Chat, Leaderboard, News, Links, Processor, Engine, Card, List, Memory };

inline void drawTabIcon(QPainter& p, TabIcon icon)
{
    const auto line = [&](std::initializer_list<QPointF> points) { p.drawPolyline(QPolygonF(points)); };
    const auto dot = [&](double x, double y, double r = 1.1) { p.save(); p.setBrush(p.pen().color()); p.setPen(Qt::NoPen); p.drawEllipse(QPointF(x, y), r, r); p.restore(); };
    const auto ring = [&](double x, double y, double r) { p.drawEllipse(QPointF(x, y), r, r); };
    QPainterPath path;
    switch (icon) {
    case TabIcon::None: break;
    case TabIcon::Home:
        line({{3, 11}, {12, 3}, {21, 11}});
        line({{5, 10}, {5, 20}, {10, 20}, {10, 14}, {14, 14}, {14, 20}, {19, 20}, {19, 10}});
        break;
    case TabIcon::Pgn:  // two primes, and the gap measured between them
        line({{4, 4}, {4, 20}});
        line({{20, 4}, {20, 20}});
        line({{8, 12}, {16, 12}});
        line({{10.2, 9.4}, {7.6, 12}, {10.2, 14.6}});
        line({{13.8, 9.4}, {16.4, 12}, {13.8, 14.6}});
        break;
    case TabIcon::Wallet:
        path.moveTo(18, 7); path.lineTo(18, 5.6); path.quadTo(18, 4, 16.4, 4); path.lineTo(5.6, 4); path.quadTo(3, 4, 3, 6.6);
        path.lineTo(3, 17.4); path.quadTo(3, 20, 5.6, 20); path.lineTo(18.6, 20); path.quadTo(21, 20, 21, 17.6);
        path.lineTo(21, 9.4); path.quadTo(21, 7, 18.6, 7); path.lineTo(5.4, 7);
        p.drawPath(path);
        dot(16.8, 13.5, 1.5);
        break;
    case TabIcon::Social:
        ring(9, 8, 3.6);
        path.moveTo(2.6, 20); path.cubicTo(2.6, 15.6, 5.4, 14.2, 9, 14.2); path.cubicTo(12.6, 14.2, 15.4, 15.6, 15.4, 20);
        path.moveTo(15.6, 4.8); path.cubicTo(19.8, 5, 19.8, 11, 15.8, 11.3);
        path.moveTo(18, 14.8); path.cubicTo(20.4, 15.6, 21.4, 17.2, 21.4, 20);
        p.drawPath(path);
        break;
    case TabIcon::Mining:  // a pickaxe
        line({{4, 20}, {14.6, 9.4}});
        path.moveTo(8, 4.4); path.cubicTo(13, 3.4, 20.6, 11, 19.6, 16);
        p.drawPath(path);
        line({{12.6, 6.4}, {17.6, 11.4}});
        break;
    case TabIcon::Tickets:
        path.moveTo(3, 6); path.lineTo(21, 6); path.lineTo(21, 9.6); path.cubicTo(17.8, 9.8, 17.8, 14.2, 21, 14.4); path.lineTo(21, 18);
        path.lineTo(3, 18); path.lineTo(3, 14.4); path.cubicTo(6.2, 14.2, 6.2, 9.8, 3, 9.6); path.closeSubpath();
        p.drawPath(path);
        line({{9, 12.2}, {11.2, 14.4}, {15.2, 9.8}});
        break;
    case TabIcon::Lens:
        ring(10.4, 10.4, 7);
        line({{15.6, 15.6}, {21, 21}});
        line({{7.4, 12.8}, {7.4, 10.8}});
        line({{10.4, 12.8}, {10.4, 7.6}});
        line({{13.4, 12.8}, {13.4, 9.6}});
        break;
    case TabIcon::Benchmark:
        path.arcMoveTo(3, 5, 18, 18, 205); path.arcTo(3, 5, 18, 18, 205, -230);
        p.drawPath(path);
        line({{12, 14}, {16.2, 8.8}});
        dot(12, 14, 1.6);
        break;
    case TabIcon::Diagnostics:
        line({{2.6, 12.4}, {7, 12.4}, {9.6, 5}, {14, 19}, {16.8, 12.4}, {21.4, 12.4}});
        break;
    case TabIcon::Coins:
        p.drawEllipse(QRectF(3, 4, 13, 5.4));
        path.moveTo(3, 6.7); path.lineTo(3, 11.6); path.cubicTo(3, 15, 16, 15, 16, 11.6); path.lineTo(16, 6.7);
        path.moveTo(3, 11.6); path.lineTo(3, 16.6); path.cubicTo(3, 18.6, 7, 19.6, 10.4, 19.2);
        p.drawPath(path);
        ring(17, 17, 4.4);
        break;
    case TabIcon::Network:
        ring(12, 5, 2.4); ring(5, 18.4, 2.4); ring(19, 18.4, 2.4);
        line({{10.8, 7.3}, {6.2, 16.1}});
        line({{13.2, 7.3}, {17.8, 16.1}});
        line({{7.6, 18.4}, {16.4, 18.4}});
        break;
    case TabIcon::Vanity:  // a name chosen, and its spark
        path.moveTo(11, 4); path.cubicTo(11.8, 9.4, 12.8, 10.6, 18, 11.6); path.cubicTo(12.8, 12.6, 11.8, 13.8, 11, 19.2);
        path.cubicTo(10.2, 13.8, 9.2, 12.6, 4, 11.6); path.cubicTo(9.2, 10.6, 10.2, 9.4, 11, 4);
        p.drawPath(path);
        line({{18.6, 3.4}, {18.6, 7.4}});
        line({{16.6, 5.4}, {20.6, 5.4}});
        dot(19, 18, 1.2);
        break;
    case TabIcon::Chat:
        path.moveTo(5.6, 4); path.lineTo(18.4, 4); path.quadTo(21, 4, 21, 6.6); path.lineTo(21, 13.4); path.quadTo(21, 16, 18.4, 16);
        path.lineTo(11, 16); path.lineTo(6.4, 20.4); path.lineTo(6.4, 16); path.lineTo(5.6, 16); path.quadTo(3, 16, 3, 13.4); path.lineTo(3, 6.6); path.quadTo(3, 4, 5.6, 4);
        p.drawPath(path);
        dot(8, 10); dot(12, 10); dot(16, 10);
        break;
    case TabIcon::Leaderboard:
        line({{3, 20}, {3, 13.4}, {9, 13.4}, {9, 20}});
        line({{9, 20}, {9, 5}, {15, 5}, {15, 20}});
        line({{15, 10}, {21, 10}, {21, 20}});
        line({{2, 20}, {22, 20}});
        break;
    case TabIcon::News:  // a megaphone
        path.moveTo(4, 9.4); path.lineTo(8.4, 9.4); path.lineTo(17.4, 4.6); path.lineTo(17.4, 18.4); path.lineTo(8.4, 13.8); path.lineTo(4, 13.8); path.closeSubpath();
        path.moveTo(7, 14); path.lineTo(8.6, 20); path.lineTo(11.4, 20); path.lineTo(10.4, 15);
        path.moveTo(20.4, 9); path.cubicTo(21.8, 10.4, 21.8, 12.6, 20.4, 14);
        p.drawPath(path);
        break;
    case TabIcon::Links:
        path.moveTo(10, 14); path.cubicTo(11.8, 16.2, 14.6, 16.2, 16.4, 14.4); path.lineTo(19.8, 11); path.cubicTo(23.4, 7, 17.4, 1, 13.4, 4.6); path.lineTo(11.8, 6.2);
        path.moveTo(14, 10); path.cubicTo(12.2, 7.8, 9.4, 7.8, 7.6, 9.6); path.lineTo(4.2, 13); path.cubicTo(.6, 17, 6.6, 23, 10.6, 19.4); path.lineTo(12.2, 17.8);
        p.drawPath(path);
        break;
    case TabIcon::Processor:
        p.drawRoundedRect(QRectF(6, 6, 12, 12), 2, 2);
        p.drawRect(QRectF(10, 10, 4, 4));
        for (const double at : {9., 15.}) { line({{at, 2.6}, {at, 6}}); line({{at, 18}, {at, 21.4}}); line({{2.6, at}, {6, at}}); line({{18, at}, {21.4, at}}); }
        break;
    case TabIcon::Engine:  // what runs, and with which settings
        line({{3, 7}, {11, 7}}); ring(13.6, 7, 2.5); line({{16.2, 7}, {21, 7}});
        line({{3, 17}, {6, 17}}); ring(8.6, 17, 2.5); line({{11.2, 17}, {21, 17}});
        break;
    case TabIcon::Card:  // a graphics card and its two fans
        line({{2.6, 4}, {2.6, 20}});
        p.drawRoundedRect(QRectF(2.6, 6.4, 18.8, 10), 1.6, 1.6);
        ring(8.4, 11.4, 2.5); ring(15.6, 11.4, 2.5);
        line({{7, 16.4}, {7, 19.4}, {14, 19.4}, {14, 16.4}});
        break;
    case TabIcon::List:
        for (const double at : {6., 12., 18.}) { dot(4.4, at, 1.3); line({{8.6, at}, {20.6, at}}); }
        break;
    case TabIcon::Memory:  // a memory strip
        line({{2.6, 16.4}, {2.6, 7}, {21.4, 7}, {21.4, 16.4}, {13.6, 16.4}, {12.6, 14.8}, {11.4, 14.8}, {10.4, 16.4}, {2.6, 16.4}});
        for (const double at : {6.4, 12., 17.6}) line({{at, 9.8}, {at, 12.4}});
        break;
    }
}

// The lamp of the wallet: is the node there? It sits on the corner of the drawing, like the presence of a person.
inline const QColor NodeOnline("#39dc8a"), NodeOffline("#ff5d6c");
inline QIcon tabIcon(TabIcon which, int side = 17, const QColor& lamp = {})
{
    if (which == TabIcon::None) return {};
    QIcon icon;
    for (const bool shown : {false, true}) {
        QPixmap picture(QSize(side, side) * 3);
        picture.setDevicePixelRatio(3);
        picture.fill(Qt::transparent);
        QPainter painter(&picture);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.scale(side / 24., side / 24.);
        painter.setPen(QPen(QColor(shown ? "#69efc5" : "#78b9c6"), 1.75, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        drawTabIcon(painter, which);
        if (lamp.isValid()) {
            const QRectF at(13.4, 13.4, 10.2, 10.2);
            painter.setCompositionMode(QPainter::CompositionMode_Clear);
            painter.setPen(Qt::NoPen);
            painter.setBrush(Qt::black);
            painter.drawEllipse(at);
            painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
            painter.setBrush(lamp);
            painter.drawEllipse(at.adjusted(1.6, 1.6, -1.6, -1.6));
        }
        painter.end();
        icon.addPixmap(picture, QIcon::Normal, shown ? QIcon::On : QIcon::Off);
    }
    return icon;
}
} // namespace pgn::ui
