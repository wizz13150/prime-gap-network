#pragma once

#include "ui/light_miner_limit.h"
#include "ui/live_flow.h"
#include "ui/loading_outline.h"
#include "ui/motion_paint.h"
#include "ui/refresh_button.h"

// The network index (Beta 136): the word for the whole network beside the mode switch, and the window it opens.
// Horizon computes nothing here: every number and the word come from the full node's /v1/network-index
// (src/engine/gold/network_index.py), so the full node and every Horizon reading it say the same thing.
// The places are the protocol's own (up to 64 Light Miner places, 96 inbound Work places per full node), never a guessed
// request rate; only full nodes proven in the chain over 24 hours are added up.

#include <QDialog>
#include <QElapsedTimer>
#include <QFontMetricsF>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QPaintEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPainterPathStroker>
#include <QPixmap>
#include <QPointer>
#include <QRegion>
#include <QPushButton>
#include <QRegion>
#include <QResizeEvent>
#include <QStringList>
#include <QTimer>
#include <QVBoxLayout>
#include <QtGlobal>
#include <algorithm>
#include <cmath>
#include <numbers>
#include <functional>
#include <utility>
#include <vector>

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
                                              : QStringLiteral("The last reading is more than 5 minutes old. Figures come back with the next one.");
    if (reason == "no_places_announced") return QStringLiteral("The nodes did not say how many connections they can hold.");
    if (index.value("proof_source") == "unavailable")
        return QStringLiteral("Only your own node can be counted for now: the others are not confirmed by the chain yet.");
    if (state == "unknown")
        return QStringLiteral("At least two full nodes must report before the network can be rated.");

    // The full node holds the displayed word while a new measurement settles.
    const auto measured = index.value("measured_state").toString();
    if (!measured.isEmpty() && measured != state)
        return QStringLiteral("Latest measurement: %1. The node is holding its previous rating.")
            .arg(networkIndexStateName(measured));
    if (reason == "audit_waiting_30_min") return QStringLiteral("An audit has been waiting for at least 30 minutes.");
    if (reason == "most_nodes_refusing") return QStringLiteral("Most nodes are turning requests away for lack of room.");
    if (reason == "places_at_90") return QStringLiteral("Almost no connection is left: at least 90 % are used.");
    if (reason == "places_at_70") return QStringLiteral("The network is filling up: at least 70 % of its connections are used.");
    if (reason == "room_left") return QStringLiteral("Everything runs smoothly. New miners can connect.");
    return QStringLiteral("The full node reports this network rating.");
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
    lines.append(QStringLiteral("Click to see the nodes and their connections."));
    word.tooltip = lines.join(u'\n');
    return word;
}

struct NetworkIndexHealth {
    int level{};  // 0 good, 1 attention, 2 not measured
    QString title;
    QString detail;
};

struct NetworkIndexNode {
    QString owner, id;
    bool own{}, counted{}, full{};
    int used{-1}, places{-1}, light{}, lightPlaces{};  // lightPlaces: what the node offers Light Miners now
    qint64 requests{-1}, age{};
};

// What the window draws, in plain words: every number is the full node's own, nothing is guessed here.
struct NetworkIndexPicture {
    QString state, word, color, sentence;
    bool live{};
    qint64 used{-1}, places{-1}, lightUsed{-1}, lightPlaces{-1}, lightMiners{-1}, requests{-1}, usual{-1}, counted{-1}, known{-1};
    QList<NetworkIndexNode> nodes;
    QList<NetworkIndexHealth> health;
    QString room() const {
        return used < 0 ? QStringLiteral("—") : QStringLiteral("%1 %").arg(std::lround(100.0 * double(places - used) / double(places)));
    }
    QString roomDetail() const {
        return used < 0 ? QStringLiteral("Not measured") : QStringLiteral("%1 of %2 are free, all nodes together").arg(places - used).arg(places);
    }
    QString requestsDetail() const {
        return usual < 0 ? QStringLiteral("Usual rate not measured") : QStringLiteral("Usually %L1 a minute").arg(usual);
    }
    QString miners() const {
        if (lightUsed < 0 || lightMiners < 0) return QStringLiteral("—");
        return lightMiners ? QStringLiteral("≈ %1").arg(lightMiners) : QStringLiteral("0");
    }
    QString minersDetail() const {
        if (lightUsed < 0) return QStringLiteral("Not measured");
        // Each one holds two connections, at two nodes: the counts under the rings add up to these, not to the miners.
        return lightUsed ? QStringLiteral("%1 connection%2, 2 each \u00b7 %3 open").arg(lightUsed).arg(lightUsed == 1 ? "" : "s").arg(lightPlaces - lightUsed)
                         : QStringLiteral("%1 connections open to Light Miners").arg(lightPlaces);
    }
    QString spoken() const {
        QStringList lines{sentence};
        if (live) {
            lines << QStringLiteral("Room left: ") + room() + QStringLiteral(", ") + roomDetail()
                  << QStringLiteral("Requests in the last minute: ") + (requests < 0 ? QStringLiteral("—") : QString::number(requests))
                         + QStringLiteral(", ") + requestsDetail()
                  << QStringLiteral("Light Miners connected: ") + miners() + QStringLiteral(", ") + minersDetail();
            for (const auto& item : health) lines << item.title + QStringLiteral(": ") + item.detail;
        }
        return lines.join(QStringLiteral(". "));
    }
};

