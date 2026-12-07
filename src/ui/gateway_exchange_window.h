#pragma once

// How the full nodes this Horizon talks to answered it: the wait for each
// exchange and the exchanges that were refused or cut off. Everything here is
// measured by this Horizon and its miner; nothing is announced by a node, and
// every full node is measured and shown the same way.

#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QRegularExpression>
#include <QString>
#include <QStringList>
#include <algorithm>
#include <cmath>
#include <optional>

namespace pgn::ui {

struct GatewayExchange {
    QString host;
    double seconds{};
    bool refused{};
};

// An exchange reported by the miner process: {"host", "seconds", "refused"}.
inline std::optional<GatewayExchange> gatewayExchangeFrom(const QJsonObject& packet)
{
    static const QRegularExpression name(QStringLiteral("\\A[A-Za-z0-9._:\\[\\]-]{1,255}\\z"));
    const auto host = packet.value(QStringLiteral("host")).toString();
    const auto seconds = packet.value(QStringLiteral("seconds"));
    const auto refused = packet.value(QStringLiteral("refused"));
    if (!name.match(host).hasMatch() || !seconds.isDouble() || !refused.isBool()) return std::nullopt;
    const auto value = seconds.toDouble();
    if (!std::isfinite(value) || value < 0 || value > 3600) return std::nullopt;
    return GatewayExchange{host, value, refused.toBool()};
}

class GatewayExchangeWindow {
public:
    static constexpr qint64 SpanMs = 10 * 60 * 1000;
    static constexpr qsizetype MaxExchanges = 4096;

    struct Node {
        QString host;
        int answered{};
        int refused{};
        double typicalSeconds{-1}; // Median wait of the answered exchanges.
        double slowestSeconds{-1};
        qint64 lastMs{};
    };

    bool record(const GatewayExchange& exchange, qint64 nowMs)
    {
        if (exchange.host.isEmpty() || !std::isfinite(exchange.seconds) || exchange.seconds < 0) return false;
        forget(nowMs);
        if (m_exchanges.size() >= MaxExchanges) m_exchanges.removeFirst();
        m_exchanges.append({exchange, nowMs});
        m_measured = true;
        return true;
    }

    // True once any exchange was recorded, even if it has left the window since.
    bool measured() const { return m_measured; }

    // The nodes seen in the last 10 minutes, the most used first.
    QList<Node> nodes(qint64 nowMs) const
    {
        QHash<QString, QList<double>> answers;
        QHash<QString, Node> nodes;
        for (const auto& [exchange, atMs] : m_exchanges) {
            if (atMs <= nowMs - SpanMs || atMs > nowMs) continue;
            auto& node = nodes[exchange.host];
            node.host = exchange.host;
            node.lastMs = std::max(node.lastMs, atMs);
            if (exchange.refused) {
                ++node.refused;
                continue;
            }
            ++node.answered;
            answers[exchange.host].append(exchange.seconds);
        }
        QList<Node> result;
        for (auto node : nodes) {
            auto waits = answers.value(node.host);
            if (!waits.isEmpty()) {
                std::sort(waits.begin(), waits.end());
                const auto middle = waits.size() / 2;
                node.typicalSeconds = waits.size() % 2 ? waits.at(middle) : (waits.at(middle - 1) + waits.at(middle)) / 2;
                node.slowestSeconds = waits.last();
            }
            result.append(node);
        }
        std::sort(result.begin(), result.end(), [](const Node& left, const Node& right) {
            const auto a = left.answered + left.refused, b = right.answered + right.refused;
            if (a != b) return a > b;
            if (left.lastMs != right.lastMs) return left.lastMs > right.lastMs;
            return left.host < right.host;
        });
        return result;
    }

private:
    void forget(qint64 nowMs)
    {
        while (!m_exchanges.isEmpty() && m_exchanges.first().second <= nowMs - SpanMs) m_exchanges.removeFirst();
    }

    QList<std::pair<GatewayExchange, qint64>> m_exchanges;
    bool m_measured{false};
};

struct GatewayExchangeText {
    QString label;
    QString tooltip;
    bool refusals{false};
};

inline QString gatewayExchangeSeconds(double seconds)
{
    if (seconds < 0.1) return QStringLiteral("under 0.1 s");
    if (seconds < 10) return QStringLiteral("%1 s").arg(seconds, 0, 'f', 1);
    return QStringLiteral("%1 s").arg(std::llround(seconds));
}

inline GatewayExchangeText gatewayExchangeText(const QList<GatewayExchangeWindow::Node>& nodes, bool measured)
{
    const auto explanation = QStringLiteral(
        "The wait runs from connecting to the full answer, network included.\n"
        "Refused counts exchanges turned away or cut off: service unavailable, queue full, connection lost.");
    if (nodes.isEmpty()) {
        if (!measured)
            return {QStringLiteral("Full node · Not measured yet"),
                    QStringLiteral("No exchange with a full node yet. This appears after the first one.\n") + explanation};
        return {QStringLiteral("Full node · no exchange in 10 min"),
                QStringLiteral("No exchange with a full node in the last 10 minutes.\n") + explanation};
    }
    const auto& node = nodes.first();
    const auto answer = node.answered ? QStringLiteral("answers in %1").arg(gatewayExchangeSeconds(node.typicalSeconds))
                                      : QStringLiteral("no answer");
    GatewayExchangeText text;
    text.label = QStringLiteral("Full node · %1 · %2 refused in 10 min").arg(answer).arg(node.refused);
    text.refusals = node.refused > 0;
    QStringList lines{QStringLiteral("Measured by this Horizon over the last 10 minutes:")};
    for (const auto& each : nodes) {
        const auto answers = each.answered == 1 ? QStringLiteral("1 answer") : QStringLiteral("%1 answers").arg(each.answered);
        const auto waits = each.answered
            ? QStringLiteral(", typical %1, slowest %2").arg(gatewayExchangeSeconds(each.typicalSeconds),
                                                             gatewayExchangeSeconds(each.slowestSeconds))
            : QString{};
        lines.append(QStringLiteral("%1 · %2%3 · %4 refused").arg(each.host, answers, waits).arg(each.refused));
    }
    lines.append(explanation);
    text.tooltip = lines.join(u'\n');
    return text;
}

} // namespace pgn::ui
