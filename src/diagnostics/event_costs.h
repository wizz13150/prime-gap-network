#pragma once

#include <QElapsedTimer>
#include <QEvent>
#include <QMetaEnum>
#include <QObject>
#include <QString>

#include <algorithm>
#include <utility>

namespace pgn::diagnostics {

// What the window's thread was doing when it did not answer. On 20 Dec 2026 a window stopped 102 times for 8 to 14 seconds
// after new blocks, and nothing in the history said on what. Each event is timed around its delivery; only the longest one
// since the last look is kept, with the name of the object that received it. Used by the window's thread alone.
class EventCosts {
public:
    EventCosts() { clock_.start(); }

    template <class Deliver>
    bool measure(QObject* receiver, int event, Deliver deliver)
    {
        // Read before the delivery: the event may delete its receiver.
        const char* kind = receiver->metaObject()->className();
        auto name = receiver->objectName();
        if (name.isEmpty() && receiver->parent()) name = receiver->parent()->objectName();
        const auto from = clock_.nsecsElapsed();
        const auto outside = std::exchange(inside_, 0);
        const bool result = deliver();
        const auto spent = clock_.nsecsElapsed() - std::max(from, looked_);
        // An event delivered within another one has its own line: the outer one keeps only its own time.
        if (const auto own = spent - inside_; own > longest_) {
            longest_ = own;
            kind_ = kind;
            name_ = std::move(name);
            event_ = event;
        }
        inside_ = outside + spent;
        return result;
    }

    // The longest event since the last look, in words: "QTimer pgn-card-reading (Timer), 9800 ms". Empty below half a second.
    QString look()
    {
        const auto ms = longest_ / 1000000;
        QString said;
        if (ms >= 500) {
            const auto* type = QMetaEnum::fromType<QEvent::Type>().valueToKey(event_);
            said = QString::fromLatin1(kind_) + (name_.isEmpty() ? QString{} : ' ' + name_) + QStringLiteral(" (%1), %2 ms")
                .arg(type ? QString::fromLatin1(type) : QString::number(event_)).arg(ms);
        }
        longest_ = inside_ = 0;
        looked_ = clock_.nsecsElapsed();
        return said;
    }

private:
    QElapsedTimer clock_;
    qint64 looked_ = 0, longest_ = 0, inside_ = 0;
    const char* kind_ = "";
    QString name_;
    int event_ = 0;
};

inline EventCosts& windowEventCosts()
{
    static EventCosts costs;
    return costs;
}

} // namespace pgn::diagnostics
