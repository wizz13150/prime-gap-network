#pragma once

#include <QAbstractButton>
#include <QCoreApplication>
#include <QEvent>
#include <QLabel>
#include <QPointer>
#include <QTabBar>
#include <QTimer>

namespace pgn::ui {

// A click never leaves a button outlined (Alex, 23 Dec 2026). The outline of the focus is for the keyboard: Tab still
// shows it. Installed once on the application, so that no button has to remember it.
class ClickFocus final : public QObject {
public:
    explicit ClickFocus(QObject* parent) : QObject(parent) {}

protected:
    bool eventFilter(QObject* object, QEvent* event) override
    {
        if (event->type() != QEvent::MouseButtonRelease) return false;
        auto* widget = qobject_cast<QWidget*>(object);
        const auto* label = qobject_cast<QLabel*>(object);
        if (!widget || !(qobject_cast<QAbstractButton*>(object) || qobject_cast<QTabBar*>(object)
                         || (label && !label->textInteractionFlags().testFlag(Qt::TextSelectableByMouse)))) return false;
        // After the click itself: a button that loses the focus while it is down forgets the click. The window can be
        // behind the one the click opened, so its own record is read rather than the application's.
        QTimer::singleShot(0, widget, [widget] { if (widget->window()->focusWidget() == widget) widget->clearFocus(); });
        return false;
    }
};

} // namespace pgn::ui