inline NetworkIndexPicture networkIndexPicture(const QJsonObject& index)
{
    NetworkIndexPicture out;
    out.state = index.value("state").toString();
    out.word = networkIndexStateName(out.state);
    out.color = networkIndexColor(out.state);
    out.sentence = networkIndexSentence(index);
    if (networkIndexPlaceholder(index)) return out;
    const auto coverage = index.value("coverage").toObject();
    const auto capacity = index.value("capacity").toObject();
    const auto congestion = index.value("congestion").toObject();
    const auto availability = index.value("availability").toObject();
    const bool stale = index.value("reason") == "stale";
    out.live = !stale;
    out.counted = coverage.value("proven").toInteger(-1);
    out.known = coverage.value("known").toInteger(-1);
    const auto pair = [&](const char* usedKey, const char* totalKey, qint64& used, qint64& total) {
        const auto n = capacity.value(usedKey).toInteger(-1), max = capacity.value(totalKey).toInteger(-1);
        if (!stale && max > 0 && n >= 0 && n <= max) { used = n; total = max; }
    };
    pair("work_used", "work_places", out.used, out.places);
    pair("light_used", "light_places", out.lightUsed, out.lightPlaces);
    if (out.lightUsed >= 0) out.lightMiners = capacity.value("light_miners_estimate").toInteger(-1);
    if (!stale) {
        out.requests = capacity.value("served_last_minute").toInteger(-1);
        out.usual = capacity.value("served_per_minute_last_hour").toInteger(-1);
    }
    for (const auto& value : index.value("nodes").toArray()) {
        const auto o = value.toObject();
        const auto work = o.value("places").toObject().value("work").toArray(), light = o.value("places").toObject().value("light").toArray();
        NetworkIndexNode node;
        node.owner = o.value("owner").toString();
        node.id = o.value("node").toString();
        node.own = o.value("own").toBool();
        node.counted = o.value("proven").toBool();
        node.full = o.value("saturated").toBool();
        node.requests = o.value("served_last_minute").toInteger(-1);
        node.age = o.value("age_seconds").toInteger();
        if (work.size() == 2 && work.at(1).toInt() > 0 && work.at(0).toInt() >= 0 && work.at(0).toInt() <= work.at(1).toInt()) {
            node.used = work.at(0).toInt();
            node.places = work.at(1).toInt();
            node.light = light.size() == 2 ? qBound(0, light.at(0).toInt(), node.used) : 0;
            node.lightPlaces = light.size() == 2 ? qMax(node.light, light.at(1).toInt()) : node.light;
        }
        out.nodes.append(node);
    }

    const auto full = congestion.value("saturated_nodes").toInteger(-1);
    const auto refused = congestion.value("refused_10_min").toObject().value("saturation").toInteger(-1);
    const auto audit = congestion.value("oldest_audit_seconds").toInteger(-1);
    const auto oldest = availability.value("oldest_seconds").toInteger(-1);
    const auto unmeasured = [&](const QString& what) { return NetworkIndexHealth{2, what, stale ? QStringLiteral("The last reading is too old") : QStringLiteral("Not measured")}; };
    if (stale || full < 0 || refused < 0) out.health.append(unmeasured(QStringLiteral("Room on the nodes")));
    else out.health.append({full || refused ? 1 : 0,
        full ? QStringLiteral("%1 node%2 full").arg(full).arg(full == 1 ? " is" : "s are")
             : refused ? QStringLiteral("Some requests were refused") : QStringLiteral("Nobody is turned away"),
        QStringLiteral("%1 refused in the last 10 minutes").arg(refused)});
    if (stale || audit < 0) out.health.append(unmeasured(QStringLiteral("Audits")));
    else out.health.append({audit >= 1800 ? 1 : 0,
        audit >= 1800 ? QStringLiteral("Audits are late") : QStringLiteral("Audits keep up"),
        audit < 60 ? QStringLiteral("None has waited for a minute") : QStringLiteral("Longest wait now: %1").arg(networkIndexAge(audit))});
    if (stale || out.counted < 0 || out.known < 0 || oldest < 0) out.health.append(unmeasured(QStringLiteral("Nodes")));
    else out.health.append({out.counted < 2 ? 1 : 0,
        out.counted == out.known ? out.known == 1 ? QStringLiteral("Only one node reports") : QStringLiteral("All %1 nodes report").arg(out.known)
                                 : QStringLiteral("%1 of %2 nodes are counted").arg(out.counted).arg(out.known),
        QStringLiteral("Latest news: %1 ago at most").arg(networkIndexAge(oldest))});
    return out;
}

