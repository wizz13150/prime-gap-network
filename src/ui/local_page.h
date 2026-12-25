#pragma once

#include <QJsonObject>
#include <QWidget>
#include <functional>

namespace pgn::ui {

// A page of the application drawn by the web component of the system. A view holds the page it is given and knows nothing
// of the component: its tests stand in front of a page of their own.
class LocalPage : public QWidget {
public:
    using QWidget::QWidget;
    virtual void start() = 0;
    virtual void present(const QJsonObject& packet) = 0;
    std::function<void()> onReady;
    std::function<void(const QString&)> onError;
    std::function<void(const QJsonObject&)> onCommand;
};

LocalPage* webPage(const QString& file); // a page of assets/audit3d

} // namespace pgn::ui
