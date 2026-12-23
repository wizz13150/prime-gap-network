#pragma once
#include <QMenu>
#include <QMessageBox>
#include <QString>
namespace pgn::ui {
// Operator-directed mixed surfaces: Horizon chrome; neutral reading/editing.
// Selectors are confined to this component and exclude primary/subtab chrome.
inline QString SocialLightStyle(){return QStringLiteral(R"QSS(
QWidget#pgn-social-workspace {background:#041319;}
QWidget[socialSurface="true"], QWidget[socialSurface="true"] QWidget {
 background:#041319;color:#c9eee7;font:14px "Segoe UI";
}
QWidget[socialSurface="true"] QLabel {background:transparent;}
QLabel[socialSurface="true"] {background:#041319;color:#9db6b9;font:12px "Segoe UI";}
QWidget[socialSurface="true"] QLabel[caption="true"] {font:12px "Segoe UI";color:#9db6b9;}
QWidget[socialSurface="true"] QLabel[heading="true"] {font:600 16px "Segoe UI";color:#e8fffb;}
QWidget[socialSurface="true"] QLineEdit, QWidget[socialSurface="true"] QPlainTextEdit,
QWidget[socialSurface="true"] QComboBox, QWidget[socialSurface="true"] QSpinBox {
 background:#eaf0ef;color:#161616;border:1px solid #6c898d;border-radius:5px;padding:5px 9px;
 selection-background-color:#bad4d4;selection-color:#161616;min-height:24px;
}
QWidget[socialSurface="true"] QLineEdit:focus, QWidget[socialSurface="true"] QPlainTextEdit:focus,
QWidget[socialSurface="true"] QComboBox:focus {border:2px solid #458a8f;padding:4px 8px;}
QWidget[socialSurface="true"] QPushButton {
 background:#09262d;color:#c9eee7;border:1px solid #547b82;border-radius:5px;padding:4px 12px;min-height:24px;
}
QWidget[socialSurface="true"] QPushButton:hover {background:#16434a;}
QWidget[socialSurface="true"] QPushButton:checked {background:#16434a;color:#ffffff;}
QWidget[socialSurface="true"] QPushButton:focus {border:2px solid #69efc5;padding:3px 11px;}
QWidget[socialSurface="true"] QPushButton:disabled {background:#0b2027;color:#91aaad;border-color:#27444c;}
QWidget[socialSurface="true"] QLineEdit:disabled, QWidget[socialSurface="true"] QPlainTextEdit:disabled {background:#dfe7e7;color:#525252;border-color:#6c898d;}
QWidget[socialSurface="true"] QListWidget, QWidget[socialSurface="true"] QTextBrowser,
QWidget[socialSurface="true"] QTableWidget,
QWidget[socialSurface="true"] QListWidget QWidget, QWidget[socialSurface="true"] QTextBrowser QWidget,
QWidget[socialSurface="true"] QTableWidget QWidget {
 background:#dfe7e7;color:#161616;border:0;border-radius:0;padding:0;
 selection-background-color:#c3d4d4;selection-color:#161616;gridline-color:#bdcccc;
}
QWidget[socialSurface="true"] QListWidget::item {padding:7px;}
QWidget[socialSurface="true"] QListWidget::item:hover {background:#d4dfdf;}
QWidget[socialSurface="true"] QListWidget::item:selected {background:#c3d4d4;color:#161616;}
QWidget[socialSurface="true"] QHeaderView::section {background:#09262d;color:#c9eee7;border:0;border-bottom:1px solid #547b82;padding:9px;font:600 14px "Segoe UI";}
QWidget[socialSurface="true"] QComboBox::drop-down {width:24px;border:0;background:#dfe7e7;}
QWidget[socialSurface="true"] QComboBox::down-arrow {image:none;width:11px;height:7px;}
QWidget[socialSurface="true"] QSpinBox::up-arrow, QWidget[socialSurface="true"] QSpinBox::down-arrow {image:none;}
QWidget[socialSurface="true"] QComboBox QAbstractItemView {background:#eaf0ef;color:#161616;selection-background-color:#c3d4d4;selection-color:#161616;}
QWidget[socialSurface="true"] QTabWidget::pane {border:0;background:#041319;}
QWidget[socialSurface="true"] QTabBar::tab {background:#09262d;color:#c9eee7;padding:8px 18px;}
QWidget[socialSurface="true"] QTabBar::tab:selected {background:#16434a;border-bottom:2px solid #69efc5;}
QWidget[socialSurface="true"] QScrollBar:vertical {background:#dfe7e7;width:9px;margin:0;}
QWidget[socialSurface="true"] QScrollBar::handle:vertical {background:#80989b;min-height:24px;border-radius:4px;}
QWidget[socialSurface="true"] QScrollBar::add-line:vertical, QWidget[socialSurface="true"] QScrollBar::sub-line:vertical {height:0;}
QWidget[socialSurface="true"] QLineEdit#pgn-social-search-1, QWidget[socialSurface="true"] QLineEdit#pgn-social-search-2, QWidget[socialSurface="true"] QLineEdit#pgn-social-search-3 {background:#09262d;color:#c9eee7;border-color:#547b82;}
QWidget[socialSurface="true"] QToolTip {background:#09262d;color:#c9eee7;border:1px solid #547b82;}
QWidget[socialSurface="true"] QMenu {background:#09262d;color:#c9eee7;border:1px solid #547b82;}
QWidget[socialSurface="true"] QMenu::item:selected {background:#16434a;}
)QSS");}
// Every Social context menu, styled on its own: a popup does not reliably inherit the page's sheet, and the
// hovered entry must light up like any desktop menu (Alex, 10 Dec 2026: "elles vont pas se mettre en evidence").
inline QString SocialMenuStyle(){return QStringLiteral(R"QSS(
QMenu {background:#09262d;color:#c9eee7;border:1px solid #547b82;border-radius:6px;padding:4px;font:13px "Segoe UI";}
QMenu::item {background:transparent;padding:6px 22px 6px 14px;border-radius:4px;}
QMenu::item:selected {background:#1d5a63;color:#ffffff;}
QMenu::item:pressed {background:#2a7480;color:#ffffff;}
QMenu::item:disabled {color:#5f7f85;background:transparent;}
QMenu::separator {height:1px;background:#244b52;margin:4px 8px;}
)QSS");}
// A question asked from the chat (delete, ban, a name to type): the colours and large buttons of the profile's own
// questions (styleProfileDialog in public_profile_button.h), the button that acts standing out.
inline QString SocialQuestionStyle(){return QStringLiteral(R"QSS(
QDialog,QMessageBox,QInputDialog {background:#0b1d24;}
QInputDialog,QMessageBox {border:1px solid #2f5560;}
QLabel {color:#d8f1ee;font:13px "Segoe UI";background:transparent;}
QLineEdit {background:#091b23;color:#dff5f2;border:1px solid #2f5560;border-radius:7px;padding:6px 8px;font:13px "Segoe UI";min-width:280px;selection-background-color:#0d4948;selection-color:#ffffff;}
QLineEdit:focus {border-color:#4bc9b0;}
QPlainTextEdit {background:#091b23;color:#dff5f2;border:1px solid #2f5560;border-radius:7px;padding:6px 8px;font:14px "Segoe UI";selection-background-color:#0d4948;}
QPlainTextEdit:focus {border-color:#4bc9b0;}
QCheckBox {color:#d8f1ee;font:13px "Segoe UI";}
QPushButton {min-width:110px;min-height:34px;padding:0 18px;border:1px solid #3e6973;border-radius:8px;background:#102a31;color:#d8f1ee;font:600 13px "Segoe UI";}
QPushButton:hover {background:#17383f;border-color:#5f9aa3;}
QPushButton:pressed {background:#0d2329;}
QPushButton:focus {border-color:#69efc5;}
QPushButton[pgnRole="act"] {background:#14443d;border-color:#2f7f69;color:#69efc5;}
QPushButton[pgnRole="act"]:hover {background:#1b5a50;border-color:#69efc5;}
QPushButton[pgnRole="danger"] {background:#2a0f16;border-color:#ff6474;color:#ff8a96;}
QPushButton[pgnRole="danger"]:hover {background:#3a141d;border-color:#ff8a96;}
)QSS");}
// The questions of the chat look alike (Alex, 23 Dec 2026: polished): what is asked in larger letters, what it means
// under it in softer ones. A text without a first short line is all explanation.
inline void SocialQuestionText(QMessageBox* box){
    const auto safe=[](QString text){return text.replace('&',"&amp;").replace('<',"&lt;").replace('>',"&gt;").replace("\n","<br/>");};
    const QString plain=box->text();int cut=plain.indexOf("\n\n");
    if(cut<0&&plain.size()<=60)cut=plain.size();
    const QString head=cut>0&&cut<=90?plain.left(cut):QString{},rest=head.isEmpty()?plain:plain.mid(cut).trimmed();
    box->setTextFormat(Qt::RichText);
    box->setText((head.isEmpty()?QString{}:"<div style='font-size:16px;font-weight:600;color:#e8fffb;'>"+safe(head)+"</div>")
                 +(rest.isEmpty()?QString{}:QString("<div style='font-size:13px;color:#b9d4d2;margin-top:%1px;'>").arg(head.isEmpty()?0:8)+safe(rest)+"</div>"));
}
inline void SocialDressQuestion(QMessageBox* box){SocialQuestionText(box);box->setStyleSheet(SocialQuestionStyle());}
inline QMenu* SocialMenu(QWidget* parent){auto* menu=new QMenu(parent);menu->setStyleSheet(SocialMenuStyle());return menu;}
inline QString SocialChatContrastStyle(){return QStringLiteral(R"QSS(
QWidget[socialChrome="true"], QWidget[socialChrome="true"] QWidget,
QLabel[socialChrome="true"] {background:#041319;color:#c9eee7;font:12px "Segoe UI";}
QWidget#pgn-social-chat-surface, QWidget#pgn-social-chat-surface QWidget {background:#041319;color:#c9eee7;font:14px "Segoe UI";}
QWidget#pgn-social-chat-surface QLabel {background:transparent;}
QWidget#pgn-social-chat-surface QLabel[caption="true"] {color:#9db6b9;font:12px "Segoe UI";}
QWidget#pgn-social-chat-surface QLabel[heading="true"] {color:#e8fffb;font:600 15px "Segoe UI";}
QWidget#pgn-social-chat-surface QFrame#pgn-social-channels-pane,
QWidget#pgn-social-chat-surface QFrame#pgn-social-members-pane,
QWidget#pgn-social-chat-surface QListWidget#pgn-social-chat-channels,
QWidget#pgn-social-chat-surface QListWidget#pgn-social-chat-members {background:#09262d;color:#c9eee7;border:0;}
QWidget#pgn-social-chat-surface QListWidget::item {padding:8px;border:0;}
QWidget#pgn-social-chat-surface QListWidget::item:selected {background:#16434a;color:#ffffff;}
QWidget#pgn-social-chat-surface QListWidget::item:hover {background:#10343c;}
QWidget#pgn-social-chat-surface QPushButton {background:#09262d;color:#c9eee7;border:1px solid #547b82;border-radius:5px;padding:3px 9px;min-height:22px;font:13px "Segoe UI";}
QWidget#pgn-social-chat-surface QPushButton:hover {background:#16434a;}
QWidget#pgn-social-chat-surface QPushButton:checked {background:#16434a;color:#ffffff;}
QWidget#pgn-social-chat-surface QPushButton:focus {border:2px solid #69efc5;padding:2px 8px;}
QWidget#pgn-social-chat-surface QPushButton:disabled {background:#0b2027;color:#91aaad;border-color:#27444c;}
QWidget#pgn-social-chat-surface QLineEdit {background:#09262d;color:#c9eee7;border:1px solid #547b82;min-height:22px;padding:3px 8px;}
)QSS");}

inline QString SocialReadableStyle(){return QStringLiteral(R"QSS(
QWidget#pgn-social-workspace {font-family:"Segoe UI";font-size:14px;}
QWidget#pgn-social-workspace QLabel {font-family:"Segoe UI";}
QWidget#pgn-social-workspace QPushButton {
 font:12px "Segoe UI";background:#12343e;color:#e3f1f1;border:1px solid #426b76;
 border-radius:8px;padding:5px 12px;min-height:24px;
}
QWidget#pgn-social-workspace QPushButton:hover {background:#1c4954;border-color:#628b94;}
QWidget#pgn-social-workspace QPushButton:pressed {background:#0c2932;border-color:#8db2b8;}
QWidget#pgn-social-workspace QPushButton:focus {border:2px solid #7eafb8;padding:4px 11px;}
QWidget#pgn-social-workspace QPushButton:disabled {background:#10272f;color:#8da6ac;border-color:#2a4851;}
QWidget#pgn-social-workspace QLineEdit {font:14px "Segoe UI";border-radius:8px;min-height:24px;padding:5px 10px;}
QWidget#pgn-social-workspace QListWidget#pgn-social-chat-members {font:13px "Segoe UI";padding:4px;}
QWidget#pgn-social-workspace QListWidget#pgn-social-chat-members::item {min-height:36px;padding:0px;border-radius:8px;}
QWidget#pgn-social-workspace QListWidget#pgn-social-chat-members::item:hover {background:#153a44;}
QWidget#pgn-social-workspace QListWidget#pgn-social-chat-members::item:selected {background:#214b55;color:#eef7f6;}
QWidget#pgn-social-workspace QPushButton[bbcodeTool="true"] {background:#12343e;border:1px solid #426b76;border-radius:5px;min-height:20px;padding:3px 6px;font:12px "Segoe UI";}
QWidget#pgn-social-workspace QPushButton[bbcodeTool="true"]:hover {background:#12343e;border-color:#426b76;}
QWidget#pgn-social-workspace QPushButton[bbcodeTool="true"]:focus {background:#12343e;border:2px solid #7eafb8;padding:2px 5px;}
)QSS");}

}