// One picture instead of four cards of labels (Alex, 23 Dec 2026): the nodes and their connections on the left, three
// large figures on the right, three lamps below. Teal is a node's connection, amber a Light Miner's.
// A Light Miner holds one of the connections of its node (light_frames.py, MAX_LIGHT_PEERS): it is drawn among them.
// A new reading moves the bars, the lamps and the connections once, from the last figures to the new ones; a node comes or
// leaves. The links are live while the window is open (25 Dec 2026): on this computer's link a dot is an exchange its Core
// just counted with one neighbour, out or in; on the others, the requests each node announced, at the pace it announced
// them; a larger dot is the announcement itself, when a node's news arrive.
class NetworkIndexView final : public QWidget {
public:
    std::function<QString(const QString&)> nodeName;
    std::function<QString()> ownName;  // the public name of this computer's owner
    std::function<QString(const QString&)> personOf;  // who is behind a node, whichever of their codes it announces
    std::function<QString()> ownPerson;
    static constexpr double Margin = 20;
    static constexpr int RefreshWidth = 176;  // "Asking the nodes…" fits in it: the button keeps its place while it reads
    explicit NetworkIndexView(QWidget* parent) : QWidget(parent)
    {
        setObjectName("pgn-network-index-picture");
        setMinimumSize(900, 600);
        // Only where a dot was and where it is now: a live window must stay light.
        flow_.onStep = [this] { const auto now = flowRegion(); update(crossed_ + now); crossed_ = now; };
        change_.onStep = [this] { update(changedParts()); };
        change_.onDone = [this] { left_.clear(); cameFrom_.clear(); update(); };
    }
    // The last request came back without an index: the picture stays, and says that it is the one from before.
    void setUnanswered(bool on) { if (std::exchange(unanswered_, on) != on) { pace(); update(); } }
    void present(NetworkIndexPicture picture, qint64 ageMs)
    {
        // The nodes of one person stand side by side (Alex, 26 Dec 2026), each person where their first node was.
        for (qsizetype i = 0; i < picture.nodes.size(); ++i)
            for (qsizetype next = i + 1, k = i + 1; k < picture.nodes.size(); ++k)
                if (samePerson(picture.nodes.at(i), picture.nodes.at(k))) picture.nodes.move(k, next++);
        const bool changed = seen_ && !same(picture_, picture);
        const auto known = names(picture_), heard = names(picture);
        if (changed) {
            QHash<QString, QPointF> was, now;
            const auto before = names(picture_), after = names(picture);
            const auto beforeAt = places(picture_).at, afterAt = places(picture).at;
            for (qsizetype i = 0; i < beforeAt.size(); ++i) was.insert(before.at(i), beforeAt.at(i));
            for (qsizetype i = 0; i < afterAt.size(); ++i) now.insert(after.at(i), afterAt.at(i));
            cameFrom_ = was;
            left_.clear();
            for (qsizetype i = 0; i < beforeAt.size(); ++i)
                if (!now.contains(before.at(i))) left_.append({picture_.nodes.at(i), beforeAt.at(i)});
        }
        before_ = std::exchange(picture_, std::move(picture));
        age_ = ageMs;
        still_ = {};
        seen_ = seen_ || picture_.live;
        setAccessibleName(QStringLiteral("Network, %1").arg(picture_.word));
        setAccessibleDescription(picture_.spoken());
        update();
        if (changed && picture_.live) change_.play(500, QEasingCurve::Linear);
        else if (changed) change_.finish();
        if (known != heard || !picture_.live) flow_.reset();
        if (!picture_.live) return;
        // A node's age that went back: it announced itself again since the last reading.
        if (known == heard)
            for (qsizetype i = 0; i < qMin<qsizetype>(picture_.nodes.size(), Most); ++i)
                if (picture_.nodes[i].age < before_.nodes.value(i).age) flow_.send(int(i), false, 0, int(120 * i), true);
        pace();
    }
    // This computer's Core, read every second while the window is open: what it exchanged with each neighbour since the last
    // reading. The first one, or another run of Core, compares with nothing.
    void exchanged(const QJsonArray& peers)
    {
        // The same number after a restart of Core is another connection.
        QHash<std::pair<qint64, qint64>, std::pair<qint64, qint64>> now;
        for (const auto& value : peers) {
            const auto peer = value.toObject();
            const auto id = peer.value("id").toInteger(-1), out = peer.value("bytessent").toInteger(-1), in = peer.value("bytesrecv").toInteger(-1);
            if (id >= 0 && out >= 0 && in >= 0) now.insert({id, peer.value("conntime").toInteger()}, {out, in});
        }
        const int own = ownLink();
        const bool first = !heard_.isValid() || heard_.elapsed() > QuietMs;
        if (!first && own >= 0) {
            int step = 0;
            for (auto it = now.cbegin(); it != now.cend(); ++it) {
                const auto was = counted_.constFind(it.key());
                if (was == counted_.cend()) continue;
                if (it->first > was->first) flow_.send(own, false, it->first - was->first, 110 * step++ % 1000);
                if (it->second > was->second) flow_.send(own, true, it->second - was->second, 110 * step++ % 1000);
            }
        }
        counted_ = std::move(now);
        heard_.start();
        if (first) { pace(); update(QRect(0, 0, width(), int(Header))); }
    }
    // The most Light Miners the owner of this computer accepts, as chosen below the picture; -1 on a Light Miner.
    void setOwnLimit(int most) { if (std::exchange(ownLimit_, most) != most) { still_ = {}; update(); } }
    LiveFlow& flow() { return flow_; }
    QRegion flowRegion() const
    {
        QRegion out;
        eachDot([&](const LiveFlow::Dot&, double, QPointF at, double size) { out += QRectF(at.x() - size - 2, at.y() - size - 2, 2 * size + 4, 2 * size + 4).toAlignedRect(); });
        return out;
    }
    bool hearsItsCore() const { return heard_.isValid() && heard_.elapsed() <= QuietMs; }
    motion::Motion& changeMotion() { return change_; }
    const NetworkIndexPicture& picture() const { return picture_; }
    bool moving() const { return change_.moving(); }

protected:
    void paintEvent(QPaintEvent* event) override
    {
        QPainter p(this);
        p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
        p.fillRect(rect(), QColor("#020f15"));
        const auto& asked = event->region();
        if (asked.intersects(map().toAlignedRect())) {
            // While the dots cross, nothing else of the map changes: it is drawn once for all of them.
            if (flow_.dots() && !change_.moving()) {
                if (still_.isNull() || still_.deviceIndependentSize().toSize() != size()) {
                    still_ = QPixmap(size() * devicePixelRatioF());
                    still_.setDevicePixelRatio(devicePixelRatioF());
                    still_.fill(QColor("#020f15"));
                    QPainter once(&still_);
                    once.setRenderHints(p.renderHints());
                    drawMap(once);
                }
                p.setClipRegion(asked & map().toAlignedRect());
                const double scale = still_.devicePixelRatio();
                for (const QRect& part : asked) p.drawPixmap(QRectF(part), still_, QRectF(QPointF(part.topLeft()) * scale, QSizeF(part.size()) * scale));
            } else drawMap(p);
            drawFlow(p);
            p.setClipping(false);
        }
        if (asked.intersects(QRect(0, 0, width(), int(Header)))) drawHeader(p);
        if (asked.intersects(figures())) drawFigures(p);
        if (asked.intersects(lamps())) drawHealth(p);
    }

private:
    static constexpr double Side = 300, Header = 92, Lamps = 78, Gap = 14;
    static QColor teal() { return QColor("#69efc5"); }
    static QColor amber() { return QColor("#ffc66b"); }
    static QColor ink() { return QColor("#e8fffb"); }
    static QColor soft() { return QColor("#a9c6ca"); }
    static QColor track() { return QColor("#1b4650"); }
    static QColor together(int strength) { return QColor(105, 239, 197, strength); }
    static QColor open() { return QColor("#6b5a34"); }

    static constexpr int Most = 12, QuietMs = 5000;
    struct Left { NetworkIndexNode node; QPointF at; };
    struct Places { QList<QPointF> at; double radius{}, nameWidth{}; QPointF centre; };

