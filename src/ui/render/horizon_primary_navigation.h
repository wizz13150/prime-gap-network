#pragma once
#include <QIcon>
#include <QPainter>
#include <QPixmap>
#include <QPolygonF>
#include <QString>

inline constexpr int HorizonPrimaryTabWidth = 150;

// Horizon's primary coin-navigation skin. The zero minimum overrides the
// workspace form-button minimum: a 43px bar has 33px for its native buttons.
// PGN supplies its own labels, page bindings and status-event projection.
// The house of the validated Home mockup, in the ink its tab has: mint when Home is shown.
inline QIcon HorizonHomeIcon()
{
    QIcon icon;
    for (const bool shown : {false, true}) {
        QPixmap picture(QSize(17, 17) * 3);
        picture.setDevicePixelRatio(3);
        picture.fill(Qt::transparent);
        QPainter painter(&picture);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.scale(17 / 24., 17 / 24.);
        painter.setPen(QPen(QColor(shown ? "#69efc5" : "#78b9c6"), 1.75, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.drawPolyline(QPolygonF{{3, 11}, {12, 3}, {21, 11}});
        painter.drawPolyline(QPolygonF{{5, 10}, {5, 20}, {10, 20}, {10, 14}, {14, 14}, {14, 20}, {19, 20}, {19, 10}});
        painter.end();
        icon.addPixmap(picture, QIcon::Normal, shown ? QIcon::On : QIcon::Off);
    }
    return icon;
}

inline QString HorizonPrimaryNavigationStyle()
{
    return QStringLiteral(
        "QFrame#horizonCoinNavigation{background:#01070b;border-bottom:1px solid #123740;}"
        "QPushButton{min-height:0px;min-width:0px;background:#03151c;color:#78b9c6;"
        "border:1px solid #123e49;border-radius:9px;padding:2px 14px;text-align:left;"
        "font-family:monospace;font-size:8px;font-weight:700;}"
        "QPushButton:hover{background:#08252d;color:#e5fffb;border-color:#31808a;}"
        "QPushButton:checked{background:#0a3535;color:#69efc5;"
        "border:1px solid #69efc5;border-left:5px solid #ffad4a;}"
        "QPushButton:focus{border-color:#7eafb8;}"
        "QPushButton:checked:focus{border-left-color:#ffad4a;}");
}
