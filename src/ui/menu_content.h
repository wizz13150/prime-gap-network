#pragma once
#include <QEvent>
#include <QObject>
#include <QWidget>

namespace pgn::ui {
// A window shown in a menu closes by a click outside it or on its button, never by a click inside. A click that no
// control takes climbs to the menu, which closes when the mouse moved while the button was down (Alex, 26 Dec 2026).
class MenuContent final : public QObject {
public:
    static void hold(QWidget* content) { content->installEventFilter(new MenuContent(content)); }

protected:
    bool eventFilter(QObject*, QEvent* event) override
    {
        switch (event->type()) {
        case QEvent::MouseButtonPress:
        case QEvent::MouseButtonRelease:
        case QEvent::MouseButtonDblClick:
        case QEvent::MouseMove:
            event->accept();
            return true;
        default:
            return false;
        }
    }

private:
    using QObject::QObject;
};
}