    static bool same(const NetworkIndexPicture& a, const NetworkIndexPicture& b)
    {
        if (a.state != b.state || a.live != b.live || a.used != b.used || a.places != b.places || a.lightUsed != b.lightUsed || a.lightPlaces != b.lightPlaces ||
            a.requests != b.requests || a.usual != b.usual || a.nodes.size() != b.nodes.size() || a.health.size() != b.health.size()) return false;
        for (qsizetype i = 0; i < a.nodes.size(); ++i)
            if (a.nodes[i].owner != b.nodes[i].owner || a.nodes[i].used != b.nodes[i].used || a.nodes[i].light != b.nodes[i].light) return false;
        for (qsizetype i = 0; i < a.health.size(); ++i) if (a.health[i].level != b.health[i].level) return false;
        return true;
    }
    // One owner may run several nodes: the second one is another node.
    static QStringList names(const NetworkIndexPicture& picture)
    {
        QStringList out;
        for (const auto& node : picture.nodes) out.append(node.owner + u'#' + node.id);
        return out;
    }
    int ownLink() const
    {
        for (qsizetype i = 0; i < qMin<qsizetype>(picture_.nodes.size(), Most); ++i) if (picture_.nodes[i].own) return int(i);
        return -1;
    }
    // The other nodes at the pace they announced, as long as the engine answers; this computer's own link shows its real exchanges instead, when it can.
    void pace()
    {
        std::vector<double> rates;
        const int own = hearsItsCore() ? ownLink() : -1;
        for (qsizetype i = 0; i < qMin<qsizetype>(picture_.nodes.size(), Most); ++i) rates.push_back(int(i) == own || !picture_.live || unanswered_ ? 0 : double(picture_.nodes[i].requests));
        flow_.setRates(rates);
    }
    QRect figures() const { return QRectF(width() - Margin - Side, Header, Side, map().height()).toAlignedRect(); }
    QRect lamps() const { return QRectF(0, height() - Margin - Lamps, width(), Lamps + 2).toAlignedRect(); }
    // Only the parts whose figures changed are painted again.
    QRegion changedParts() const
    {
        const auto &a = before_, &b = picture_;
        QRegion parts;
        if (a.color != b.color) parts += QRect(0, 0, width(), int(Header));
        if (a.color != b.color || a.used != b.used || a.places != b.places || a.requests != b.requests || a.usual != b.usual || a.lightUsed != b.lightUsed || a.lightPlaces != b.lightPlaces) parts += figures();
        bool nodes = a.nodes.size() != b.nodes.size() || a.live != b.live;
        for (qsizetype i = 0; !nodes && i < a.nodes.size(); ++i) nodes = a.nodes[i].owner != b.nodes[i].owner || a.nodes[i].used != b.nodes[i].used || a.nodes[i].light != b.nodes[i].light;
        if (nodes) parts += map().toAlignedRect();
        for (qsizetype i = 0; i < qMin(a.health.size(), b.health.size()); ++i) if (a.health[i].level != b.health[i].level) parts += lamps();
        return parts;
    }
    double moved() const { return change_.moving() ? motion::eased(motion::standard(), change_.at()) : 1.; }
    double shareOf(qint64 part, qint64 whole) const { return part < 0 || whole <= 0 ? 0. : double(part) / double(whole); }
    double glide(double from, double to) const { return motion::between(from, to, moved()); }
    static QColor lampColor(int level) { return level == 0 ? teal() : level == 1 ? QColor("#ffb36b") : QColor("#5f8790"); }
    QRectF map() const { return {Margin, Header, width() - 2 * Margin - Side - Gap, height() - Header - Lamps - Gap - Margin}; }

    static double widthOf(const QString& s, int px, int weight = QFont::Normal)
    {
        QFont font(QStringLiteral("Segoe UI"));
        font.setPixelSize(px);
        font.setWeight(QFont::Weight(weight));
        return QFontMetricsF(font).horizontalAdvance(s);
    }
    static void text(QPainter& p, const QRectF& r, const QString& s, int px, const QColor& color, int flags = Qt::AlignLeft | Qt::AlignVCenter, int weight = QFont::Normal)
    {
        QFont font(QStringLiteral("Segoe UI"));
        font.setPixelSize(px);
        font.setWeight(QFont::Weight(weight));
        p.setFont(font);
        p.setPen(color);
        p.drawText(r, flags, flags & Qt::TextWordWrap ? s : QFontMetricsF(font).elidedText(s, Qt::ElideRight, r.width() + 1));
    }
    static void panel(QPainter& p, const QRectF& r)
    {
        QLinearGradient fill(r.topLeft(), r.bottomLeft());
        fill.setColorAt(0, QColor("#0d2c34"));
        fill.setColorAt(1, QColor("#081e25"));
        p.setPen(QPen(QColor("#1f4a54"), 1));
        p.setBrush(fill);
        p.drawRoundedRect(r, 12, 12);
    }
    static void bar(QPainter& p, const QRectF& r, double share, const QColor& color)
    {
        p.setPen(Qt::NoPen);
        p.setBrush(track());
        p.drawRoundedRect(r, r.height() / 2, r.height() / 2);
        if (share <= 0) return;
        p.setBrush(color);
        p.drawRoundedRect(QRectF(r.left(), r.top(), qMax(r.height(), r.width() * qMin(1.0, share)), r.height()), r.height() / 2, r.height() / 2);
    }

    void drawHeader(QPainter& p)
    {
        const QColor color = change_.moving() ? motion::between(QColor(before_.color), QColor(picture_.color), moved()) : QColor(picture_.color);
        const QPointF lamp(Margin + 17, 46);
        QRadialGradient glow(lamp, 26);
        QColor light = color;
        light.setAlpha(110);
        glow.setColorAt(0, light);
        light.setAlpha(0);
        glow.setColorAt(1, light);
        p.setPen(Qt::NoPen);
        p.setBrush(glow);
        p.drawEllipse(lamp, 26, 26);
        p.setBrush(color);
        p.drawEllipse(lamp, 9, 9);
        text(p, {Margin + 48, 14, 520, 40}, picture_.state == "fluid" || picture_.state == "busy" || picture_.state == "saturated"
                 ? QStringLiteral("The network is ") + picture_.word.toLower() : QStringLiteral("The network is not rated yet"), 28, color, Qt::AlignLeft | Qt::AlignVCenter, QFont::DemiBold);
        text(p, {Margin + 48, 54, width() - 2 * Margin - 48, 22}, picture_.sentence, 14, ink());
        if (age_ >= 0 && picture_.known >= 0)
            text(p, {width() - Margin - RefreshWidth - 12 - 300, 14, 300, 30},
                 (unanswered_ ? QStringLiteral("No answer \u00b7 updated %1 ago") : hearsItsCore() ? QStringLiteral("Live \u00b7 nodes heard %1 ago") : QStringLiteral("Updated %1 ago")).arg(networkIndexAge(age_ / 1000)), 12,
                 unanswered_ || age_ > 120000 ? QColor("#e8bf72") : soft(), Qt::AlignRight | Qt::AlignVCenter);
    }

