#pragma once
#include <QAbstractButton>
#include <QLabel>
#include <QString>

namespace pgn::ui {
// What waits for this user, in the top-right corner of a primary tab: the number itself, "999+" beyond 999 (Alex,
// 26 Dec 2026). It is never the status of tab PGN's cards: another place, another shape, another colour.
inline QString notificationText(int count) { return count > 999 ? QStringLiteral("999+") : QString::number(count); }
inline QLabel* attachNotificationBadge(QAbstractButton* button)
{
    auto* badge = new QLabel(button);
    badge->setObjectName(button->objectName() + "-notification");
    badge->setAlignment(Qt::AlignCenter);
    badge->setFixedHeight(14);
    badge->setStyleSheet("background:#ff6b6b;color:#1b0305;border:none;border-radius:7px;padding:0px;font:700 9px 'Segoe UI';");
    badge->setAttribute(Qt::WA_TransparentForMouseEvents);
    badge->hide();
    return badge;
}
inline void placeNotification(const QAbstractButton* button, QLabel* badge) { badge->move(button->width() - badge->width() - 5, 4); }
// Shown when something is new for this user; the button's own tooltip says the same in words.
inline void showNotification(QAbstractButton* button, QLabel* badge, int count, const QString& baseTip, const QString& what)
{
    badge->setText(count > 0 ? notificationText(count) : QString{});
    badge->ensurePolished();
    badge->setFixedWidth(qMax(14, badge->fontMetrics().horizontalAdvance(badge->text()) + 9));
    placeNotification(button, badge);
    badge->setVisible(count > 0);
    badge->raise();
    button->setToolTip(count > 0 ? QString("%1\n%2 new %3").arg(baseTip, notificationText(count), what) : baseTip);
    button->setProperty("pgn_notification_count", count);
}
} // namespace pgn::ui
