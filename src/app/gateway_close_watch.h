#pragma once

#include <QEvent>
#include <QObject>
#include <QTimer>
#include <QVariant>
#include <QWidget>
#include <functional>
#include <utility>

namespace pgn::app {

// Tells a gateway of this computer when Horizon really leaves. The gateway used to learn it from its own clock, up to
// 2.5 s late, or only when the window was destroyed: Horizon then waited for it before it could end.
// "Leaving" is two things together: the window is closing (pgn_closing), and nothing that mines or audits here is still
// running. A ticket in hand still sends its report through the gateway: it is never left without one.
class GatewayCloseWatch final : public QObject {
public:
    static constexpr int AgainMs = 100;

    // `leave`: stop now. `stay`: the close was given up (a miner that did not end), the gateway is needed again.
    GatewayCloseWatch(QWidget* window, std::function<void()> leave, std::function<void()> stay = {})
        : window_(window), leave_(std::move(leave)), stay_(std::move(stay))
    {
        again_.setSingleShot(true);
        connect(&again_, &QTimer::timeout, this, [this] {
            if (!closing()) return;
            if (used()) again_.start(AgainMs);
            else if (leave_) leave_();
        });
        window_->installEventFilter(this);
    }

    // Who still needs the gateway while the window closes. Without it, nobody does.
    std::function<bool()> stillUsed;

    bool closing() const { return window_->property("pgn_closing").toBool(); }
    bool used() const { return stillUsed && stillUsed(); }
    bool leaving() const { return closing() && !used(); }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (watched == window_ && event->type() == QEvent::DynamicPropertyChange &&
            static_cast<QDynamicPropertyChangeEvent*>(event)->propertyName() == "pgn_closing") {
            // Not inside the event: whoever set the property goes on with the close right after.
            if (closing()) again_.start(0);
            else {
                again_.stop();
                if (stay_) stay_();
            }
        }
        return false;
    }

private:
    QWidget* window_;
    std::function<void()> leave_, stay_;
    QTimer again_;
};

} // namespace pgn::app