    Places places(const NetworkIndexPicture& picture) const
    {
        const auto area = map();
        const auto count = qMin<qsizetype>(picture.nodes.size(), Most);
        if (!count) return {};
        const bool rows = count > 6;  // two rows, so that no name covers another
        const double radius = count <= 4 ? 38 : count <= 6 ? 31 : 24;
        Places out;
        auto& at = out.at;
        const QRectF inside(area.left(), area.top() + 36, area.width(), area.height() - 36 - 34);
        const QPointF centre = inside.center();
        const double rx = area.width() / 2 - radius - 66, ry = qMax(40.0, inside.height() / 2 - radius - 52);
        const qsizetype top = (count + 1) / 2;
        const double column = area.width() / double(top);
        out.radius = radius;
        out.nameWidth = rows ? column - 6 : 200;
        out.centre = centre;
        for (qsizetype i = 0; i < count; ++i) {
            if (rows) {
                const bool first = i < top;
                const auto n = first ? top : count - top, k = first ? i : i - top;
                at.append({area.left() + area.width() * (double(k) + .5) / double(n), centre.y() + (first ? -ry : ry)});
                continue;
            }
            const double angle = (count == 1 ? -90.0 : count == 2 ? 180.0 + 180.0 * i : count == 4 ? -135.0 + 90.0 * i : -90.0 + 360.0 * i / count) * std::numbers::pi / 180;
            at.append(centre + (count == 1 ? QPointF(-rx * .6, 0) : QPointF(rx * std::cos(angle), ry * std::sin(angle))));
        }
        return out;
    }

    void drawMap(QPainter& p)
    {
        const auto area = map();
        panel(p, area);
        text(p, {area.left() + 16, area.top() + 10, area.width() - 32, 20}, QStringLiteral("Full nodes and their connections"), 13, ink(), Qt::AlignLeft | Qt::AlignVCenter, QFont::DemiBold);
        // The rule of the picture keeps to what the title leaves, in the longest words that fit there whole.
        const double from = area.left() + 16 + widthOf(QStringLiteral("Full nodes and their connections"), 13, QFont::DemiBold) + 24, room = area.right() - 16 - from;
        for (const auto& rule : {QStringLiteral("Each segment is a connection, dots move at the pace of the exchanges"),
                                 QStringLiteral("One segment, one connection \u00b7 dots are exchanges"), QStringLiteral("One segment, one connection")})
            if (widthOf(rule, 12) <= room) {
                text(p, {from, area.top() + 10, room, 20}, rule, 12, soft(), Qt::AlignRight | Qt::AlignVCenter);
                break;
            }
        const auto count = qMin<qsizetype>(picture_.nodes.size(), Most);
        if (!count) {
            text(p, area.adjusted(30, 40, -30, -40), picture_.live ? QStringLiteral("This full node does not list the others.") : QStringLiteral("No reading yet"), 14, soft(), Qt::AlignCenter | Qt::TextWordWrap);
            return;
        }
        const auto [at, radius, nameWidth, centre] = places(picture_);
        const auto name = names(picture_);
        const double moves = moved();
        QList<QPointF> drawn = at;
        if (moves < 1) for (qsizetype i = 0; i < count; ++i) if (cameFrom_.contains(name.at(i))) drawn[i] = cameFrom_.value(name.at(i)) + (at.at(i) - cameFrom_.value(name.at(i))) * moves;
        const auto fresh = [&](qsizetype i) { return moves < 1 && !cameFrom_.contains(name.at(i)); };
        const auto beforeNames = moves < 1 ? names(before_) : QStringList{};
        for (qsizetype i = 0; i < count; ++i) {
            const auto& node = picture_.nodes.at(i);
            p.setPen(QPen(node.counted ? QColor("#2b6470") : QColor("#24434b"), 1.4, node.counted ? Qt::SolidLine : Qt::DashLine));
            p.setOpacity(fresh(i) ? moves : 1.);
            p.drawLine(centre, drawn.at(i));
            p.setOpacity(1);
        }
        // The nodes of one person: a halo around each, and a ribbon from one to the next.
        bool shared = false;
        for (qsizetype i = 0; i < count; ++i) {
            QPainterPath way(drawn.at(i)), ground;
            const auto halo = [&](const QPointF& of) { QPainterPath circle; circle.addEllipse(of, radius + 7, radius + 7); ground = ground.united(circle); };
            halo(drawn.at(i));
            qsizetype last = i;
            while (last + 1 < count && samePerson(picture_.nodes.at(i), picture_.nodes.at(last + 1))) { way.lineTo(drawn.at(++last)); halo(drawn.at(last)); }
            if (last == i) continue;
            QPainterPathStroker ribbon;
            ribbon.setWidth(22);
            p.setPen(QPen(together(110), 1.2));
            p.setBrush(together(26));
            p.drawPath(ground.united(ribbon.createStroke(way)).simplified());
            shared = true;
            i = last;
        }
        p.setPen(QPen(QColor("#3b8290"), 1.4));
        p.setBrush(QColor("#0b2a33"));
        p.drawEllipse(centre, 33, 33);
        text(p, {centre.x() - 33, centre.y() - 18, 66, 20}, QStringLiteral("PGN"), 15, ink(), Qt::AlignCenter, QFont::DemiBold);
        text(p, {centre.x() - 33, centre.y() + 1, 66, 16}, QStringLiteral("network"), 11, soft(), Qt::AlignCenter);
        for (qsizetype i = 0; i < count; ++i) {
            const auto past = moves < 1 ? beforeNames.indexOf(name.at(i)) : -1;
            p.setOpacity(fresh(i) ? moves : 1.);
            drawNode(p, picture_.nodes.at(i), drawn.at(i), radius, at.at(i).y() < centre.y() - 1, nameWidth, past < 0 ? nullptr : &before_.nodes.at(past), moves);
        }
        for (const auto& gone : left_) {
            p.setOpacity(1 - moves);
            drawNode(p, gone.node, gone.at, radius, gone.at.y() < centre.y() - 1, nameWidth);
        }
        p.setOpacity(1);

        double x = area.left() + 16;
        const double y = area.bottom() - 26;
        // The whole key stays inside the panel: its spaces close up before anything is cut.
        QStringList words{QStringLiteral("node"), QStringLiteral("Light Miner"), QStringLiteral("free"), QStringLiteral("exchanges")};
        if (ownLimit_ >= 0) words << QStringLiteral("kept open for Light Miners");
        if (shared) words << QStringLiteral("same person");
        double taken = 0;
        for (const auto& word : words) taken += 22 + widthOf(word, 12);
        const double apart = qBound(6., (area.width() - 32 - taken) / double(words.size() - 1), 18.);
        const auto key = [&](const QColor& color, const QString& label) {
            p.setPen(Qt::NoPen);
            p.setBrush(color);
            p.drawRoundedRect(QRectF(x, y + 5, 14, 7), 3, 3);
            QFont font(QStringLiteral("Segoe UI"));
            font.setPixelSize(12);
            const double w = QFontMetricsF(font).horizontalAdvance(label) + 2;
            text(p, {x + 20, y - 1, w, 18}, label, 12, soft());
            x += 20 + w + apart;
        };
        key(teal(), QStringLiteral("node"));
        key(amber(), QStringLiteral("Light Miner"));
        if (ownLimit_ >= 0) key(open(), QStringLiteral("kept open for Light Miners"));
        key(track(), QStringLiteral("free"));
        if (shared) key(together(120), QStringLiteral("same person"));
        p.setPen(Qt::NoPen);
        p.setBrush(teal());
        for (int d = 0; d < 3; ++d) p.drawEllipse(QPointF(x + 3 + 6 * d, y + 8.5), 2, 2);
        text(p, {x + 24, y - 1, 90, 18}, QStringLiteral("exchanges"), 12, soft());
        if (picture_.nodes.size() > count)
            text(p, {area.right() - 116, y - 1, 100, 18}, QStringLiteral("+ %1 more").arg(picture_.nodes.size() - count), 12, soft(), Qt::AlignRight | Qt::AlignVCenter);
    }

