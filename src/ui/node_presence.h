#pragma once
#include "wallet/core_link_state.h"
#include <QElapsedTimer>
#include <QObject>
#include <QPointer>
#include <QTimer>
#include <QVariant>
#include <QWidget>
#include <functional>
#include <memory>
#include <utility>

namespace pgn::ui {
// What a view may say of this computer's node while it has nothing to show. An animation tells that something is coming:
// a node that gave no sign of life for two minutes gets a plain sentence instead, and the reads go on behind it.
class NodePresence {
public:
    enum class Is { Answering, Starting, Silent, Absent };
    static constexpr qint64 PatienceMs = 120000;

    Is observe(pgn::wallet::CoreLinkState link, bool answeredBefore, qint64 nowMs)
    {
        using Link = pgn::wallet::CoreLinkState;
        if (link == Link::Ready || link == Link::WarmingUp || link == Link::Stopped || link == Link::Rejected) quietSince_ = -1;
        if (link == Link::Ready) return Is::Answering;
        if (link == Link::WarmingUp) return Is::Starting;  // it answers that it loads its blocks
        if (link == Link::Stopped || link == Link::Rejected) return Is::Absent;
        if (quietSince_ < 0) quietSince_ = nowMs;
        if (answeredBefore && link == Link::RpcUnavailable) return Is::Silent;
        return nowMs - quietSince_ < PatienceMs ? Is::Starting : Is::Silent;
    }
    // The wallet view keeps the state of the link; without it the node is still to come.
    Is observe(const QObject* wallet)
    {
        if (!clock_.isValid()) clock_.start();
        return observe(wallet ? pgn::wallet::coreLinkState(wallet->property("pgn_core_link_state").toString()) : pgn::wallet::CoreLinkState::Starting,
                       wallet && wallet->property("pgn_core_first_ready").toBool(), clock_.elapsed());
    }
    // Empty while the node answers or starts.
    static QString trouble(Is state, const QString& why)
    {
        if (state == Is::Silent) return QStringLiteral("The node does not answer, trying again");
        if (state != Is::Absent) return {};
        return why.isEmpty() ? QStringLiteral("The node is not running") : QString::fromUtf8("The node is not running \u00b7 ") + why.left(120);
    }
    // The height reached while this computer's node still reads the chain, -1 once it has it whole. The footer keeps it:
    // one node, one truth for every screen.
    static inline qint64 reading = -1;
    // What a failed reading says on the screen; its exact words stay in the tooltip. What a view wrote before them is kept.
    static QString plain(const QString& error)
    {
        const auto at = error.indexOf(QLatin1String("Core RPC"));
        if (at < 0) return error;
        return error.left(at) + (reading >= 0 ? QStringLiteral("Your node is still reading the chain \u00b7 block %1").arg(reading)
                                              : QStringLiteral("The node is busy and answers late. Refresh asks again."));
    }
    // Not a fault to show in orange: the node is still reading the chain, or Horizon itself ended the reading (code 5).
    static bool expected(const QString& error)
    {
        return error.contains(QLatin1String("Core RPC")) && (reading >= 0 || error.contains(QLatin1String("Core RPC read failed (5)")));
    }

private:
    qint64 quietSince_{-1};
    QElapsedTimer clock_;
};
// A node launched again is not back yet. "back" is called once: with nothing when the node answers, with the reason as
// soon as it is refused or stopped, or after limitMs without a sign of life. A node that starts or loads its blocks gives
// one, but never holds the button for ever: after longestMs it comes back in any case, and says for how long the node has
// been starting; that is not a failure. "says" receives the words of the button, at each change.
inline void giveBackWhenNodeAnswers(QObject* owner, const QWidget* node, std::function<void(const QString& why, bool failed)> back,
                                    std::function<void(const QString& words)> says = {}, int limitMs = 180000, int everyMs = 500,
                                    int longestMs = 600000)
{
    struct Wait {
        QElapsedTimer quiet, whole;  // whole: never started again
        QString said;
        bool stopped = false;
    };
    auto* watch = new QTimer(owner);
    auto wait = std::make_shared<Wait>();
    wait->quiet.start();
    wait->whole.start();
    const auto look = [=, node = QPointer<const QWidget>(node), back = std::move(back), says = std::move(says)] {
        using Link = pgn::wallet::CoreLinkState;
        const auto end = [&](const QString& why, bool failed = true) {
            watch->stop();
            watch->deleteLater();
            back(why, failed && !why.isEmpty());
        };
        const auto say = [&](const QString& words) {
            if (says && wait->said != words) says(wait->said = words);
        };
        if (!node) return end({});
        const auto link = pgn::wallet::coreLinkState(node->property("pgn_core_link_state").toString());
        const auto detail = node->property("pgn_core_link_detail").toString();
        if (link == Link::Ready) return end({});
        if (link == Link::Rejected) return end(detail.isEmpty() ? QStringLiteral("The node was refused.") : detail);
        if (link == Link::Stopped) {
            // Horizon may start it again by itself in the same instant: told at the second look.
            if (std::exchange(wait->stopped, true)) return end(detail.isEmpty() ? QStringLiteral("The node stopped.") : detail);
            return;
        }
        wait->stopped = false;
        if (link == Link::Starting || link == Link::WarmingUp) {
            wait->quiet.restart();
            if (const auto passed = wait->whole.elapsed(); passed >= longestMs)
                return end(QStringLiteral("The node has been starting for %1 minutes and goes on by itself. Restart it only if nothing moves.").arg(qMax<qint64>(1, passed / 60000)), false);
            return say(QStringLiteral("Node still starting\u2026"));
        }
        if (wait->quiet.elapsed() >= limitMs) return end(QStringLiteral("The node has not answered for %1 minutes. You can restart it again.").arg(qMax(1, limitMs / 60000)));
        say(QStringLiteral("Waiting for the node\u2026"));
    };
    QObject::connect(watch, &QTimer::timeout, watch, look);
    watch->start(everyMs);
}
} // namespace pgn::ui
