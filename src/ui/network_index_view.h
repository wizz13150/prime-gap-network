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
#include <QProgressBar>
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

inline bool networkIndexPlaceholder(const QJsonObject& index)
{
    const auto reason = index.value("reason").toString();
    // A starting or stalled node returns compute([]), including zero counters.
    return index.isEmpty() || index.value("unsupported").toBool() || reason == "starting"
        || (reason == "stale" && index.value("coverage").toObject().value("proven").toInt() <= 0);
}

inline QString networkIndexSentence(const QJsonObject& index)
{
    const auto state = index.value("state").toString();
    const auto reason = index.value("reason").toString();
    if (index.isEmpty()) return QStringLiteral("Waiting for a full node to report its network view.");
    if (index.value("unsupported").toBool())
        return QStringLiteral("This full node does not publish the network index yet (older version).");
    if (reason == "starting") return QStringLiteral("The full node is collecting its first announcements.");
    if (reason == "stale")
        return networkIndexPlaceholder(index) ? QStringLiteral("The full node has no recent network reading.")
                                              : QStringLiteral("Stale data. The figures below are from the last reading.");
    if (reason == "no_places_announced") return QStringLiteral("No places announced. Occupancy is unknown.");
    if (index.value("proof_source") == "unavailable")
        return QStringLiteral("Limited coverage. Without chain proof, only the reporting node can be counted.");
    if (state == "unknown")
        return QStringLiteral("Limited coverage. At least two full nodes must report for a network rating.");

    // The full node holds the displayed word while a new measurement settles.
    const auto measured = index.value("measured_state").toString();
    if (!measured.isEmpty() && measured != state)
        return QStringLiteral("Latest measurement: %1. The node is holding its previous rating.")
            .arg(networkIndexStateName(measured));
    if (reason == "audit_waiting_30_min") return QStringLiteral("An audit has been waiting for at least 30 minutes.");
    if (reason == "most_nodes_refusing") return QStringLiteral("Most counted nodes have refused requests for lack of room.");
    if (reason == "places_at_90") return QStringLiteral("Light or Work occupancy has reached at least 90 %.");
    if (reason == "places_at_70") return QStringLiteral("Light or Work occupancy has reached at least 70 %.");
    if (reason == "room_left") return QStringLiteral("The reporting full nodes have spare capacity in aggregate.");
    return QStringLiteral("The full node reports this network rating.");
}

inline bool networkIndexRatio(const QJsonValue& value)
{
    const auto ratio = value.toDouble(-1);
    return ratio >= 0 && ratio <= 1;
}

inline QString networkIndexPercent(const QJsonValue& value)
{
    if (!networkIndexRatio(value)) return QStringLiteral("—");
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
    const auto counted = coverage.value("proven").toInteger(-1);
    const auto known = coverage.value("known").toInteger(-1);
    if (!networkIndexPlaceholder(index) && counted >= 0 && known >= 0) {
        if (index.value("proof_source") == "unavailable")
            lines.append(QStringLiteral("%1 full node%2 counted of %3 known.").arg(counted).arg(counted == 1 ? "" : "s").arg(known));
        else
            lines.append(QStringLiteral("From %1 proven full node%2 of %3 known.").arg(counted).arg(counted == 1 ? "" : "s").arg(known));
    }
    lines.append(QStringLiteral("Click for capacity, load, congestion and availability."));
    word.tooltip = lines.join(u'\n');
    return word;
}

struct NetworkIndexMetric {
    QString label;
    QString value;
    int permille{-1}; // Only for the two place ratios supplied by the node.
};