    // Where each dot is, between the two circles only. What comes in and what goes out keep to their own side of the link.
    template <class Draw> void eachDot(Draw&& draw) const
    {
        if (!picture_.live || !flow_.dots()) return;
        const auto to = places(picture_);
        flow_.each([&](const LiveFlow::Dot& dot, double t) {
            if (dot.link >= to.at.size()) return;
            if (dot.back) t = 1 - t;
            const auto from = to.at.at(dot.link), way = to.centre - from;
            const double length = std::hypot(way.x(), way.y());
            if (length <= 0 || t * length < to.radius + 7 || (1 - t) * length < 36) return;
            const QPointF side = picture_.nodes.at(dot.link).own ? QPointF(-way.y(), way.x()) / length * (dot.back ? 3.5 : -3.5) : QPointF{};
            draw(dot, t, from + way * t + side, dot.news ? 4.6 : dot.size);
        });
    }
    void drawFlow(QPainter& p) const
    {
        p.setPen(Qt::NoPen);
        eachDot([&](const LiveFlow::Dot& dot, double t, QPointF at, double size) {
            QColor color = dot.news ? QColor("#d9fff2") : teal();
            color.setAlphaF(float(.35 + .65 * std::sin(t * std::numbers::pi)));
            p.setBrush(color);
            p.drawEllipse(at, size, size);
        });
    }

    // What Light Miners may still take now: never more than the node announced, nor than its owner chose since.
    int openPlaces(const NetworkIndexNode& node) const { return qMax(0, qMin(node.lightPlaces, ownLimit_) - node.light); }

    // The places of a node in the words of the choice below: this computer's own limit is the one its owner chose.
    QString placesText(const NetworkIndexNode& node, bool compact) const
    {
        if (node.used < 0) return {};
        const int nodes = node.used - node.light;
        if (compact) return QStringLiteral("Light %1 \u00b7 nodes %2").arg(node.light).arg(nodes);
        const int free = node.own && ownLimit_ >= 0 ? openPlaces(node) : -1;
        const auto light = free < 0 ? QString::number(node.light) : free ? QStringLiteral("%1, %2 open").arg(node.light).arg(free) : QStringLiteral("%1, none open").arg(node.light);
        return QStringLiteral("Light Miners %1 \u00b7 nodes %2").arg(light).arg(nodes);
    }

    // The name its owner chose, alone: the end of the key follows only when two owners here carry the same one.
    QString shownName(const QString& owner) const
    {
        const auto bare = [this](const QString& of) { return nodeName ? nodeName(of).section(QStringLiteral(" \u00b7 "), 0, 0) : QString{}; };
        const auto name = bare(owner);
        if (name.isEmpty()) return name;
        for (const auto& other : picture_.nodes) if (other.owner != owner && personAt(other.owner) != personAt(owner) && bare(other.owner) == name) return name + QStringLiteral(" \u2026") + owner.right(4);
        return name;
    }

    QString personAt(const QString& owner) const { const auto known = personOf ? personOf(owner) : QString{}; return known.isEmpty() ? owner : known; }
    // One owner under one code or several: proven by what they signed, never by a name.
    bool samePerson(const NetworkIndexNode& a, const NetworkIndexNode& b) const
    {
        const auto person = [this](const NetworkIndexNode& node) { const auto mine = node.own && ownPerson ? ownPerson() : QString{}; return mine.isEmpty() ? personAt(node.owner) : mine; };
        const auto first = person(a);
        return !first.isEmpty() && (first == person(b) || (!a.owner.isEmpty() && a.owner == b.owner));
    }
    // This computer's node carries the name of its owner, like any other, and says that it is this one.
    QString thisComputer() const
    {
        const auto name = ownName ? ownName().section(QStringLiteral(" \u00b7 "), 0, 0).trimmed() : QString{};
        return name.isEmpty() ? QStringLiteral("This computer") : name + QStringLiteral(" \u00b7 this computer");
    }

