#pragma once
#include <QIcon>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPushButton>

namespace pgn::ui {

// The circular arrow of the bar's reset key under the graph (#rail-home in audit_native_rail.mjs), drawn the same
// way: a 14 px box, an open circle, its corner, 1.5 px round strokes (Alex, 22 Dec 2026: on Refresh).
inline QIcon refreshArrow(const QColor& ink){
    QIcon icon;
    for(const int scale:{2,3}){
        QPixmap image(14*scale,14*scale);image.setDevicePixelRatio(scale);image.fill(Qt::transparent);QPainter p(&image);p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(ink,1.5,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));p.setBrush(Qt::NoBrush);
        // SVG "M2.6 5.2A4.8 4.8 0 1 1 2.2 7.6M2.2 2.4v3h3": the circle of centre (7, 7), clockwise from 157.7 to 187.1 degrees.
        QPainterPath path;const QRectF circle(2.2,2.2,9.6,9.6);path.arcMoveTo(circle,157.7);path.arcTo(circle,157.7,-330.6);
        path.moveTo(2.2,2.4);path.lineTo(2.2,5.4);path.lineTo(5.2,5.4);p.drawPath(path);p.end();icon.addPixmap(image);
    }
    return icon;
}

// The Refresh button of Horizon, one look for every window: LoadingOutline animates it while it reads.
inline void dressRefreshButton(QPushButton* button){
    // Alex 22 Dec 2026: the circular arrow of the reset key under the graph, and only the height of its icon and text.
    button->setIcon(refreshArrow(QColor("#d7fff5")));button->setIconSize({14,14});button->setFixedHeight(22);button->setCursor(Qt::PointingHandCursor);
    button->setStyleSheet("QPushButton{min-height:20px;max-height:20px;min-width:0;background:#0d3a40;border:1px solid #2b8a7c;border-radius:7px;color:#d7fff5;font:600 12px 'Segoe UI';padding:0 12px 0 9px;} QPushButton:hover{background:#12525a;} QPushButton:pressed{background:#082d31;}");
}

} // namespace pgn::ui
