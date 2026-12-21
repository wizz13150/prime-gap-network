#pragma once

// The network index (Beta 136): the word for the whole network beside the mode switch, and its four cards.
// Horizon computes nothing here: every number and the word come from the full node's /v1/network-index
// (src/engine/gold/network_index.py), so the full node and every Horizon reading it say the same thing.
// The places are the protocol's own (12 Light Miner places, 24 inbound Work places per full node), never a guessed
// request rate; only full nodes proven in the chain over 24 hours are added up.

#include <QDialog>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QPushButton>
#include <QStringList>
#include <QVBoxLayout>
#include <QtGlobal>
#include <cmath>
#include <functional>

namespace pgn::ui {

// The colours of the first coordination label (29 Nov 2026): calm, attention, overload, not measured.
inline QString networkIndexColor(const QString& state)
{
    if (state == QStringLiteral("fluid")) return QStringLiteral("#8bd7ce");
    if (state == QStringLiteral("busy")) return QStringLiteral("#e8bf72");
    if (state == QStringLiteral("saturated")) return QStringLiteral("#ff9d77");
    return QStringLiteral("#81aeb7");
}

inline QString networkIndexStateName(const QString& state)
{
    if (state == QStringLiteral("fluid")) return QStringLiteral("Fluid");
    if (state == QStringLiteral("busy")) return QStringLiteral("Busy");
    if (state == QStringLiteral("saturated")) return QStringLiteral("Saturated");
    return QStringLiteral("Unknown");
}

inline QString networkIndexSentence(const QJsonObject& index)
{
    const auto state = index.value("state").toString();
    const auto reason = index.value("reason").toString();
    if (index.value("unsupported").toBool())
        return QStringLiteral("This full node does not publish the network index yet (older version).");
    if (state == QStringLiteral("fluid"))
        return QStringLiteral("The network has room: a new Light Miner finds a place without waiting.");
    if (state == QStringLiteral("busy")) {
        if (reason == QStringLiteral("audit_waiting_30_min"))
            return QStringLiteral("An audit has waited 30 minutes or more: the network is busy.");
        return QStringLiteral("70 % or more of the places are taken. More full nodes help Light Miners.");
    }
    if (state == QStringLiteral("saturated")) {
        if (reason == QStringLiteral("most_nodes_refusing"))
            return QStringLiteral("Most full nodes refuse for lack of room. More full nodes help Light Miners.");
        return QStringLiteral("90 % or more of the places are taken. More full nodes help Light Miners.");
    }
    if (index.isEmpty()) return QStringLiteral("No full node has answered yet.");
    if (reason == QStringLiteral("stale")) return QStringLiteral("The last index is too old to be shown as the current one.");
    if (reason == QStringLiteral("no_places_announced"))
        return QStringLiteral("The proven full nodes announce no places yet: nothing to add up.");
    if (reason == QStringLiteral("starting"))
        return QStringLiteral("The full node has just started: it adds up the announcements within a minute.");
    return QStringLiteral("Fewer than 2 full nodes proven in the chain have announced their load: nothing honest to add up yet.");
}

inline QString networkIndexPercent(const QJsonValue& value)
{
    if (!value.isDouble() || !std::isfinite(value.toDouble())) return QStringLiteral("—");
    return QStringLiteral("%1 %").arg(std::lround(100 * value.toDouble()));
}

inline QString networkIndexAge(qint64 seconds)
{
    if (seconds < 60) return QStringLiteral("%1 s").arg(qMax<qint64>(0, seconds));
    return QStringLiteral("%1 min").arg(seconds / 60);
}

// The index as shown: an index read more than 5 minutes ago is no index (the full node's own rule for announcements).
inline QJsonObject networkIndexShown(QJsonObject index, qint64 receivedAgeMs)
{
    if (!index.isEmpty() && !index.value("unsupported").toBool() && receivedAgeMs > 5 * 60 * 1000) {
        index.insert("measured_state", index.value("state"));
        index.insert("state", QStringLiteral("unknown"));
        index.insert("reason", QStringLiteral("stale"));
    }
    return index;
}

struct NetworkIndexWord {
    QString label;
    QString tooltip;
    QString color;
};

inline NetworkIndexWord networkIndexWord(const QJsonObject& index)
{
    const auto state = index.value("state").toString();
    const auto coverage = index.value("coverage").toObject();
    NetworkIndexWord word;
    word.label = QStringLiteral("Network · %1").arg(networkIndexStateName(state));
    word.color = networkIndexColor(state);
    QStringList lines{networkIndexSentence(index)};
    if (coverage.contains("proven"))
        lines.append(QStringLiteral("From %1 proven full nodes of %2 known.")
                         .arg(coverage.value("proven").toInt()).arg(coverage.value("known").toInt()));
    lines.append(QStringLiteral("Click for capacity, load, congestion and availability."));
    word.tooltip = lines.join(u'\n');
    return word;
}

struct NetworkIndexCard {
    QString name;      // object name suffix
    QString title;
    QString value;
    QString valueColor;
    QStringList lines;
    QString accessibleName() const { return QStringLiteral("%1: %2. %3").arg(title, value, lines.join(QStringLiteral(". "))); }
};

inline QList<NetworkIndexCard> networkIndexCards(const QJsonObject& index)
{
    const auto state = index.value("state").toString();
    const auto coverage = index.value("coverage").toObject();
    const auto capacity = index.value("capacity").toObject();
    const auto load = index.value("load").toObject();
    const auto congestion = index.value("congestion").toObject();
    const auto availability = index.value("availability").toObject();
    const auto refused = congestion.value("refused_10_min").toObject();
    const auto proven = coverage.value("proven").toInt();
    const auto number = [](const QJsonObject& object, const char* key) { return object.value(key).toInteger(); };
    const auto known = !index.isEmpty() && !index.value("unsupported").toBool();
    const QString none = QStringLiteral("—");

    NetworkIndexCard capacityCard{"capacity", QStringLiteral("Capacity"),
        known ? QStringLiteral("%1 full node%2").arg(proven).arg(proven == 1 ? "" : "s") : none,
        QStringLiteral("#d8f3ee"), {}};
    NetworkIndexCard loadCard{"load", QStringLiteral("Load"), known ? networkIndexPercent(load.value("ratio")) : none,
        QStringLiteral("#d8f3ee"), {}};
    NetworkIndexCard congestionCard{"congestion", QStringLiteral("Congestion"), networkIndexStateName(state),
        networkIndexColor(state), {}};
    NetworkIndexCard availabilityCard{"availability", QStringLiteral("Availability"),
        known ? QStringLiteral("%1 / %2 nodes").arg(availability.value("answering").toInt()).arg(coverage.value("known").toInt())
              : none,
        QStringLiteral("#d8f3ee"), {}};
    if (!known) {
        const auto why = networkIndexSentence(index);
        for (auto* card : {&capacityCard, &loadCard, &availabilityCard}) card->lines = {QStringLiteral("Not measured")};
        congestionCard.lines = {why};
        return {capacityCard, loadCard, congestionCard, availabilityCard};
    }
    capacityCard.lines = {
        QStringLiteral("proven in the chain over 24 h"),
        QStringLiteral("%1 inbound Work places").arg(number(capacity, "work_places")),
        QStringLiteral("of which %1 for Light Miners").arg(number(capacity, "light_places")),
        QStringLiteral("served by them: %1 exchanges / min").arg(number(capacity, "served_last_minute")),
        QStringLiteral("last hour: %1 / min on average").arg(number(capacity, "served_per_minute_last_hour")),
        QStringLiteral("their busiest minutes in 24 h, added: %1").arg(number(capacity, "peak_minute_24h")),
    };
    if (coverage.value("declared").toInt() > 0)
        capacityCard.lines.append(QStringLiteral("+ %1 declared only, not counted").arg(coverage.value("declared").toInt()));
    loadCard.lines = {
        QStringLiteral("places taken, the fuller kind"),
        QStringLiteral("Light Miner places %1 / %2").arg(number(capacity, "light_used")).arg(number(capacity, "light_places")),
        QStringLiteral("all Work places %1 / %2 (Light included)").arg(number(capacity, "work_used")).arg(number(capacity, "work_places")),
        QStringLiteral("median per node %1").arg(networkIndexPercent(load.value("median_node_ratio"))),
        number(capacity, "light_used") == 1
            ? QStringLiteral("≈ 1 Light Miner · spare unknown")
            : QStringLiteral("≈ %1 Light Miners · 2 places assumed").arg(number(capacity, "light_miners_estimate")),
    };
    const auto saturatedNodes = number(congestion, "saturated_nodes");
    congestionCard.lines = {
        saturatedNodes ? QStringLiteral("%1 node%2 refusing for lack of room").arg(saturatedNodes).arg(saturatedNodes == 1 ? "" : "s")
                       : QStringLiteral("no node refusing for lack of room"),
        QStringLiteral("lack of room refusals in 10 min: %1").arg(number(refused, "saturation")),
        QStringLiteral("temporary refusals: %1 (not congestion)").arg(number(refused, "temporary")),
    };
    const auto audit = congestion.value("oldest_audit_seconds");
    congestionCard.lines.append(audit.isDouble() ? QStringLiteral("oldest audit waiting: %1").arg(networkIndexAge(audit.toInteger()))
                                                 : QStringLiteral("oldest audit waiting: —"));
    const auto newest = availability.value("newest_seconds");
    const auto oldest = availability.value("oldest_seconds");
    availabilityCard.lines = {
        QStringLiteral("announced in the last 5 min"),
        newest.isDouble() ? QStringLiteral("newest announcement %1 ago").arg(networkIndexAge(newest.toInteger()))
                          : QStringLiteral("no announcement"),
        oldest.isDouble() ? QStringLiteral("oldest announcement %1 ago").arg(networkIndexAge(oldest.toInteger()))
                          : QString{},
        index.value("proof_source").toString() == QStringLiteral("chain_24h") ? QStringLiteral("proof read from the chain")
                                                                   : QStringLiteral("chain proof unavailable: own node only"),
    };
    availabilityCard.lines.removeAll(QString{});
    return {capacityCard, loadCard, congestionCard, availabilityCard};
}

// The four cards, in the frame tab 02 uses for its coverage line (pgn-scientific-coverage): same colours, same font.
class NetworkIndexDialog final : public QDialog {
public:
    explicit NetworkIndexDialog(QWidget* parent) : QDialog(parent)
    {
        setObjectName("pgn-network-index-details");
        setWindowTitle(QStringLiteral("Network index"));
        setStyleSheet(QStringLiteral(
            "QDialog#pgn-network-index-details{background:#061b22;}"
            "QFrame[pgnIndexCard=\"true\"]{background:#0b252c;border:1px solid #27525b;border-radius:6px;}"
            "QLabel{background:transparent;border:0;}"
            "QLabel[pgnRole=\"title\"]{font:600 11px 'Segoe UI';color:#a9c6ca;letter-spacing:1px;}"
            "QLabel[pgnRole=\"line\"]{font:12px 'Segoe UI';color:#cfe3e6;}"
            "QLabel#pgn-network-index-footer{font:11px 'Segoe UI';color:#7fa9ad;}"
            "QLabel#pgn-network-index-sentence{font:13px 'Segoe UI';color:#d8f3ee;}"));
        auto* box = new QVBoxLayout(this);
        box->setContentsMargins(18, 14, 18, 14);
        box->setSpacing(10);
        sentence_ = new QLabel(this);
        sentence_->setObjectName("pgn-network-index-sentence");
        sentence_->setWordWrap(true);
        box->addWidget(sentence_);
        auto* row = new QHBoxLayout;
        row->setSpacing(10);
        for (int index = 0; index < 4; ++index) {
            auto* card = new QFrame(this);
            card->setProperty("pgnIndexCard", true);
            card->setMinimumWidth(210);
            auto* inner = new QVBoxLayout(card);
            inner->setContentsMargins(12, 10, 12, 10);
            inner->setSpacing(3);
            auto* title = new QLabel(card);
            title->setProperty("pgnRole", "title");
            auto* value = new QLabel(card);
            value->setObjectName(QStringLiteral("pgn-network-index-value-%1").arg(index));
            auto* lines = new QLabel(card);
            lines->setProperty("pgnRole", "line");
            lines->setWordWrap(true);
            lines->setAlignment(Qt::AlignTop | Qt::AlignLeft);
            inner->addWidget(title);
            inner->addWidget(value);
            inner->addWidget(lines, 1);
            row->addWidget(card, 1);
            cards_.append({card, title, value, lines});
        }
        box->addLayout(row, 1);
        footer_ = new QLabel(this);
        footer_->setObjectName("pgn-network-index-footer");
        footer_->setWordWrap(true);
        box->addWidget(footer_);
        auto* close = new QPushButton(QStringLiteral("Close"), this);
        close->setObjectName("pgn-network-index-close");
        close->setStyleSheet(QStringLiteral(
            "QPushButton{min-height:0;min-width:0;background:transparent;color:#a9d8d2;border:1px solid #23525a;"
            "border-radius:5px;padding:3px 10px;font:12px 'Segoe UI';}"
            "QPushButton:hover,QPushButton:focus{background:#0e2228;border-color:#397781;color:#c9eee7;}"));
        connect(close, &QPushButton::clicked, this, &QDialog::close);
        auto* bottom = new QHBoxLayout;
        bottom->addStretch(1);
        bottom->addWidget(close);
        box->addLayout(bottom);
        resize(980, 330);
    }

