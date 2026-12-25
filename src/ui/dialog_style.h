#pragma once

#include "ui/panel_style.h"
#include <QPushButton>
#include <QStyle>

namespace pgn::ui {

enum class DialogButton { Discreet, Primary, Dangerous };

inline void dressDialogButton(QPushButton* button, DialogButton kind = DialogButton::Discreet)
{
    const char* role = kind == DialogButton::Primary ? "primary" :
                       kind == DialogButton::Dangerous ? "danger" : "discreet";
    if (button->property("horizonDialogButton").toString() != QLatin1String(role)) {
        button->setProperty("horizonDialogButton", role);
        button->style()->unpolish(button);
        button->style()->polish(button);
        button->update();
    }
    button->setFixedHeight(28);
    button->setAutoDefault(kind == DialogButton::Primary);
    button->setCursor(Qt::PointingHandCursor);
}

inline QString dialogStyle()
{
    using namespace panelColor;
    return QStringLiteral(
        "QDialog{background:%1;color:%2;}"
        "QLabel{background:transparent;color:%2;}"
        "QLabel[horizonDialogText=\"title\"]{font-size:23px;font-weight:600;}"
        "QLabel[horizonDialogText=\"secondary\"]{color:%3;}"
        "QLabel[horizonDialogText=\"section\"]{color:%3;font-size:12px;font-weight:600;}"
        "QFrame[horizonDialogPanel=\"true\"]{background:%4;border:1px solid %5;border-radius:8px;}"
        "QScrollArea{background:%1;border:0;}"
        "QAbstractItemView{background:%4;color:%2;border:1px solid %5;border-radius:8px;"
        " selection-background-color:%6;selection-color:%2;}"
        "QLineEdit,QComboBox,QTextEdit{background:%4;color:%2;border:1px solid %5;"
        " border-radius:6px;padding:4px 8px;selection-background-color:%6;selection-color:%2;}"
        "QTabWidget::pane{border:0;border-top:1px solid %5;}"
        "QTabBar::tab{color:%3;padding:6px 14px;border:1px solid transparent;"
        " border-bottom:2px solid transparent;}"
        "QTabBar::tab:hover,QTabBar::tab:selected{color:%2;}"
        "QTabBar::tab:selected{border-bottom-color:%7;}"
        "QScrollBar:vertical{background:%1;width:10px;margin:0;}"
        "QScrollBar::handle:vertical{background:%8;border-radius:4px;min-height:20px;}"
        "QScrollBar::add-line:vertical,QScrollBar::sub-line:vertical{height:0;}"
        "QPushButton{font-weight:600;min-height:26px;max-height:28px;padding:0 12px;color:%2;background:transparent;"
        " border:1px solid %8;border-radius:6px;}"
        "QPushButton:hover{background:%9;border-color:%7;}"
        "QPushButton:pressed{background:%6;}"
        "QPushButton[horizonDialogButton=\"primary\"]{background:%7;color:%1;border-color:%7;}"
        "QPushButton[horizonDialogButton=\"primary\"]:hover{background:%10;border-color:%10;}"
        "QPushButton[horizonDialogButton=\"primary\"]:pressed{background:%11;border-color:%11;}"
        "QPushButton[horizonDialogButton=\"danger\"]{color:%12;border-color:%13;}"
        "QPushButton[horizonDialogButton=\"danger\"]:hover{background:%14;border-color:%12;}"
        "QPushButton[horizonDialogButton=\"danger\"]:pressed{background:%13;}"
        "QPushButton:disabled,QPushButton[horizonDialogButton=\"primary\"]:disabled,"
        "QPushButton[horizonDialogButton=\"danger\"]:disabled{background:%4;color:%3;border-color:%5;}"
        "QPushButton:focus,QPushButton[horizonDialogButton]:focus,QLineEdit:focus,QTextEdit:focus,"
        "QComboBox:focus,QAbstractItemView:focus,QTabBar::tab:focus{border-color:%15;}"
    ).arg(Surface, Text, Secondary, Raised, Line, Selected, Accent, Edge, Hover)
     .arg(AccentHover, AccentPressed, Danger, DangerEdge, DangerSurface, Focus);
}

} // namespace pgn::ui