    // One segment of the ring is one connection the node can hold.
    void drawNode(QPainter& p, const NetworkIndexNode& node, const QPointF& at, double radius, bool above, double nameWidth, const NetworkIndexNode* past = nullptr, double moves = 1)
    {
        const bool faded = !picture_.live || !node.counted;
        p.setPen(Qt::NoPen);
        p.setBrush(QColor("#061a20"));
        p.drawEllipse(at, radius + 5, radius + 5);
        const int places = qBound(1, node.places, 128);
        const double step = 360.0 / places, gap = places > 1 ? qMin(4.0, step * .3) : 0;
        const QRectF ring(at.x() - radius, at.y() - radius, 2 * radius, 2 * radius);
        // What the owner chose below is seen in the ring: the free connections that Light Miners may still take.
        const int free = node.own && !faded && ownLimit_ >= 0 ? openPlaces(node) : 0;
        const auto segment = [faded, free](const NetworkIndexNode& of, int i) {
            if (i >= of.used) return i - of.used < free ? open() : track();
            return faded ? QColor("#5f8790") : of.full ? QColor("#ff9d77") : i < of.light ? amber() : teal();
        };
        for (int i = 0; i < places; ++i) {
            // A connection that opened or closed since the last reading lights up or goes out.
            const QColor color = past && moves < 1 ? motion::between(segment(*past, i), segment(node, i), moves) : segment(node, i);
            p.setPen(QPen(color, radius > 30 ? 7 : 5, Qt::SolidLine, Qt::FlatCap));
            p.setBrush(Qt::NoBrush);
            p.drawArc(ring, qRound((90 - i * step - gap / 2) * 16), qRound(-(step - gap) * 16));
        }
        text(p, {at.x() - radius, at.y() - radius * .58, 2 * radius, radius * .72}, node.used < 0 ? QStringLiteral("—") : QString::number(node.used),
             radius > 30 ? 21 : 15, faded ? soft() : ink(), Qt::AlignCenter, QFont::DemiBold);
        if (node.used >= 0)
            text(p, {at.x() - radius, at.y() + radius * .1, 2 * radius, radius * .45}, QStringLiteral("connected"), radius >= 39 ? 11 : radius > 30 ? 10 : 8, soft(), Qt::AlignCenter);
        const auto known = shownName(node.owner);
        const auto own = std::find_if(picture_.nodes.cbegin(), picture_.nodes.cend(), [](const NetworkIndexNode& of) { return of.own; });
        const bool mine = !node.own && own != picture_.nodes.cend() && samePerson(*own, node);
        const auto name = node.own ? thisComputer() : mine && !known.isEmpty() ? known + QStringLiteral(" \u00b7 also yours") : known.isEmpty() ? QStringLiteral("Node …%1").arg(node.owner.right(6)) : known;
        const double under = above ? at.y() - radius - 56 : at.y() + radius + 8;
        text(p, {at.x() - nameWidth / 2, under, nameWidth, 17}, name, 13, node.own ? QColor("#fff1b8") : ink(), Qt::AlignCenter, QFont::DemiBold);
        text(p, {at.x() - nameWidth / 2, under + 16, nameWidth, 15}, placesText(node, nameWidth < 150), 11, node.own ? ink() : soft(), Qt::AlignCenter);
        text(p, {at.x() - nameWidth / 2, under + 31, nameWidth, 15},
             !node.counted ? QStringLiteral("not counted yet") : node.requests < 0 ? QString{} : QStringLiteral("%L1 requests / min").arg(node.requests), 11, soft(), Qt::AlignCenter);
    }

    void drawFigures(QPainter& p)
    {
        const double left = width() - Margin - Side, total = map().height(), h = (total - 2 * Gap) / 3;
        const auto figure = [&](int i, const QString& title, const QString& value, const QString& detail) {
            const QRectF r(left, Header + i * (h + Gap), Side, h);
            panel(p, r);
            text(p, {r.left() + 16, r.top() + 9, r.width() - 32, 18}, title, 12, soft(), Qt::AlignLeft | Qt::AlignVCenter, QFont::DemiBold);
            text(p, {r.left() + 16, r.top() + 27, r.width() - 32, 38}, value, 30, value == QStringLiteral("—") ? soft() : ink(), Qt::AlignLeft | Qt::AlignVCenter, QFont::DemiBold);
            text(p, {r.left() + 16, r.bottom() - 27, r.width() - 32, 18}, detail, 12, soft());
            return QRectF(r.left() + 16, r.bottom() - 42, r.width() - 32, 8);
        };
        auto line = figure(0, QStringLiteral("ROOM LEFT"), picture_.room(), picture_.roomDetail());
        if (picture_.used >= 0) bar(p, line, glide(before_.used < 0 ? double(picture_.places - picture_.used) / double(picture_.places) : shareOf(before_.places - before_.used, before_.places),
                                                       double(picture_.places - picture_.used) / double(picture_.places)), motion::between(QColor(before_.color.isEmpty() ? picture_.color : before_.color), QColor(picture_.color), moved()));
        line = figure(1, QStringLiteral("REQUESTS IN THE LAST MINUTE"), picture_.requests < 0 ? QStringLiteral("—") : QStringLiteral("%L1").arg(picture_.requests), picture_.requestsDetail());
        if (picture_.requests >= 0 && picture_.usual > 0) {
            const double scale = 1.25 * double(qMax(picture_.requests, picture_.usual));
            const bool known = before_.requests >= 0 && before_.usual > 0;
            const double was = known ? 1.25 * double(qMax(before_.requests, before_.usual)) : scale;
            bar(p, line, glide(double(known ? before_.requests : picture_.requests) / was, double(picture_.requests) / scale), teal());
            const double mark = line.left() + line.width() * glide(double(known ? before_.usual : picture_.usual) / was, double(picture_.usual) / scale);
            p.setPen(QPen(ink(), 2));
            p.drawLine(QPointF(mark, line.top() - 5), QPointF(mark, line.bottom() + 5));
            text(p, {mark - 40, line.top() - 21, 80, 15}, QStringLiteral("usual"), 11, soft(), Qt::AlignCenter);
        }
        line = figure(2, QStringLiteral("LIGHT MINERS CONNECTED"), picture_.miners(), picture_.minersDetail());
        if (picture_.lightUsed >= 0) bar(p, line, glide(before_.lightUsed < 0 ? double(picture_.lightUsed) / double(picture_.lightPlaces) : shareOf(before_.lightUsed, before_.lightPlaces),
                                                            double(picture_.lightUsed) / double(picture_.lightPlaces)), amber());
    }

