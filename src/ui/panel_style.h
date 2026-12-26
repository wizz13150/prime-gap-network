#pragma once
#include <QString>
namespace pgn::ui {
namespace panelColor {
inline const QString Surface = QStringLiteral("#010b10");
inline const QString Raised = QStringLiteral("#0a2830");
inline const QString Line = QStringLiteral("#17434d");
inline const QString Edge = QStringLiteral("#256573");
inline const QString Text = QStringLiteral("#e8fffb");
inline const QString Secondary = QStringLiteral("#9fc4c4");
inline const QString Accent = QStringLiteral("#69efc5");
inline const QString AccentHover = QStringLiteral("#8df5d5");
inline const QString AccentPressed = QStringLiteral("#54cbaa");
inline const QString Hover = QStringLiteral("#13545a");
inline const QString Selected = QStringLiteral("#164a4b");
inline const QString Danger = QStringLiteral("#ffb3b0");
inline const QString DangerEdge = QStringLiteral("#8f4d49");
inline const QString DangerSurface = QStringLiteral("#462728");
inline const QString Focus = QStringLiteral("#ffcd84");
}
// Shared PGN data-panel styling. Mining retains its original painted Horizon
// renderer; tables/forms use the same palette without per-frame style work.
inline QString dataPanelStyle(){return QStringLiteral(
 "QWidget{background:%1;color:#c9eee7;font-family:'Segoe UI';font-size:12px;}"
 "QLabel{background:transparent;} QLineEdit,QComboBox{min-height:0;min-width:0;background:#08242d;border:1px solid #286d73;border-radius:7px;padding:7px;}"
 "QAbstractSpinBox{min-height:0;min-width:0;} QAbstractSpinBox QLineEdit{min-height:0;min-width:0;}"
 "QPushButton{min-height:0;min-width:0;background:#0a333a;color:#bdfbea;border:1px solid #337e85;border-radius:7px;padding:7px;}"
 "QPushButton:hover{background:%2;border-color:%3;}"
 "QPushButton:disabled{color:#658387;border-color:#244248;}"
 "QTableWidget{background:#031820;alternate-background-color:#08242b;gridline-color:#163b46;border:1px solid #28616d;border-radius:7px;}"
 "QTableWidget::item{border:0;padding:3px;} QTableWidget::item:selected{background:%4;color:#e6fffa;}"
 // Without this the groove of a scroll bar is filled with Qt's grey dots.
 "QScrollBar::add-page,QScrollBar::sub-page{background:transparent;}"
 "QHeaderView::section{background:#0a2933;color:#a8dfdb;border:0;padding:6px;} QSplitter::handle{background:#15363e;}"
 ).arg(panelColor::Surface, panelColor::Hover, panelColor::Accent, panelColor::Selected);
}
}