struct NetworkIndexCard {
    QString name;      // object name suffix
    QString title;
    QString value;
    QString valueColor;
    QStringList lines;
    QList<NetworkIndexMetric> metrics;
    QString accessibleName() const {
        QStringList details;
        for (const auto& metric : metrics) details.append(metric.label + ": " + metric.value);
        details.append(lines);
        return QStringLiteral("%1: %2. %3").arg(title, value, details.join(QStringLiteral(". ")));
    }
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
    const auto proven = coverage.value("proven").toInteger(-1);
    const auto known = coverage.value("known").toInteger(-1);
    const auto answering = availability.value("answering").toInteger(-1);
    const auto stale = index.value("reason") == "stale";
    const QString none = QStringLiteral("—");
    const auto count = [&](const QJsonObject& object, const char* key) {
        const auto n = object.value(key).toInteger(-1);
        return n < 0 ? none : QString::number(n);
    };
    const auto normal = stale ? QStringLiteral("#a9c6ca") : QStringLiteral("#d8f3ee");
    NetworkIndexCard capacityCard{"capacity", QStringLiteral("Capacity"), none, normal, {}, {}};
    NetworkIndexCard loadCard{"load", QStringLiteral("Load"), none, normal, {}, {}};
    NetworkIndexCard congestionCard{"congestion", QStringLiteral("Congestion"), networkIndexStateName(state),
        networkIndexColor(state), {}, {}};
    NetworkIndexCard availabilityCard{"availability", QStringLiteral("Availability"), none, normal, {}, {}};
    if (networkIndexPlaceholder(index)) {
        for (auto* card : {&capacityCard, &loadCard, &congestionCard, &availabilityCard})
            card->lines = {QStringLiteral("Not measured")};
        return {capacityCard, loadCard, congestionCard, availabilityCard};
    }

    if (proven >= 0)
        capacityCard.value = QStringLiteral("%1 full node%2").arg(proven).arg(proven == 1 ? "" : "s");
    capacityCard.metrics = {
        {QStringLiteral("Inbound Work places"), count(capacity, "work_places")},
        {QStringLiteral("Of which Light Miner places"), count(capacity, "light_places")},
        {QStringLiteral("Exchanges served · last minute"), count(capacity, "served_last_minute")},
        {QStringLiteral("Average per minute · last hour"), count(capacity, "served_per_minute_last_hour")},
        {QStringLiteral("Sum of node peaks · 1 min over 24 h"), count(capacity, "peak_minute_24h")},
    };
    if (coverage.value("declared").toInteger() > 0)
        capacityCard.lines.append(QStringLiteral("+ %1 declared only, not counted").arg(count(coverage, "declared")));

    loadCard.value = networkIndexPercent(load.value("ratio"));
    const auto places = [&](const QString& label, const char* used, const char* total, const char* ratioKey) {
        const auto ratio = load.value(ratioKey);
        const auto n = capacity.value(used).toInteger(-1);
        const auto max = capacity.value(total).toInteger(-1);
        const bool valid = max > 0 && n >= 0 && n <= max;
        const int fill = valid && !stale && networkIndexRatio(ratio) ? qRound(1000 * ratio.toDouble()) : -1;
        loadCard.metrics.append({label, valid ? QStringLiteral("%1 / %2").arg(n).arg(max) : none, fill});
    };
    places(QStringLiteral("Light Miner places used"), "light_used", "light_places", "light_ratio");
    places(QStringLiteral("Work used (Light included)"), "work_used", "work_places", "work_ratio");
    loadCard.lines = {QStringLiteral("Higher occupancy · median per node %1").arg(networkIndexPercent(load.value("median_node_ratio")))};
    const auto used = capacity.value("light_used").toInteger(-1);
    const auto estimate = capacity.value("light_miners_estimate").toInteger(-1);
    if (used >= 0 && capacity.value("light_places").toInteger() > 0 && estimate >= 0) {
        loadCard.lines.append(used == 1 ? QStringLiteral("≈ %1 Light Miner · spare unknown").arg(estimate)
                                       : QStringLiteral("≈ %1 Light Miner%2 · assumes 2 places each")
                                             .arg(estimate).arg(estimate == 1 ? "" : "s"));
    } else {
        loadCard.lines.append(QStringLiteral("Light Miner estimate unavailable"));
    }

    const auto saturatedNodes = congestion.value("saturated_nodes").toInteger(-1);
    const auto audit = congestion.value("oldest_audit_seconds").toInteger(-1);
    congestionCard.metrics = {
        {QStringLiteral("Capacity refusals · 10 min"), count(refused, "saturation")},
        {QStringLiteral("Oldest audit waiting"), audit < 0 ? none : networkIndexAge(audit)},
    };
    if (saturatedNodes >= 0)
        congestionCard.lines.append(saturatedNodes ? QStringLiteral("%1 node%2 refusing for lack of room").arg(saturatedNodes).arg(saturatedNodes == 1 ? "" : "s")
                                                  : QStringLiteral("no node refusing for lack of room"));
    congestionCard.lines.append(QStringLiteral("temporary refusals: %1 (not congestion)").arg(count(refused, "temporary")));

