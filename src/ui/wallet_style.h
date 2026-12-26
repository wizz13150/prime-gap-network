#pragma once
#include <QString>

namespace pgn::ui {
// A tooltip shows a text that looks like HTML as HTML. A name, a note or an answer of the node is shown as it is written.
inline QString plainTip(const QString& text)
{
    return text.isEmpty() ? QString{} : QStringLiteral("<span style='white-space:pre-wrap'>") + text.toHtmlEscaped() + QStringLiteral("</span>");
}
// The wallet's own look, on Horizon's colours.
//
// One accent (mint #69efc5) marks what to do next: the single filled button of
// a page and the selected tab. Everything else is an outline or plain text, so
// the eye goes to the balance first, then to Send. No text is under 12 px.
//   surface #061b22 · raised #0a2830 · lines #17434d / #256573
//   text #e8fffb · secondary #9fc4c4 · quiet #6f9296 · warning #ffad4a
inline constexpr int WalletBalancePx = 52;

// Tabs as plain words with an accent underline, instead of 8 px boxed capitals.
inline QString WalletTabStyle()
{
    return QStringLiteral(
        "QTabWidget::pane{border:0;border-top:1px solid #17434d;}"
        "QTabBar::tab{font:600 13px 'Segoe UI';min-height:0;padding:9px 18px;margin:0;color:#9fc4c4;"
        "background:transparent;border:0;border-bottom:2px solid transparent;}"
        "QTabBar::tab:selected{color:#e8fffb;border-bottom:2px solid #69efc5;}"
        "QTabBar::tab:hover{color:#e8fffb;background:transparent;}");
}

// Give this to the wallet account panel. A button becomes the filled one with
// setProperty("pgn_primary", true); keep it to one per page. One that destroys something takes "pgn_danger".
inline QString WalletAccountStyle()
{
    return WalletTabStyle() + QStringLiteral(
        "QLabel{font:13px 'Segoe UI';color:#9fc4c4;background:transparent;}"
        "QPushButton{font:600 13px 'Segoe UI';min-height:32px;padding:0 16px;border-radius:8px;"
        "background:transparent;color:#e8fffb;border:1px solid #256573;}"
        "QPushButton:hover{border-color:#69efc5;background:#0a2830;}"
        "QPushButton:disabled{color:#6f9296;border-color:#17434d;background:transparent;}"
        "QPushButton[pgn_primary=\"true\"]{background:#69efc5;color:#04161b;border:1px solid #69efc5;padding:0 26px;}"
        "QPushButton[pgn_primary=\"true\"]:hover{background:#8df5d5;border-color:#8df5d5;}"
        "QPushButton[pgn_primary=\"true\"]:disabled{background:#0a2830;color:#6f9296;border-color:#17434d;}"
        "QPushButton[pgn_danger=\"true\"]{color:#ff8a96;border-color:#ff6474;}"
        "QPushButton[pgn_danger=\"true\"]:hover{background:#2a0f16;border-color:#ff8a96;}"
        "QPushButton[pgn_danger=\"true\"]:disabled{color:#6f9296;border-color:#17434d;background:transparent;}"
        "QLineEdit{font:13px 'Segoe UI';}"
        "QTableWidget{font:13px 'Segoe UI';background:#061b22;alternate-background-color:#0a2830;color:#e8fffb;"
        "gridline-color:#12343d;border:1px solid #17434d;border-radius:8px;selection-background-color:#0d4948;"
        "selection-color:#ffffff;}"
        "QTableWidget::item{padding:5px 8px;}"
        // A chosen row is one flat band. Without this rule Windows 11 drew a framed box with a blue bar in every cell
        // of the row (Alex, 21 Dec 2026, Block Explorer transactions).
        "QTableWidget{outline:0;}QTableWidget::item:selected{background:#0d4948;color:#ffffff;border:0;}"
        "QHeaderView::section{font:600 12px 'Segoe UI';color:#9fc4c4;background:#0a2830;border:0;"
        "border-bottom:1px solid #17434d;padding:7px 8px;}"
        // Balances, Send, Receive, History read as tabs (mockup v5, Alex 13 Dec 2026): framed, the open one filled.
        "QTabWidget::pane{border:0;border-top:1px solid #163236;top:-1px;}"
        "QTabBar::tab{font:600 13px 'Segoe UI';padding:4px 16px;margin:0 6px 0 0;color:#8aa7ab;background:transparent;"
        "border:1px solid #23474b;border-radius:6px;}"
        "QTabBar::tab:selected{color:#e8fffb;background:#0c2a2c;border:1px solid #3fb89a;}"
        "QTabBar::tab:hover{color:#e8fffb;border-color:#3fb89a;}");
}

// The big balance, the caption above a figure, a smaller figure, and the line
// shown while there is nothing to list yet.
inline QString WalletBalanceStyle()
{
    return QStringLiteral("font:600 %1px 'Cascadia Mono','Consolas',monospace;color:#e8fffb;").arg(WalletBalancePx);
}
inline QString WalletCaptionStyle() { return QStringLiteral("font:600 12px 'Segoe UI';color:#9fc4c4;"); }
inline QString WalletFigureStyle(bool attention = false)
{
    return QStringLiteral("font:16px 'Cascadia Mono','Consolas',monospace;color:%1;")
        .arg(attention ? QStringLiteral("#ffad4a") : QStringLiteral("#e8fffb"));
}
inline QString WalletHintStyle() { return QStringLiteral("font:14px 'Segoe UI';color:#9fc4c4;padding:6px 0;"); }
}
