#pragma once
#include "wallet/core_link_state.h"
#include <QElapsedTimer>
#include <QObject>
#include <QVariant>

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
    // What a failed reading says on the screen; its exact words stay in the tooltip.
    static QString plain(const QString& error)
    {
        return error.startsWith(QLatin1String("Core RPC")) ? QStringLiteral("The node is busy and answers late. Refresh asks again.") : error;
    }

private:
    qint64 quietSince_{-1};
    QElapsedTimer clock_;
};
} // namespace pgn::ui