    void present(const QJsonObject& index, qint64 receivedAgeMs)
    {
        const auto shown = networkIndexShown(index, receivedAgeMs);
        const auto state = shown.value("state").toString();
        const auto cards = networkIndexCards(shown);
        for (qsizetype i = 0; i < cards.size() && i < cards_.size(); ++i) {
            const auto& card = cards.at(i);
            auto& widgets = cards_[i];
            widgets.frame->setObjectName(QStringLiteral("pgn-network-index-%1").arg(card.name));
            widgets.frame->setStyleSheet(QStringLiteral("QFrame#pgn-network-index-%1{border-left:3px solid %2;}")
                                             .arg(card.name, i == 2 ? card.valueColor : QStringLiteral("#63dfb3")));
            widgets.title->setText(card.title.toUpper());
            widgets.value->setText(card.value);
            widgets.value->setStyleSheet(QStringLiteral("QLabel{font:600 20px 'Segoe UI';color:%1;}").arg(card.valueColor));
            widgets.lines->setText(card.lines.join(u'\n'));
            widgets.frame->setAccessibleName(card.accessibleName());
        }
        sentence_->setText(networkIndexSentence(shown));
        QStringList footer;
        if (receivedAgeMs >= 0 && !index.isEmpty()) footer.append(QStringLiteral("Updated %1 ago").arg(networkIndexAge(receivedAgeMs / 1000)));
        const auto coverage = shown.value("coverage").toObject();
        if (coverage.contains("proven"))
            footer.append(QStringLiteral("from %1 proven full nodes of %2 known").arg(coverage.value("proven").toInt())
                              .arg(coverage.value("known").toInt()));
        footer.append(QStringLiteral(
            "Each full node signs its own announcement; only nodes seen in the chain over 24 hours are added up. "
            "Places are the protocol's, never a guessed capacity. The waits beside the switch are this computer's own."));
        footer_->setText(footer.join(QStringLiteral(" · ")));
        footer_->setStyleSheet(receivedAgeMs > 2 * 60 * 1000 && !index.isEmpty()
                                   ? QStringLiteral("QLabel{color:#e8bf72;}") : QString{});
        setAccessibleName(QStringLiteral("Network index, %1").arg(networkIndexStateName(state)));
    }

private:
    struct Card {
        QFrame* frame;
        QLabel* title;
        QLabel* value;
        QLabel* lines;
    };
    QList<Card> cards_;
    QLabel* sentence_{};
    QLabel* footer_{};
};

} // namespace pgn::ui