    void drawHealth(QPainter& p)
    {
        const double top = height() - Margin - Lamps, w = (width() - 2 * Margin - 2 * Gap) / 3;
        for (int i = 0; i < 3; ++i) {
            const QRectF r(Margin + i * (w + Gap), top, w, Lamps);
            panel(p, r);
            const auto item = picture_.health.value(i, {2, i == 0 ? QStringLiteral("Room on the nodes") : i == 1 ? QStringLiteral("Audits") : QStringLiteral("Nodes"), QStringLiteral("Not measured")});
            const QColor color = motion::between(lampColor(before_.health.value(i, item).level), lampColor(item.level), moved());
            const QPointF c(r.left() + 32, r.center().y());
            QColor back = color;
            back.setAlpha(38);
            p.setPen(QPen(color, 1.6));
            p.setBrush(back);
            p.drawEllipse(c, 15, 15);
            p.setPen(QPen(color, 2.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            p.setBrush(Qt::NoBrush);
            if (item.level == 0) p.drawPolyline(QPolygonF{{c.x() - 6, c.y() + .5}, {c.x() - 1.5, c.y() + 5}, {c.x() + 6.5, c.y() - 5}});
            else if (item.level == 1) { p.drawLine(QPointF(c.x(), c.y() - 7), QPointF(c.x(), c.y() + 1.5)); p.drawPoint(QPointF(c.x(), c.y() + 6.5)); }
            else p.drawLine(QPointF(c.x() - 5, c.y()), QPointF(c.x() + 5, c.y()));
            text(p, {r.left() + 58, r.top() + 15, r.width() - 68, 22}, item.title, 14, ink(), Qt::AlignLeft | Qt::AlignVCenter, QFont::DemiBold);
            text(p, {r.left() + 58, r.top() + 38, r.width() - 66, 28}, item.detail, 12, soft(), Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap);
        }
    }

    NetworkIndexPicture picture_;
    NetworkIndexPicture before_;
    QHash<QString, QPointF> cameFrom_;
    QList<Left> left_;
    qint64 age_{-1};
    bool seen_{}, unanswered_{};
    QPixmap still_; // the map without its dots, while they cross
    LiveFlow flow_{this};
    QHash<std::pair<qint64, qint64>, std::pair<qint64, qint64>> counted_;  // Core's peer id and connection time: bytes sent, received
    QElapsedTimer heard_;
    int ownLimit_{-1};
    QRegion crossed_;  // where the dots were drawn last
    motion::Motion change_{this};
};

class NetworkIndexDialog final : public QDialog {
public:
    explicit NetworkIndexDialog(QWidget* parent) : QDialog(parent)
    {
        setObjectName("pgn-network-index-details");
        setWindowTitle(QStringLiteral("Network"));
        // One ground for the picture and for the choice below it.
        setStyleSheet(QStringLiteral("QDialog#pgn-network-index-details,QDialog#pgn-network-index-details QWidget#pgn-light-miner-limit{background:#020f15;}"));
        auto* box = new QVBoxLayout(this);
        box->setContentsMargins(0, 0, 0, 0);
        view_ = new NetworkIndexView(this);
        box->addWidget(view_, 1);
        refresh_ = new QPushButton(QStringLiteral("Refresh"), view_);
        refresh_->setObjectName("pgn-network-index-refresh");
        refresh_->setToolTip(QStringLiteral("Ask the full nodes again now."));
        refresh_->setAutoDefault(false);
        dressRefreshButton(refresh_);
        connect(refresh_, &QPushButton::clicked, this, [this] { if (onRefresh) onRefresh(); });
        new LoadingOutline(refresh_, [this] { return reading && reading() ? QStringLiteral("Asking the nodes\u2026") : QString{}; });
        resize(960, 620);
        // The window lives while it is open: this computer's Core every second, the news of the other nodes as they come.
        live_.setInterval(1000);
        connect(&live_, &QTimer::timeout, this, [this] { live(); });
    }
    // Asks for a new index, and says whether one is on its way.
    std::function<void()> onRefresh;
    std::function<bool()> reading;
    // Core's getpeerinfo, on a full node only. Always answers, with an empty list when Core said nothing.
    std::function<void(std::function<void(QJsonArray)>)> readPeers;
    void setUnanswered(bool on) { view_->setUnanswered(on); }
    // On a full node only: the folder its engine reads the owner's choice from.
    void setLightMinerLimit(const QString& directory)
    {
        if (directory.isEmpty() || findChild<QWidget*>("pgn-light-miner-limit")) return;
        auto* row = new LightMinerLimitRow(directory, this);
        row->onChosen = [this](int most) { view_->setOwnLimit(most); };
        view_->setOwnLimit(row->most());
        layout()->addWidget(row);
        resize(width(), height() + 48);
    }
    void setNodeName(std::function<QString(const QString&)> name) { view_->nodeName = std::move(name); }
    void setOwnName(std::function<QString()> name) { view_->ownName = std::move(name); }
    void setPersons(std::function<QString(const QString&)> personOf, std::function<QString()> own) { view_->personOf = std::move(personOf); view_->ownPerson = std::move(own); }
    void present(const QJsonObject& index, qint64 receivedAgeMs)
    {
        const auto picture = networkIndexPicture(networkIndexShown(index, receivedAgeMs));
        setAccessibleName(QStringLiteral("Network, %1").arg(picture.word));
        setAccessibleDescription(picture.spoken());
        view_->present(picture, receivedAgeMs);
    }

protected:
    void showEvent(QShowEvent* event) override { QDialog::showEvent(event); turn_ = 0; live_.start(); live(); }
    void hideEvent(QHideEvent* event) override { live_.stop(); QDialog::hideEvent(event); }
    void resizeEvent(QResizeEvent* event) override
    {
        QDialog::resizeEvent(event);
        layout()->activate();
        refresh_->setGeometry(view_->width() - int(NetworkIndexView::Margin) - NetworkIndexView::RefreshWidth, 18, NetworkIndexView::RefreshWidth, 22);
    }

private:
    // The engine adds the announcements up every 15 seconds: its answer is asked every 10 on this computer, every 30 at
    // the full node of a Light Miner.
    void live()
    {
        if (isMinimized()) return;
        if (turn_ && turn_ % (readPeers ? 10 : 30) == 0 && onRefresh && !(reading && reading())) onRefresh();
        ++turn_;
        if (!readPeers || std::exchange(asked_, true)) return;
        readPeers([self = QPointer<NetworkIndexDialog>(this)](const QJsonArray& peers) {
            if (!self) return;
            self->asked_ = false;
            if (!peers.isEmpty()) self->view_->exchanged(peers);
        });
    }
    NetworkIndexView* view_{};
    QPushButton* refresh_{};
    QTimer live_;
    int turn_{};
    bool asked_{};
};

} // namespace pgn::ui