    if (answering >= 0 && known >= 0) availabilityCard.value = QStringLiteral("%1 / %2 nodes").arg(answering).arg(known);
    const auto newest = availability.value("newest_seconds").toInteger(-1);
    const auto oldest = availability.value("oldest_seconds").toInteger(-1);
    availabilityCard.metrics = {
        {QStringLiteral("Newest announcement"), newest < 0 ? none : networkIndexAge(newest)},
        {QStringLiteral("Oldest announcement"), oldest < 0 ? none : networkIndexAge(oldest)},
    };
    availabilityCard.lines = {QStringLiteral("Counted / known · last 5 min"),
        index.value("proof_source") == "chain_24h" ? QStringLiteral("Proof from chain activity over 24 h")
                                                   : QStringLiteral("Chain proof unavailable")};
    return {capacityCard, loadCard, congestionCard, availabilityCard};
}

// The same four readings in two columns. Light amber and Work cyan match the Peers legend.
class NetworkIndexDialog final : public QDialog {
public:
    explicit NetworkIndexDialog(QWidget* parent) : QDialog(parent)
    {
        setObjectName("pgn-network-index-details");
        setWindowTitle(QStringLiteral("Network index"));
        setStyleSheet(QStringLiteral(
            "QDialog#pgn-network-index-details{background:#020f15;}"
            "QFrame[pgnIndexCard=\"true\"]{background:#0b252c;border:1px solid #27525b;border-radius:8px;}"
            "QLabel{background:transparent;border:0;color:#cfe3e6;font:12px 'Segoe UI';}"
            "QLabel[pgnRole=\"title\"]{font:600 11px 'Segoe UI';color:#a9c6ca;letter-spacing:1px;}"
            "QLabel[pgnRole=\"line\"]{color:#a9c6ca;}"
            "QLabel[pgnRole=\"number\"]{font:600 13px 'Segoe UI';color:#e8fffb;}"
            "QLabel#pgn-network-index-heading{font:600 18px 'Segoe UI';color:#e8fffb;}"
            "QLabel#pgn-network-index-footer{color:#9fc4c4;}"
            "QLabel#pgn-network-index-sentence{font:13px 'Segoe UI';color:#d8f3ee;}"
            "QProgressBar{border:0;background:#173f49;border-radius:3px;}"
            "QProgressBar::chunk{border-radius:3px;background:#69efc5;}"
            "QProgressBar#pgn-network-index-light::chunk{background:#ffc66b;}"));
        auto* box = new QVBoxLayout(this);
        box->setContentsMargins(16, 12, 16, 12);
        box->setSpacing(8);
        auto* heading = new QHBoxLayout;
        auto* name = new QLabel(QStringLiteral("Network index"), this);
        name->setObjectName("pgn-network-index-heading");
        heading->addWidget(name, 1);
        age_ = new QLabel(this);
        age_->setObjectName("pgn-network-index-age");
        heading->addWidget(age_);
        box->addLayout(heading);
        sentence_ = new QLabel(this);
        sentence_->setObjectName("pgn-network-index-sentence");
        sentence_->setWordWrap(true);
        box->addWidget(sentence_);

        auto* grid = new QGridLayout;
        grid->setSpacing(10);
        grid->setColumnStretch(0, 1);
        grid->setColumnStretch(1, 1);
        for (int i = 0; i < 4; ++i) {
            auto* frame = new QFrame(this);
            frame->setProperty("pgnIndexCard", true);
            auto* inner = new QGridLayout(frame);
            inner->setContentsMargins(14, 9, 14, 10);
            inner->setVerticalSpacing(3);
            inner->setColumnStretch(0, 1);
            auto* title = new QLabel(frame);
            title->setProperty("pgnRole", "title");
            auto* value = new QLabel(frame);
            value->setObjectName(QStringLiteral("pgn-network-index-value-%1").arg(i));
            inner->addWidget(title, 0, 0);
            inner->addWidget(value, 0, 1, Qt::AlignRight);
            auto* lines = new QLabel(frame);
            lines->setProperty("pgnRole", "line");
            lines->setWordWrap(true);
            Card card{frame, title, value, lines, {}};
            int row = 1;
            for (int j = 0; j < (i == 0 ? 5 : 2); ++j) {
                auto* label = new QLabel(frame);
                auto* number = new QLabel(frame);
                label->setWordWrap(true);
                number->setProperty("pgnRole", "number");
                inner->addWidget(label, row, 0);
                inner->addWidget(number, row++, 1, Qt::AlignRight);
                QProgressBar* bar = nullptr;
                if (i == 1) {
                    const bool light = j == 0;
                    bar = new QProgressBar(frame);
                    bar->setObjectName(light ? "pgn-network-index-light" : "pgn-network-index-work");
                    bar->setRange(0, 1000);
                    bar->setTextVisible(false);
                    bar->setFixedHeight(6);
                    inner->addWidget(bar, row++, 0, 1, 2);
                    const auto style = QStringLiteral("QLabel{font:600 13px 'Segoe UI';color:%1;}").arg(light ? "#ffc66b" : "#69efc5");
                    label->setStyleSheet(style);
                    number->setStyleSheet(style);
                }
                card.metrics.append({label, number, bar});
            }
            inner->addWidget(lines, row, 0, 1, 2);
            inner->setRowStretch(row + 1, 1);
            grid->addWidget(frame, i / 2, i < 2 ? 1 - i : i % 2);
            cards_.append(card);
        }
        box->addLayout(grid, 1);
        auto* bottom = new QHBoxLayout;
        bottom->setSpacing(14);
        auto* footer = new QLabel(QStringLiteral("The index combines signed announcements. Peers shows direct connections."), this);
        footer->setObjectName("pgn-network-index-footer");
        footer->setWordWrap(true);
        bottom->addWidget(footer, 1);
        auto* close = new QPushButton(QStringLiteral("Close"), this);
        close->setObjectName("pgn-network-index-close");
        close->setStyleSheet(QStringLiteral(
            "QPushButton{min-height:0;min-width:0;background:#0c2a2c;color:#c9eee7;border:1px solid #397781;"
            "border-radius:6px;padding:5px 16px;font:600 12px 'Segoe UI';}"
            "QPushButton:hover,QPushButton:focus{background:#12373d;border-color:#69efc5;color:#e8fffb;}"));
        connect(close, &QPushButton::clicked, this, &QDialog::close);
        bottom->addWidget(close);
        box->addLayout(bottom);
        resize(744, 432);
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
            widgets.title->setText(card.title.toUpper());
            widgets.value->setText(card.value);
            widgets.value->setStyleSheet(QStringLiteral("QLabel{font:600 20px 'Segoe UI';color:%1;}").arg(card.valueColor));
            widgets.lines->setText(card.lines.join(u'\n'));
            widgets.lines->setVisible(!card.lines.isEmpty());
            widgets.frame->setAccessibleName(card.accessibleName());
            for (qsizetype j = 0; j < widgets.metrics.size(); ++j) {
                const auto& row = widgets.metrics.at(j);
                const auto metric = card.metrics.value(j);
                row.label->setText(metric.label);
                row.value->setText(metric.value);
                row.label->setVisible(!metric.label.isEmpty());
                row.value->setVisible(!metric.label.isEmpty());
                if (row.bar) {
                    row.bar->setAccessibleName(metric.label + ": " + metric.value);
                    row.bar->setVisible(metric.permille >= 0);
                    row.bar->setValue(metric.permille);
                }
            }
        }
        sentence_->setText(networkIndexSentence(shown));
        age_->setText(receivedAgeMs >= 0 && !networkIndexPlaceholder(shown)
                          ? QStringLiteral("Received %1 ago").arg(networkIndexAge(receivedAgeMs / 1000)) : QString{});
        age_->setStyleSheet(receivedAgeMs > 2 * 60 * 1000 ? QStringLiteral("QLabel{color:#e8bf72;}") : QString{});
        setAccessibleName(QStringLiteral("Network index, %1").arg(networkIndexStateName(state)));
        setAccessibleDescription(sentence_->text());
    }

private:
    struct Metric {
        QLabel* label;
        QLabel* value;
        QProgressBar* bar;
    };
    struct Card {
        QFrame* frame;
        QLabel* title;
        QLabel* value;
        QLabel* lines;
        QList<Metric> metrics;
    };
    QList<Card> cards_;
    QLabel* sentence_{};
    QLabel* age_{};
};

} // namespace pgn::ui
