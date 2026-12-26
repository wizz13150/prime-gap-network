#pragma once

#include "ui/panel_style.h"
#include <QDialogButtonBox>
#include <QInputDialog>
#include <QLabel>
#include <QLayout>
#include <QMessageBox>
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
        // The main window asks for small machine letters on its keys and tables: a dialog names its own letters each time.
        "QAbstractItemView,QHeaderView::section,QTabBar::tab{font-family:'Segoe UI';font-size:13px;font-weight:400;}"
        "QAbstractItemView{background:%4;color:%2;border:1px solid %5;border-radius:8px;"
        " selection-background-color:%6;selection-color:%2;}"
        "QLineEdit,QComboBox,QTextEdit,QPlainTextEdit{font-family:'Segoe UI';font-size:13px;font-weight:400;background:%4;color:%2;border:1px solid %5;"
        " border-radius:6px;padding:4px 8px;selection-background-color:%6;selection-color:%2;}"
        "QTabWidget::pane{border:0;border-top:1px solid %5;}"
        "QTabBar::tab{color:%3;padding:6px 14px;border:1px solid transparent;"
        " border-bottom:2px solid transparent;}"
        "QTabBar::tab:hover,QTabBar::tab:selected{color:%2;}"
        "QTabBar::tab:selected{border-bottom-color:%7;}"
        "QScrollBar:vertical{background:%1;width:10px;margin:0;}"
        "QScrollBar::handle:vertical{background:%8;border-radius:4px;min-height:20px;}"
        "QScrollBar::add-line:vertical,QScrollBar::sub-line:vertical{height:0;}"
        "QPushButton{font-family:'Segoe UI';font-size:13px;font-weight:600;min-height:26px;max-height:28px;padding:0 12px;color:%2;background:transparent;"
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
        "QPushButton:focus,QPushButton[horizonDialogButton]:focus,QLineEdit:focus,QTextEdit:focus,QPlainTextEdit:focus,"
        "QComboBox:focus,QAbstractItemView:focus,QTabBar::tab:focus{border-color:%15;}"
    ).arg(Surface, Text, Secondary, Raised, Line, Selected, Accent, Edge, Hover)
     .arg(AccentHover, AccentPressed, Danger, DangerEdge, DangerSurface, Focus);
}

// What is asked in larger letters, what it means under it in softer ones. A text without a short first line is all
// explanation. A box that already writes rich text keeps it.
inline void questionText(QMessageBox* box)
{
    if (box->textFormat() == Qt::RichText || (box->textFormat() != Qt::PlainText && Qt::mightBeRichText(box->text()))) return;
    const auto safe = [](const QString& text) { return text.toHtmlEscaped().replace('\n', QStringLiteral("<br/>")); };
    const QString plain = box->text().trimmed();
    int cut = plain.indexOf('\n');
    if (cut < 0) {  // "Replace the recording? Unsaved samples are lost.": the question, then what it means
        const int mark = plain.indexOf(QStringLiteral("? "));
        cut = mark > 0 ? mark + 1 : plain.size();
    }
    const bool headed = cut <= 90;
    const QString head = headed ? plain.left(cut) : QString{}, rest = headed ? plain.mid(cut).trimmed() : plain;
    QString shown;
    if (!head.isEmpty()) shown += QStringLiteral("<div style='font-size:16px;font-weight:600;color:%1;'>%2</div>").arg(panelColor::Text, safe(head));
    if (!rest.isEmpty()) shown += QStringLiteral("<div style='font-size:13px;color:%1;margin-top:%2px;'>%3</div>")
                                      .arg(panelColor::Secondary, QString::number(head.isEmpty() ? 0 : 8), safe(rest));
    box->setTextFormat(Qt::RichText);
    box->setText(shown);
}

// Every small question of Horizon wears the dialog style, without each caller having to ask for it (Alex, 25 Dec 2026:
// one style everywhere). Called as the window opens; a window with a style of its own keeps it.
inline void dressQuestion(QWidget* window)
{
    auto* box = qobject_cast<QMessageBox*>(window);
    auto* entry = qobject_cast<QInputDialog*>(window);
    if ((!box && !entry) || !window->styleSheet().isEmpty()) return;
    window->setStyleSheet(dialogStyle());
    // Nothing is destroyed by the Enter key: a question that says nothing about it waits on Cancel.
    if (box && !box->defaultButton() && box->button(QMessageBox::Cancel)) box->setDefaultButton(QMessageBox::Cancel);
    const auto* standard = box ? box->defaultButton() : nullptr;
    for (auto* buttons : window->findChildren<QDialogButtonBox*>())
        for (auto* each : buttons->buttons()) {
            auto* button = qobject_cast<QPushButton*>(each);
            if (!button || button->property("horizonDialogButton").isValid()) continue;
            button->setIcon({});  // the word says it
            const auto role = buttons->buttonRole(each);
            const bool goes = role == QDialogButtonBox::AcceptRole || role == QDialogButtonBox::YesRole;
            dressDialogButton(button, role == QDialogButtonBox::DestructiveRole ? DialogButton::Dangerous :
                                      goes ? DialogButton::Primary : DialogButton::Discreet);
            if (box) button->setAutoDefault(button == standard);
        }
    if (entry) {
        entry->setMinimumWidth(380);
        if (entry->layout()) entry->layout()->setContentsMargins(20, 18, 20, 16);
        return;
    }
    box->setIconPixmap({});  // the question says it; the drawings of Windows are not ours
    questionText(box);
    if (box->layout()) box->layout()->setContentsMargins(4, 18, 20, 16);  // Qt keeps its own indent on the left
}

} // namespace pgn::ui
