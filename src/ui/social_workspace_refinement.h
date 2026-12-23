#pragma once
#include "ui/social_dark.h"
#include <QString>
namespace pgn::ui {
// The leaderboard toolbar: title, periods, search, refresh. Applied on the
// workspace and again on the leaderboard page, whose own rules would win
// otherwise. Composition only: no figure, permission or presence lives here.
inline QString SocialWorkspaceRefinement(){return SocialDark::qss(QStringLiteral(R"QSS(
QWidget#pgn-social-ranking-toolbar {background:@Surface;border:1px solid @Border;border-bottom:0;border-top-left-radius:12px;border-top-right-radius:12px;}
QWidget#pgn-social-ranking-toolbar QLabel {background:transparent;color:@TextMuted;border:0;font:12px "Segoe UI";}
QWidget#pgn-social-ranking-toolbar QLabel#pgn-social-ranking-title {font:600 22px "Segoe UI";color:@Text;}
QWidget#pgn-social-ranking-toolbar QWidget#pgn-social-periods,QWidget#pgn-social-ranking-toolbar QWidget#pgn-social-ranking-mode {background:@Deep;border:1px solid @Border;border-radius:9px;}
QWidget#pgn-social-ranking-toolbar QWidget#pgn-social-periods QPushButton,QWidget#pgn-social-ranking-toolbar QWidget#pgn-social-ranking-mode QPushButton {background:transparent;color:@TextMuted;border:1px solid transparent;border-radius:6px;padding:2px 18px;min-height:28px;font:600 12px "Segoe UI";}
QWidget#pgn-social-ranking-toolbar QWidget#pgn-social-periods QPushButton:hover,QWidget#pgn-social-ranking-toolbar QWidget#pgn-social-ranking-mode QPushButton:hover {background:@Raised;color:@TextSoft;}
QWidget#pgn-social-ranking-toolbar QWidget#pgn-social-periods QPushButton:checked,QWidget#pgn-social-ranking-toolbar QWidget#pgn-social-ranking-mode QPushButton:checked {background:@Selected;color:@Text;border-color:@BorderStrong;}
QWidget#pgn-social-ranking-toolbar QWidget#pgn-social-periods QPushButton:focus,QWidget#pgn-social-ranking-toolbar QWidget#pgn-social-ranking-mode QPushButton:focus {border:2px solid @AccentDim;padding:1px 17px;}
QWidget#pgn-social-ranking-toolbar QLineEdit {background:@Deep;color:@TextSoft;border:1px solid @Border;border-radius:8px;padding:7px 10px;min-height:20px;font:13px "Segoe UI";selection-background-color:@Selected;selection-color:@Text;}
QWidget#pgn-social-ranking-toolbar QLineEdit:focus {border:2px solid @AccentDim;padding:6px 9px;}
QWidget#pgn-social-ranking-toolbar QPushButton#pgn-social-refresh-3,
QWidget#pgn-social-ranking-toolbar QPushButton#pgn-social-me {background:@AccentDeep;color:@Text;border:1px solid @AccentDim;border-radius:8px;padding:0;min-height:26px;font:600 13px "Segoe UI";}
QWidget#pgn-social-ranking-toolbar QPushButton#pgn-social-refresh-3:hover,
QWidget#pgn-social-ranking-toolbar QPushButton#pgn-social-me:hover {background:@Selected;border-color:@Accent;}
QWidget#pgn-social-ranking-toolbar QPushButton#pgn-social-refresh-3:pressed,
QWidget#pgn-social-ranking-toolbar QPushButton#pgn-social-me:pressed {background:@Raised;}
QWidget#pgn-social-ranking-toolbar QPushButton#pgn-social-refresh-3:focus,
QWidget#pgn-social-ranking-toolbar QPushButton#pgn-social-me:focus {border:2px solid @Accent;padding:0;}
QWidget#pgn-social-ranking-toolbar QPushButton#pgn-social-refresh-3:disabled {background:@Base;border-color:@Border;color:@TextFaint;}
QWidget#pgn-social-reply-bar {background:@Surface;border:1px solid @Border;border-radius:6px;}
QWidget#pgn-social-reply-bar QLabel {background:transparent;color:@TextMuted;border:0;font:12px "Segoe UI";}
QWidget#pgn-social-reply-bar QPushButton {background:transparent;border:0;color:@TextMuted;min-width:0;min-height:0;padding:0;font:12px "Segoe UI";}
QWidget#pgn-social-reply-bar QPushButton:hover {color:@Text;}
QWidget#pgn-social-reply-bar QPushButton:focus {border:1px solid @Accent;padding:0;}
QWidget#pgn-social-link-bar {background:@Surface;border:1px solid @Border;border-radius:6px;}
QWidget#pgn-social-link-bar QLabel {background:transparent;color:@Text;border:0;font:12px "Segoe UI";}
QWidget#pgn-social-link-bar QPushButton {background:transparent;border:0;color:@TextMuted;min-width:0;min-height:0;padding:0 10px;font:12px "Segoe UI";}
QWidget#pgn-social-link-bar QPushButton#pgn-social-link-drop {padding:0;}
QWidget#pgn-social-link-bar QPushButton#pgn-social-link-wait {min-height:26px;max-height:26px;padding:0 12px;}
QWidget#pgn-social-link-bar QPushButton#pgn-social-link-drop:hover {color:@Text;}
)QSS"));}
}
