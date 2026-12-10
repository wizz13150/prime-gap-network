#pragma once
#include <QAbstractButton>
#include <QLabel>
#include <QString>

namespace pgn::ui {
// A notification is a small dot in the top-right corner of a primary tab (Alex, 10 Dec 2026: "un point sur un coin
// plutôt qu'au centre"). It is never the status dot of tab 01's workers, drawn centred on the right edge: another
// place, another shape (ringed), another colour.
inline QLabel* attachNotificationDot(QAbstractButton* button)
{
    auto* dot = new QLabel(button);
    dot->setObjectName(button->objectName() + "-notification");
    dot->setFixedSize(10, 10);
    dot->setStyleSheet("background:#ff6b6b;border:2px solid #01070b;border-radius:5px;");
    dot->setAttribute(Qt::WA_TransparentForMouseEvents);
    dot->hide();
    return dot;
}
// Shown when something is new for this user; the button's own tooltip says how much.
inline void showNotification(QAbstractButton* button, QLabel* dot, int count, const QString& baseTip, const QString& what)
{
    dot->move(button->width() - dot->width() - 3, 3);
    dot->setVisible(count > 0);
    dot->raise();
    button->setToolTip(count > 0 ? QString("%1\n%2 new %3").arg(baseTip).arg(count > 99 ? QString("99+") : QString::number(count)).arg(what)
                                 : baseTip);
    button->setProperty("pgn_notification_count", count);
}
} // namespace pgn::ui
