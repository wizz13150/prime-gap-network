#pragma once

#include <QElapsedTimer>
#include <QEvent>
#include <QHash>
#include <QJsonArray>
#include <QMetaEnum>
#include <QObject>
#include <QRegularExpression>
#include <QString>

#include <algorithm>
#include <utility>
#include <vector>

namespace pgn::diagnostics {

// What the window's thread was doing when it did not answer. On 20 Dec 2026 a window stopped 102 times for 8 to 14 seconds
// after new blocks, and nothing in the history said on what. Each event is timed around its delivery; only the longest one
// since the last look is kept, with the name of the object that received it. The time of all of them is added up as well,
// object by object: on 27 Dec 2026 the window of a slow computer used two thirds of a core, and nothing said on what.
// Used by the window's thread alone.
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
        const auto own = spent - inside_;
        all_.ns += own;
        ++all_.times;
        const What what{kind, event, name};
        if (auto known = work_.find(what); known != work_.end()) {
            known->ns += own;
            ++known->times;
        } else if (work_.size() < 512) {
            work_.insert(what, {own, 1});
        }
        if (own > longest_) {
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
        QString line;
        if (ms >= 500) line = said(kind_, name_, event_) + QStringLiteral(", %1 ms").arg(ms);
        longest_ = inside_ = 0;
        looked_ = clock_.nsecsElapsed();
        return line;
    }

    // What the window's thread worked on since the last call, the most costly first:
    // ["QWidget pgn-mining-canvas (Paint)", milliseconds, times]. The last line is the sum of everything, shown or not.
    QJsonArray work(int most = 8)
    {
        std::vector<std::pair<What, Spent>> all;
        for (auto it = work_.cbegin(); it != work_.cend(); ++it) all.emplace_back(it.key(), it.value());
        const auto shown = std::min(all.size(), size_t(most));
        std::partial_sort(all.begin(), all.begin() + shown, all.end(), [](const auto& a, const auto& b) { return a.second.ns > b.second.ns; });
        QJsonArray lines;
        for (size_t i = 0; i < shown; ++i) {
            const auto& [what, spent] = all[i];
            lines.append(QJsonArray{said(what.kind, what.name, what.event), spent.ns / 1000000, spent.times});
        }
        if (all_.times) lines.append(QJsonArray{QStringLiteral("everything"), all_.ns / 1000000, all_.times});
        work_.clear();
        all_ = {};
        return lines;
    }

private:
    struct What {
        const char* kind;
        int event;
        QString name;
        bool operator==(const What&) const = default;
        friend size_t qHash(const What& what, size_t seed = 0) { return qHashMulti(seed, quintptr(what.kind), what.event, what.name); }
    };
    struct Spent { qint64 ns = 0, times = 0; };

    static QString said(const char* kind, QString name, int event)
    {
        // Some objects carry the number of a computer or an address in their name: the history needs neither.
        static const QRegularExpression number(QStringLiteral("[0-9a-f]{12,}"));
        name = name.replace(number, QStringLiteral("…")).left(80);
        const auto* type = QMetaEnum::fromType<QEvent::Type>().valueToKey(event);
        return QString::fromLatin1(kind) + (name.isEmpty() ? QString{} : ' ' + name) +
               " (" + (type ? QString::fromLatin1(type) : QString::number(event)) + ')';
    }

    QHash<What, Spent> work_;
    Spent all_;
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
