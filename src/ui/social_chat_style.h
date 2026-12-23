#pragma once
#include "ui/social_dark.h"
#include <QString>
namespace pgn::ui {
// The conversation: channel rail, message list, composer, member rail.
// Every colour is a SocialDark palette entry (@Name).
inline QString SocialConversationStyle(){return SocialDark::qss(QStringLiteral(R"QSS(
QWidget#pgn-social-chat-surface, QWidget#pgn-social-chat-surface QWidget#pgn-social-conversation {background:@Base;}
QWidget#pgn-social-chat-surface QLabel#pgn-social-global-channel {font:600 17px "Segoe UI";color:@Text;}
QWidget#pgn-social-chat-surface QFrame#pgn-social-channels-pane,
QWidget#pgn-social-chat-surface QFrame#pgn-social-members-pane,
QWidget#pgn-social-chat-surface QListWidget#pgn-social-chat-channels,
QWidget#pgn-social-chat-surface QListWidget#pgn-social-chat-members {background:@Deep;color:@TextSoft;border:0;}
QWidget#pgn-social-chat-surface QPushButton#pgn-social-toggle-members,
QWidget#pgn-social-chat-surface QPushButton#pgn-social-refresh-0 {background:@Surface;color:@TextSoft;border:1px solid @Border;border-radius:8px;padding:4px 12px;min-height:28px;font:600 13px "Segoe UI";}
QWidget#pgn-social-chat-surface QPushButton#pgn-social-toggle-members:hover,
QWidget#pgn-social-chat-surface QPushButton#pgn-social-refresh-0:hover {background:@Raised;border-color:@BorderStrong;}
QWidget#pgn-social-chat-surface QPushButton#pgn-social-toggle-members:checked {background:@Selected;border-color:@BorderStrong;color:@Text;}
QWidget#pgn-social-chat-surface QPushButton#pgn-social-toggle-members:focus,
QWidget#pgn-social-chat-surface QPushButton#pgn-social-refresh-0:focus {border:2px solid @AccentDim;padding:3px 11px;}
QWidget#pgn-social-chat-surface QLineEdit#pgn-social-search-0 {background:@Deep;color:@TextSoft;border:1px solid @Border;border-radius:8px;selection-background-color:@Selected;selection-color:@Text;}
QWidget#pgn-social-chat-surface QLineEdit#pgn-social-search-0:focus {border:1px solid @AccentDim;}
QWidget#pgn-social-chat-surface QListWidget#pgn-social-list-0 {background:@Base;color:@TextSoft;border:0;border-radius:0;padding:0;outline:0;font:14px "Segoe UI";}
QWidget#pgn-social-chat-surface QWidget#pgn-social-empty-pane-0 {background:@Base;border:0;}
QWidget#pgn-social-chat-surface QLabel#pgn-social-empty-0 {background:transparent;color:@TextMuted;border:0;font:14px "Segoe UI";}
QWidget#pgn-social-chat-surface QLabel#pgn-social-loaded-0 {color:@TextFaint;font:11px "Segoe UI";}
QWidget#pgn-social-chat-surface QScrollBar:vertical {background:@Base;width:10px;margin:0;}
QWidget#pgn-social-chat-surface QScrollBar::handle:vertical {background:@Border;min-height:28px;border-radius:5px;}
QWidget#pgn-social-chat-surface QScrollBar::handle:vertical:hover {background:@BorderStrong;}
QWidget#pgn-social-chat-surface QScrollBar::add-line:vertical, QWidget#pgn-social-chat-surface QScrollBar::sub-line:vertical {height:0;}
QWidget#pgn-social-chat-surface QPushButton#pgn-social-new-messages {background:@AccentDeep;color:@Text;border:1px solid @AccentDim;border-radius:13px;padding:3px 14px;min-height:20px;font:600 12px "Segoe UI";}
QWidget#pgn-social-chat-surface QPushButton#pgn-social-new-messages:hover {background:@Selected;}
QWidget#pgn-social-chat-surface QPushButton#pgn-social-more-0, QWidget#pgn-social-chat-surface QPushButton#pgn-social-newer-0 {background:transparent;color:@TextMuted;border:1px solid @Border;border-radius:8px;font:12px "Segoe UI";}
QWidget#pgn-social-chat-surface QPushButton#pgn-social-more-0:hover, QWidget#pgn-social-chat-surface QPushButton#pgn-social-newer-0:hover {background:@Surface;color:@TextSoft;}
QWidget#pgn-social-chat-surface QPushButton#pgn-social-more-0:disabled, QWidget#pgn-social-chat-surface QPushButton#pgn-social-newer-0:disabled {color:@TextFaint;border-color:@Base;background:transparent;}

QWidget#pgn-social-chat-surface QWidget#pgn-social-composer-0 {background:@Surface;border:1px solid @Border;border-radius:12px;}
QWidget#pgn-social-composer-0 QWidget {background:transparent;}
QWidget#pgn-social-chat-surface QWidget#pgn-social-composer-0 QPlainTextEdit#pgn-social-draft-body-0,
QWidget#pgn-social-chat-surface QWidget#pgn-social-composer-0 QTextBrowser#pgn-social-chat-preview {background:transparent;color:@Text;border:1px solid transparent;border-radius:8px;padding:6px;min-height:0;font:15px "Segoe UI";selection-background-color:@Selected;selection-color:@Text;}
QWidget#pgn-social-chat-surface QWidget#pgn-social-composer-0 QPlainTextEdit#pgn-social-draft-body-0:focus {border:1px solid transparent;padding:6px;}
QWidget#pgn-social-chat-surface QWidget#pgn-social-composer-0 QPlainTextEdit#pgn-social-draft-body-0:disabled {background:transparent;color:@TextFaint;border-color:transparent;}
QWidget#pgn-social-composer-0 QPushButton[composeTool="true"] {background:transparent;color:@TextMuted;border:1px solid transparent;border-radius:7px;padding:0;min-height:28px;font:12px "Segoe UI";}
QWidget#pgn-social-composer-0 QPushButton[composeTool="true"]:hover {background:@Raised;border-color:@Border;}
QWidget#pgn-social-composer-0 QPushButton[composeTool="true"]:checked {background:@Selected;border-color:@BorderStrong;}
QWidget#pgn-social-composer-0 QPushButton[composeTool="true"]:pressed {background:@Selected;}
QWidget#pgn-social-composer-0 QPushButton[composeTool="true"]:focus {border:2px solid @AccentDim;padding:0;}
QWidget#pgn-social-composer-0 QPushButton#pgn-social-save-0,
QWidget#pgn-social-composer-0 QPushButton#pgn-social-clear-0 {background:transparent;color:@TextMuted;border:1px solid transparent;border-radius:7px;padding:3px 8px;min-height:24px;min-width:0;font:12px "Segoe UI";}
QWidget#pgn-social-composer-0 QPushButton#pgn-social-save-0:hover,
QWidget#pgn-social-composer-0 QPushButton#pgn-social-clear-0:hover {background:@Raised;border-color:@Border;color:@TextSoft;}
QWidget#pgn-social-composer-0 QPushButton#pgn-social-save-0:focus,
QWidget#pgn-social-composer-0 QPushButton#pgn-social-clear-0:focus {border:2px solid @AccentDim;padding:2px 7px;}
QWidget#pgn-social-composer-0 QPushButton#pgn-social-save-0:disabled,
QWidget#pgn-social-composer-0 QPushButton#pgn-social-clear-0:disabled {background:transparent;color:@TextFaint;border-color:transparent;}
QWidget#pgn-social-composer-0 QLabel {background:transparent;color:@TextMuted;border:0;font:11px "Segoe UI";padding:0;}
QWidget#pgn-social-composer-0 QLabel#pgn-social-send-reason-0 {color:@TextMuted;font:12px "Segoe UI";}
QWidget#pgn-social-composer-0 QPushButton#pgn-social-send-0 {background:@AccentDeep;color:@Text;border:1px solid @AccentDim;border-radius:9px;min-width:88px;min-height:30px;padding:4px 12px;font:600 14px "Segoe UI";}
QWidget#pgn-social-composer-0 QPushButton#pgn-social-send-0:hover {background:@Selected;border-color:@Accent;}
QWidget#pgn-social-composer-0 QPushButton#pgn-social-send-0:pressed {background:@Raised;}
QWidget#pgn-social-composer-0 QPushButton#pgn-social-send-0:focus {border:2px solid @Accent;padding:3px 11px;}
QWidget#pgn-social-composer-0 QPushButton#pgn-social-send-0:disabled {background:@Base;border-color:@Border;color:@TextFaint;}

QWidget#pgn-social-chat-surface QListWidget#pgn-social-chat-channels {padding:2px;outline:0;}
QWidget#pgn-social-chat-surface QListWidget#pgn-social-chat-channels::item {padding:7px 9px;margin:2px 0;border-radius:7px;color:@TextMuted;}
QWidget#pgn-social-chat-surface QListWidget#pgn-social-chat-channels::item:selected {background:@Selected;color:@Text;}
QWidget#pgn-social-chat-surface QListWidget#pgn-social-chat-channels::item:hover {background:@Surface;color:@TextSoft;}
QWidget#pgn-social-chat-surface QListWidget#pgn-social-chat-members::item {padding:0;border:0;min-height:0;}
)QSS"));}
// The leaderboard page and its table: the same dark ground as the chat.
inline QString SocialLeaderboardPageStyle(){return SocialDark::qss(QStringLiteral(R"QSS(
QWidget#pgn-social-leaderboard-surface {background:@Base;}
QWidget#pgn-social-ranking-content {background:transparent;}
QLabel#pgn-social-loaded-3 {font:12px "Segoe UI";color:@TextFaint;}
QLabel#pgn-social-miner-interval {font:12px "Segoe UI";color:@TextMuted;}
QPushButton#pgn-social-more-3 {background:@Surface;color:@TextSoft;border:1px solid @Border;border-radius:8px;padding:4px 14px;font:12px "Segoe UI";}
QPushButton#pgn-social-more-3:hover {background:@Raised;border-color:@BorderStrong;}
QPushButton#pgn-social-more-3:disabled {background:transparent;color:@TextFaint;border-color:@Base;}
)QSS"));}
inline QString SocialLeaderboardTableStyle(){return SocialDark::qss(QStringLiteral(R"QSS(
QTableWidget#pgn-social-miners, QTableWidget#pgn-social-record-ranges {background:@Base;color:@TextSoft;border:0;border-radius:12px;padding:0;outline:0;font:14px "Segoe UI";}
QTableWidget#pgn-social-miners::item, QTableWidget#pgn-social-record-ranges::item {padding:0;border:0;}
QTableWidget#pgn-social-miners QWidget, QTableWidget#pgn-social-record-ranges QWidget {background:@Base;}
QHeaderView {background:@Surface;border:0;padding:0;}
QScrollBar:vertical {background:@Base;width:10px;margin:0;}
QScrollBar::handle:vertical {background:@Border;min-height:28px;border-radius:5px;}
QScrollBar::handle:vertical:hover {background:@BorderStrong;}
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical {height:0;}
)QSS"));}
}
