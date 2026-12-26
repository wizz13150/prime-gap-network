#pragma once

// The peers of this node as a map (Beta 137, task PE): this node in the middle, the peers that connected to it on
// the left, the peers it connected to on the right, each one as far out as its latency. The shape and colour of a
// peer say its role, the ring around it how long it has been connected (a full ring is 24 hours), and its link what
// it exchanges with this node: as thick as the bytes, coloured by kind (Work, blocks, transactions…).
// Ideas taken from the best peer views: Bitcoin Core's peer table with its detail pane, Little Snitch's map of
// connections around the computer, and the radial node maps of block explorers.
// Everything comes from Core's getpeerinfo and getpgnworkpeers; nothing is guessed. A peer announces its Core
// build, not its Horizon version: the detail says so instead of inventing one.
//
// Movement (Alex, 24 Dec 2026, models 5A, 6A and 7A). Every two seconds two readings are compared:
//  - the bytes that were exchanged leave as packets, one per kind and direction, from the side that sent them. Their
//    order inside the two seconds is not known, so they leave together, and the line at the bottom gives the true total;
//  - a peer that is new connects from the edge, on the side that opened the connection; one that is gone lets go;
//  - a new block: each peer gets its check when a reading shows that it has the block too. Its road is not known. A block
//    is seen coming in only from a peer whose last_block says that it handed one over, and going out only to a peer that
//    was sent block data.
// The first reading, a reading after a pause, and another run of Core compare with nothing, so nothing moves.

#include "ui/motion_material.h"

#include <QColor>
#include <QDateTime>
#include <QFontMetricsF>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QSet>
#include <QStringList>
#include <QTimeZone>
#include <QWidget>
#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <iterator>
#include <limits>
#include <optional>
#include <tuple>
#include <utility>
#include <vector>

namespace pgn::ui {

// Byte counters come from Core and are only checked to be non-negative: sums saturate instead of overflowing.
inline qint64 peerAddBytes(qint64 a, qint64 b)
{
    constexpr auto most = std::numeric_limits<qint64>::max();
    return b > most - a ? most : a + b;
}

// Adaptive units, the same as the peer table's (kB = 1000 B).
inline QString peerBytesText(qint64 bytes)
{
    if (bytes < 1000) return QStringLiteral("%1 B").arg(bytes);
    static constexpr const char* units[]{"kB", "MB", "GB", "TB", "PB", "EB"};
    double scaled = double(bytes) / 1000.;
    size_t unit = 0;
    while (scaled >= 1000. && unit + 1 < std::size(units)) {
        scaled /= 1000.;
        ++unit;
    }
    return QStringLiteral("%1 %2").arg(scaled, 0, 'f', 1).arg(QString::fromLatin1(units[unit]));
}

inline QString peerDurationText(qint64 seconds)
{
    seconds = qMax<qint64>(0, seconds);
    if (seconds < 60) return QStringLiteral("%1 s").arg(seconds);
    if (seconds < 3600) return QStringLiteral("%1 min").arg(seconds / 60);
    if (seconds < 86400) return QStringLiteral("%1 h %2 min").arg(seconds / 3600).arg(seconds / 60 % 60);
    return QStringLiteral("%1 d %2 h").arg(seconds / 86400).arg(seconds / 3600 % 24);
}

// The wallet stylesheets name Segoe UI; text drawn by hand uses it too.
inline QFont peerUiFont(int pixels, bool strong = false)
{
    QFont font(QStringLiteral("Segoe UI"));
    font.setPixelSize(pixels);
    if (strong) font.setWeight(QFont::DemiBold);
    return font;
}

inline QString peerLatencyText(double ms)
{
    return ms < 10 ? QStringLiteral("%1 ms").arg(ms, 0, 'f', 1) : QStringLiteral("%1 ms").arg(std::lround(ms));
}

// ---- Roles ---------------------------------------------------------------------------------------------------------
// A full node runs PGN Core and exchanges Work (tickets, audit reports, votes) with this node; Core decides per ticket
// which full nodes audit, so "auditor" is a duty of a full node, not a separate kind of peer.
enum class PeerRole { FullNode, BlocksOnly, LightMiner, Probe, Other };
inline constexpr std::array AllPeerRoles{PeerRole::FullNode, PeerRole::BlocksOnly, PeerRole::LightMiner,
                                         PeerRole::Probe, PeerRole::Other};

inline QString peerRoleName(PeerRole role)
{
    switch (role) {
    case PeerRole::FullNode: return QStringLiteral("Full node");
    case PeerRole::BlocksOnly: return QStringLiteral("Full node (blocks only)");
    case PeerRole::LightMiner: return QStringLiteral("Light Miner");
    case PeerRole::Probe: return QStringLiteral("Short probe");
    case PeerRole::Other: break;
    }
    return QStringLiteral("Other client");
}

// "4 full nodes", "1 Light Miner": the summary counts.
inline QString peerRoleCount(PeerRole role, int count)
{
    const bool many = count != 1;
    switch (role) {
    case PeerRole::FullNode: return QStringLiteral("%1 full node%2").arg(count).arg(many ? "s" : "");
    case PeerRole::BlocksOnly: return QStringLiteral("%1 blocks only").arg(count);
    case PeerRole::LightMiner: return QStringLiteral("%1 Light Miner%2").arg(count).arg(many ? "s" : "");
    case PeerRole::Probe: return QStringLiteral("%1 short probe%2").arg(count).arg(many ? "s" : "");
    case PeerRole::Other: break;
    }
    return QStringLiteral("%1 other client%2").arg(count).arg(many ? "s" : "");
}

inline QString peerRoleSentence(PeerRole role)
{
    switch (role) {
    case PeerRole::FullNode:
        return QStringLiteral("Runs PGN Core and exchanges Work with this node: tickets, audit reports and votes. "
                              "Any full node can be chosen to audit a ticket.");
    case PeerRole::BlocksOnly:
        return QStringLiteral("Runs PGN Core but has not negotiated Work with this node: it relays blocks and headers only.");
    case PeerRole::LightMiner:
        return QStringLiteral("Mines without the chain: it takes its tickets and audits through this node's Work places.");
    case PeerRole::Probe:
        return QStringLiteral("A short connection Core opens to check an address or fetch addresses; it closes by itself.");
    case PeerRole::Other: break;
    }
    return QStringLiteral("A client that does not announce PGN Core or the Light Miner.");
}

inline QColor peerRoleColor(PeerRole role)
{
    switch (role) {
    case PeerRole::FullNode: return QColor(0xe8, 0xff, 0xfb);
    case PeerRole::BlocksOnly: return QColor(0x81, 0xae, 0xb7);
    case PeerRole::LightMiner: return QColor(0xff, 0xc6, 0x6b);
    case PeerRole::Probe:
    case PeerRole::Other: break;
    }
    return QColor(0x6f, 0x92, 0x96);
}

inline QString peerRoleGlyph(PeerRole role)
{
    switch (role) {
    case PeerRole::FullNode:
    case PeerRole::BlocksOnly: return QStringLiteral("●");
    case PeerRole::LightMiner: return QStringLiteral("◆");
    case PeerRole::Probe:
    case PeerRole::Other: break;
    }
    return QStringLiteral("○");
}

// ---- What a peer exchanges -----------------------------------------------------------------------------------------
// Core counts the bytes of every message type. PGN's own messages (pgnwork, pgnsocial) are counted by name when sent
// and under "*other*" when received, so Work and chat are one kind here.
inline constexpr int PeerExchangeKinds = 6;
struct PeerExchangeKind {
    const char* key;
    const char* name;
    const char* color;
    const char* meaning;
};
inline constexpr std::array<PeerExchangeKind, PeerExchangeKinds> PeerExchangeKindList{{
    {"work", "Work & chat", "#69efc5", "PGN's own messages: tickets, audits, votes, and the chat"},
    {"blocks", "Blocks", "#6ea8ff", "Blocks and headers"},
    {"transactions", "Transactions", "#b48cf2", "Transactions and their announcements"},
    {"addresses", "Addresses", "#f29cc2", "Addresses of other nodes"},
    {"upkeep", "Handshake & ping", "#6f9296", "Opening the connection and keeping it alive"},
    {"other", "Other", "#4f6f74", "Any other Core message"},
}};

inline int peerExchangeKind(const QString& message)
{
    static const QSet<QString> work{"*other*", "pgnwork", "pgnsocial"};
    static const QSet<QString> blocks{"block", "cmpctblock", "blocktxn", "getblocktxn", "headers", "getheaders",
                                      "getblocks", "sendheaders", "sendcmpct", "merkleblock"};
    static const QSet<QString> transactions{"tx", "inv", "getdata", "notfound", "mempool", "feefilter", "wtxidrelay",
                                            "sendtxrcncl"};
    static const QSet<QString> addresses{"addr", "addrv2", "getaddr", "sendaddrv2"};
    static const QSet<QString> upkeep{"version", "verack", "ping", "pong"};
    if (work.contains(message)) return 0;
    if (blocks.contains(message)) return 1;
    if (transactions.contains(message)) return 2;
    if (addresses.contains(message)) return 3;
    if (upkeep.contains(message)) return 4;
    return 5;
}

using PeerExchangeBytes = std::array<qint64, PeerExchangeKinds>;

// ---- One peer, as read from Core -----------------------------------------------------------------------------------
struct PeerFacts {
    qint64 id{-1};
    bool inbound{};
    QString address, network, subversion, clientName, clientVersion, connectionType, transport;
    qint64 connectedAt{}, sent{}, received{};
    std::optional<double> pingMs, bestPingMs;
    qint64 protocol{-1}, commonBlock{-1}, announcedHeight{-1};
    // The highest block this peer has. What Core counts in common can stay behind for hours while its blocks do arrive.
    qint64 reached() const { return commonBlock < 0 ? -1 : std::max(commonBlock, announcedHeight); }
    qint64 lastBlockAt{}, blockBytesSent{}; // when this peer last handed over a new block; block data sent to it
    bool syncing{};
    bool workNegotiated{}, workKnown{}; // workKnown: getpgnworkpeers was read
    qint64 workSent{};
    PeerRole role{PeerRole::Other};
    PeerExchangeBytes sentBy{}, receivedBy{};
    qint64 exchanged() const { return peerAddBytes(sent, received); }
};

inline std::optional<double> peerMilliseconds(const QJsonValue& seconds)
{
    if (!seconds.isDouble() || !std::isfinite(seconds.toDouble()) || seconds.toDouble() < 0 || seconds.toDouble() > 3600)
        return std::nullopt;
    return seconds.toDouble() * 1000.;
}

// The peer object has already been checked by the view (id, addr, subver, inbound, conntime, byte counters); every
// other field is optional and taken only when it has the expected type.
inline PeerFacts peerFacts(const QJsonObject& p, const QSet<qint64>* workPeers)
{
    PeerFacts f;
    f.id = p.value("id").toInteger(-1);
    f.inbound = p.value("inbound").toBool();
    f.address = p.value("addr").toString();
    f.network = p.value("network").toString().left(32);
    f.subversion = p.value("subver").toString();
    f.connectionType = p.value("connection_type").toString().left(32);
    f.transport = p.value("transport_protocol_type").toString().left(16);
    f.connectedAt = p.value("conntime").toInteger();
    f.sent = p.value("bytessent").toInteger();
    f.received = p.value("bytesrecv").toInteger();
    f.pingMs = peerMilliseconds(p.value("pingtime"));
    f.bestPingMs = peerMilliseconds(p.value("minping"));
    if (p.value("version").isDouble()) f.protocol = p.value("version").toInteger(-1);
    if (p.value("synced_blocks").isDouble()) f.commonBlock = p.value("synced_blocks").toInteger(-1);
    if (p.value("pgn_announced_height").isDouble()) f.announcedHeight = p.value("pgn_announced_height").toInteger(-1);
    f.syncing = p.value("pgn_syncing").toBool();
    f.lastBlockAt = qMax<qint64>(0, p.value("last_block").toInteger(0));
    // "/PGN-Core:2026.11.23.34/" → PGN-Core, 2026.11.23.34. Comments in brackets are left out of the name.
    auto agent = f.subversion.section(u'/', 1, 1);
    f.clientName = agent.section(u':', 0, 0).section(u'(', 0, 0).trimmed().left(64);
    f.clientVersion = agent.section(u':', 1).section(u'(', 0, 0).trimmed().left(64);
    const auto add = [](PeerExchangeBytes& into, const QJsonValue& value) {
        const auto counts = value.toObject();
        for (auto it = counts.begin(); it != counts.end(); ++it) {
            const auto bytes = it.value().toInteger(-1);
            if (bytes > 0) { auto& kind = into[size_t(peerExchangeKind(it.key()))]; kind = peerAddBytes(kind, bytes); }
        }
    };
    add(f.sentBy, p.value("bytessent_per_msg"));
    add(f.receivedBy, p.value("bytesrecv_per_msg"));
    f.workSent = qMax<qint64>(0, p.value("bytessent_per_msg").toObject().value("pgnwork").toInteger(0));
    for (const auto* message : {"block", "cmpctblock", "blocktxn"})
        f.blockBytesSent = peerAddBytes(f.blockBytesSent, qMax<qint64>(0, p.value("bytessent_per_msg").toObject().value(QLatin1String(message)).toInteger(0)));
    f.workKnown = workPeers != nullptr;
    f.workNegotiated = workPeers ? workPeers->contains(f.id) : f.workSent > 0;
    if (f.clientName == QStringLiteral("PGN Light Miner")) f.role = PeerRole::LightMiner;
    else if (f.connectionType == QStringLiteral("feeler") || f.connectionType == QStringLiteral("addr-fetch")) f.role = PeerRole::Probe;
    else if (f.clientName == QStringLiteral("PGN-Core"))
        f.role = f.workNegotiated ? PeerRole::FullNode : PeerRole::BlocksOnly;
    return f;
}

inline QString peerClientText(const PeerFacts& f)
{
    if (f.clientName.isEmpty()) return f.subversion.isEmpty() ? QStringLiteral("Not announced") : f.subversion;
    const auto name = f.clientName == QStringLiteral("PGN-Core") ? QStringLiteral("PGN Core") : f.clientName;
    return f.clientVersion.isEmpty() ? name : name + u' ' + f.clientVersion;
}

inline QString peerHorizonText(const PeerFacts& f)
{
    if (f.role == PeerRole::LightMiner)
        return f.clientVersion.isEmpty() ? QStringLiteral("Light Miner") : QStringLiteral("Light Miner, protocol %1").arg(f.clientVersion);
    if (f.clientName == QStringLiteral("PGN-Core"))
        return QStringLiteral("Not announced: a peer announces its Core build only");
    return QStringLiteral("Not announced");
}

inline QString peerConnectionText(const PeerFacts& f)
{
    static const QHash<QString, QString> names{
        {"outbound-full-relay", "Full relay"}, {"block-relay-only", "Blocks only"}, {"manual", "Added by hand (addnode)"},
        {"inbound", "Inbound"}, {"feeler", "Feeler, a short address check"}, {"addr-fetch", "Address fetch, short"}};
    auto text = names.value(f.connectionType, f.connectionType.isEmpty() ? QStringLiteral("Not reported") : f.connectionType);
    if (f.transport == QStringLiteral("v2")) text += QStringLiteral(" · encrypted (v2)");
    else if (f.transport == QStringLiteral("v1")) text += QStringLiteral(" · unencrypted (v1)");
    return text;
}

// ---- The map --------------------------------------------------------------------------------------------------------
class PeerMapWidget final : public QWidget {
public:
    explicit PeerMapWidget(QWidget* parent = nullptr) : QWidget(parent)
    {
        setObjectName(QStringLiteral("pgn-peers-map"));
        setMouseTracking(true);
        setFocusPolicy(Qt::StrongFocus);
        setMinimumSize(420, 320);
        setAccessibleName(QStringLiteral("Map of connected peers"));
        read_.onStep = [this] { step(); };
        read_.onDone = [this] {
            scene_ = {};
            sceneShown_.clear();
            if (auto next = std::exchange(next_, std::nullopt)) setPeers(std::move(next->first), next->second, true);
        };
        glide_.onStep = [this] {
            const int frame = glide_.moving() ? int(glide_.at() * (glideDelay_ + GlideMs) * ImagesPerSecond / 1000) : -1;
            if (std::exchange(glideFrame_, frame) != frame || frame < 0) update(gliding());
        };
        glide_.onDone = [this] { settle(); followLayout(); emitFocus(); };
    }
    // Called with the peer to describe (hovered first, then selected), or -1 for the summary.
    std::function<void(qint64)> onFocusChanged;
    std::function<void(qint64)> onSelected;

    // `reading`: these facts were just read from Core, two seconds after the ones before. Without it (another clock,
    // the Work list alone) the same reading is drawn again.
    void setPeers(std::vector<PeerFacts> peers, qint64 now, bool reading = false)
    {
        // Someone comes or leaves: that is seen to its end, and a reading of the same peers follows it.
        next_.reset();
        if (reading && read_.moving() && (!arrived_.isEmpty() || !gone_.empty())
            && std::ranges::is_permutation(peers, peers_, {}, &PeerFacts::id, &PeerFacts::id)) {
            next_.emplace(std::move(peers), now);
            return;
        }
        QHash<qint64, QPointF> drawnAt;
        for (const auto& placed : placed_) drawnAt.insert(peers_[placed.index].id, drawn(placed));
        glide_.finish();
        const auto was = std::exchange(peers_, std::move(peers));
        const auto before = std::exchange(now_, now);
        const int moves = reading ? compare(was, before, drawnAt) : 0;
        const auto known = [&](qint64 id) { return std::any_of(peers_.begin(), peers_.end(), [&](const auto& p) { return p.id == id; }); };
        if (selected_ >= 0 && !known(selected_)) selected_ = -1;
        relayout();
        if (reading) {
            glideFrom(drawnAt);
            frame_ = -1;
            painted_ = {};
            read_.play(moves, QEasingCurve::Linear);
        }
        followLayout();
        emitFocus();
        releaseGlide();
    }
    // One reading is one movement (in milliseconds, linear); the peers that make room have their own.
    motion::Motion& readingMotion() { return read_; }
    motion::Motion& glideMotion() { return glide_; }
    int readingMs() const { return readMs_; }
    int movingPackets() const { return int(packets_.size()); }
    void setHiddenRoles(const QSet<int>& hidden)
    {
        hidden_ = hidden;
        relayout();
        followLayout();
        emitFocus();
    }
    const QSet<int>& hiddenRoles() const { return hidden_; }
    qint64 hoveredPeer() const { return hovered_; }
    qint64 selectedPeer() const { return selected_; }
    qint64 focusedPeer() const { return hovered_ >= 0 ? hovered_ : selected_; }
    int shownPeers() const { return int(placed_.size()); }
    void setSelectedPeer(qint64 id)
    {
        if (id >= 0 && !placedFor(id)) id = -1;
        if (id == selected_) return;
        selected_ = id;
        update();
        emitFocus();
    }
    // Where a peer is drawn, for tests and captures; a null point when it is not on the map.
    QPointF peerCenter(qint64 id) const
    {
        const auto* placed = placedFor(id);
        return placed ? drawn(*placed) : QPointF{};
    }
    QPointF mapCenter() const { return center_; }

protected:
    void resizeEvent(QResizeEvent* event) override
    {
        QWidget::resizeEvent(event);
        relayout();
    }
    void mouseMoveEvent(QMouseEvent* event) override
    {
        mouse_ = event->position();
        const auto id = peerAt(*mouse_);
        setCursor(id >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
        if (id != hovered_) {
            hovered_ = id;
            update();
            emitFocus();
            releaseGlide();
        }
        QWidget::mouseMoveEvent(event);
    }
    void leaveEvent(QEvent* event) override
    {
        mouse_.reset();
        if (hovered_ >= 0) {
            hovered_ = -1;
            update();
            emitFocus();
            releaseGlide();
        }
        QWidget::leaveEvent(event);
    }
    void mousePressEvent(QMouseEvent* event) override
    {
        if (event->button() == Qt::LeftButton) {
            const auto id = peerAt(event->position());
            select(id >= 0 && id == selected_ ? -1 : id);
        }
        QWidget::mousePressEvent(event);
    }
    void keyPressEvent(QKeyEvent* event) override
    {
        if (placed_.empty()) return QWidget::keyPressEvent(event);
        const bool next = event->key() == Qt::Key_Right || event->key() == Qt::Key_Down;
        const bool previous = event->key() == Qt::Key_Left || event->key() == Qt::Key_Up;
        if (next || previous) {
            int at = -1;
            for (size_t i = 0; i < placed_.size(); ++i)
                if (peers_[placed_[i].index].id == selected_) at = int(i);
            const int count = int(placed_.size());
            at = at < 0 ? (next ? 0 : count - 1) : (at + (next ? 1 : count - 1)) % count;
            select(peers_[placed_[size_t(at)].index].id);
            return;
        }
        if (event->key() == Qt::Key_Escape && selected_ >= 0) {
            select(-1);
            return;
        }
        QWidget::keyPressEvent(event);
    }

    void paintEvent(QPaintEvent* event) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const double ms = read_.moving() ? read_.at() * readMs_ : 1e9;
        const bool crowd = !showLabels_;
        if (!read_.moving() || (!crowd && !onlyPackets())) return drawMap(p, ms);
        // What does not move is drawn once for the whole movement: the packets run over that picture. In a crowd it is the
        // whole map; otherwise this node and the peers are drawn again where they changed.
        const QString shown = QStringLiteral("%1 %2 %3 %4 %5x%6 %7").arg(layouts_).arg(hovered_).arg(selected_).arg(hasFocus()).arg(width()).arg(height()).arg(devicePixelRatioF());
        if (shown != sceneShown_) {
            scene_ = QPixmap(size() * devicePixelRatioF());
            scene_.setDevicePixelRatio(devicePixelRatioF());
            scene_.fill(Qt::transparent);
            QPainter once(&scene_);
            once.setRenderHint(QPainter::Antialiasing);
            drawMap(once, 1e9, crowd ? Part::Crowd : Part::Still);
            sceneShown_ = shown;
        }
        p.drawPixmap(0, 0, scene_);
        if (crowd) {
            drawWords(p, ms, Part::Moving, event->region());
            drawTotals(p, peerUiFont(11));
            drawPackets(p, ms);
        } else drawMap(p, ms, Part::Moving, event->region());
    }

private:
    enum class Part { All, Still, Moving, Crowd };
    // The whole map, or one of its layers (Crowd: everything but the words); `seen` is the area painted now: what lies outside is not drawn.
    void drawMap(QPainter& p, double ms, Part part = Part::All, const QRegion& seen = {})
    {
        const auto focus = focusedPeer();
        if (part != Part::Moving) drawRings(p);
        if (part != Part::Still && part != Part::Crowd) drawWords(p, ms, part, seen);
        drawRest(p, ms, part, seen, focus);
    }
    // The words are always drawn on the screen itself: through a picture their edges would be smoothed another way.
    void drawWords(QPainter& p, double ms, Part part, const QRegion& seen)
    {
        const auto hidden = [&](const QRectF& area) { return part == Part::Moving && !seen.intersects(area.toAlignedRect()); };
        if (!hidden(QRectF(0, 0, width(), 44))) drawTitles(p, ms);
        const QColor quiet(0x6f, 0x92, 0x96);
        p.setFont(peerUiFont(11));
        p.setPen(quiet);
        for (const auto& [ping, label] : {std::pair{10., "10 ms"}, std::pair{100., "100 ms"}, std::pair{1000., "1 s"}}) {
            const QRectF box(center_.x() - 40, center_.y() - radiusFor(ping) - 15, 80, 14);
            if (!hidden(box)) p.drawText(box, Qt::AlignCenter, QString::fromLatin1(label));
        }
        const QRectF outside(center_.x() - 60, center_.y() + outer_ + 2, 120, 14);
        if (anyUnmeasured_ && !hidden(outside)) p.drawText(outside, Qt::AlignCenter, QStringLiteral("latency not measured"));
    }
    void drawTitles(QPainter& p, double ms)
    {
        const QColor quiet(0x6f, 0x92, 0x96), secondary(0x9f, 0xc4, 0xc4);
        const QFont small = peerUiFont(11);
        QFont caption = peerUiFont(11, true);
        caption.setLetterSpacing(QFont::AbsoluteSpacing, 1);

        // The two halves, named at the top.
        int inbound = 0, outbound = 0;
        for (const auto& placed : placed_) (peers_[placed.index].inbound ? inbound : outbound)++;
        p.setFont(caption);
        p.setPen(secondary);
        const QRectF top(14, 10, width() - 28, 16);
        const double counted = motion::part(ms, 0, 360);
        if (counted < 1 && (inbound != inboundBefore_ || outbound != outboundBefore_)) {
            const auto count = [&](bool right, const QString& name, int from, int to) {
                const QFontMetricsF metrics(p.font());
                const double x = right ? top.right() - metrics.horizontalAdvance(name + QString::number(to)) : top.left();
                p.setPen(secondary);
                p.drawText(QRectF(x, top.top(), top.width(), top.height()), Qt::AlignLeft | Qt::AlignVCenter, name);
                motion::rollText(p, QRectF(x + metrics.horizontalAdvance(name), top.top(), 40, top.height()), QString::number(from), QString::number(to), counted, secondary);
            };
            count(false, QStringLiteral("INBOUND · "), inboundBefore_, inbound);
            count(true, QStringLiteral("OUTBOUND · "), outboundBefore_, outbound);
        } else {
            p.drawText(top, Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("INBOUND · %1").arg(inbound));
            p.drawText(top, Qt::AlignRight | Qt::AlignVCenter, QStringLiteral("OUTBOUND · %1").arg(outbound));
        }
        p.setFont(small);
        p.setPen(quiet);
        const QRectF under(14, 27, width() - 28, 14);
        p.drawText(under, Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("they connected to this node"));
        p.drawText(under, Qt::AlignRight | Qt::AlignVCenter, QStringLiteral("this node connected to them"));
    }
    // Latency rings: the closer, the faster.
    void drawRings(QPainter& p) const
    {
        const QColor line(0x17, 0x43, 0x4d);
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(line, 1, Qt::DashLine));
        for (const double ping : {10., 100., 1000.}) p.drawEllipse(center_, radiusFor(ping), radiusFor(ping));
        if (!anyUnmeasured_) return;
        p.setPen(QPen(line, 1, Qt::DotLine));
        p.drawEllipse(center_, outer_, outer_);
    }
    void drawRest(QPainter& p, double ms, Part part, const QRegion& seen, qint64 focus)
    {
        const QColor quiet(0x6f, 0x92, 0x96), secondary(0x9f, 0xc4, 0xc4), line(0x17, 0x43, 0x4d), mint(0x69, 0xef, 0xc5);
        const QFont small = peerUiFont(11);
        const auto hidden = [&](const QRectF& area) { return part == Part::Moving && !seen.intersects(area.toAlignedRect()); };
        // Links first, so that every peer is drawn over them.
        for (const auto& placed : placed_) {
            const auto& peer = peers_[placed.index];
            const bool dim = focus >= 0 && peer.id != focus, carries = carrying_.contains(peer.id);
            // Under its packets a link steps back; at rest it is what it was. The still layer has it at its faintest, and
            // while it steps back or returns the rest of its strength is laid over that.
            double behind = carries ? 1 - .6 * motion::part(ms, 0, 200) * (1 - motion::part(ms, readMs_ - 300, readMs_)) : 1.;
            if (part == Part::Still && carries) behind = .4;
            if (part == Part::Moving) behind = carries ? (behind - .4) / .6 : 0;
            if (behind <= .001) continue;
            if (ms < ArrivalMs && arrived_.contains(peer.id)) drawHandshake(p, peer, drawn(placed), placed.radius, dim, ms);
            else drawLink(p, peer, drawn(placed), placed.radius, dim, behind);
        }
        for (const auto& gone : gone_) {
            if (ms >= 520) break;
            const double u = motion::soft(ms / 520);  // it breaks in the middle and each end goes home
            drawLink(p, gone.peer, gone.at, gone.radius, false, 1 - u, .5 * (1 - u), .5 + .5 * u);
        }
        if (part == Part::Still) return;
        const double received = drawPackets(p, ms);

        // This node.
        double handshake = 0; // when the first message of a new peer reaches this node
        if (ms < ArrivalMs)
            for (const auto& peer : peers_)
                if (arrived_.contains(peer.id)) handshake = std::max(handshake, .7 * motion::bump(ms, peer.inbound ? 1580 : 2030, peer.inbound ? 2000 : 2450));
        const double block = blockArrived_ >= 0 ? motion::bump(ms, blockArrived_, blockArrived_ + 900) : 0;
        const double lit = std::max({received * .6, handshake, block});
        const QColor blockBlue = blockColor();
        const QColor light = block > 0 ? blockBlue : mint;
        motion::drawGlow(p, center_, CoreRadius + 30, light, lit * .7);
        if (blockArrived_ >= 0) for (const double late : {0., 190.}) material::ripple(p, center_, CoreRadius, CoreRadius + 30, blockBlue, (ms - blockArrived_ - late) / 700, 2.2);
        QRadialGradient glass(center_ - QPointF(CoreRadius * .3, CoreRadius * .55), CoreRadius * 1.7);
        glass.setColorAt(0, motion::between(QColor("#185059"), light, .3 * lit));
        glass.setColorAt(.5, motion::between(QColor("#0a2830"), light, .12 * lit));
        glass.setColorAt(1, QColor("#05161c"));
        p.setPen(QPen(motion::between(mint, light, block), 2 + lit));
        p.setBrush(glass);
        p.drawEllipse(center_, CoreRadius, CoreRadius);
        p.setPen(QPen(QColor(242, 255, 251, 46), 1.2, Qt::SolidLine, Qt::RoundCap));
        p.drawArc(QRectF(center_.x() - CoreRadius + 4, center_.y() - CoreRadius + 4, 2 * CoreRadius - 8, 2 * CoreRadius - 8), 50 * 16, 80 * 16);
        p.setFont(peerUiFont(12, true));
        p.setPen(QColor(0xe8, 0xff, 0xfb));
        p.drawText(QRectF(center_.x() - CoreRadius, center_.y() - 15, 2 * CoreRadius, 16), Qt::AlignCenter, QStringLiteral("This"));
        p.drawText(QRectF(center_.x() - CoreRadius, center_.y() - 1, 2 * CoreRadius, 16), Qt::AlignCenter, QStringLiteral("node"));
        if (placed_.empty()) {
            p.setFont(peerUiFont(13));
            p.setPen(secondary);
            p.drawText(QRectF(0, center_.y() + CoreRadius + 12, width(), 20), Qt::AlignHCenter | Qt::AlignTop,
                       peers_.empty() ? QStringLiteral("No peer is connected") : QStringLiteral("Every connected peer is hidden by the legend"));
        }

        // The peers, their time connected, and their names.
        for (const auto& placed : placed_) {
            const auto& peer = peers_[placed.index];
            const bool focused = peer.id == focus, dim = focus >= 0 && !focused, chosen = peer.id == selected_;
            const bool arriving = ms < ArrivalMs && arrived_.contains(peer.id);
            double pulse = 0;
            for (const auto& packet : packets_)
                if (packet.peer == peer.id) pulse = std::max(pulse, packet.in ? motion::bump(ms, packet.from - 120, packet.from + 260)
                                                                              : motion::bump(ms, packet.from + PacketMs - 100, packet.from + PacketMs + 280));
            const double still = placed.radius + (focused ? 2.5 : 0), r = still * (1 + .16 * pulse);
            QPointF at = drawn(placed);
            if (hidden(QRectF(at.x() - 140, at.y() - 30, 280, 60))) continue;
            if (arriving) {
                const double come = motion::eased(motion::standard(), motion::part(ms, 0, 900));
                at += QPointF(peer.inbound ? -120 : 120, 14) * (1 - come);
                p.setOpacity(motion::part(ms, 0, 400));
            }
            // The ring of time connected: a full ring is 24 hours or more.
            const double age = double(qMax<qint64>(0, now_ - peer.connectedAt));
            const double turn = std::min(1., age / 86400.);
            const QRectF ring(at.x() - r - 4, at.y() - r - 4, 2 * (r + 4), 2 * (r + 4));
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(withAlpha(line, dim ? 120 : 255), 2));
            p.drawEllipse(ring);
            if (turn > 0) {
                p.setPen(QPen(withAlpha(secondary, dim ? 90 : 230), 2, Qt::SolidLine, Qt::FlatCap));
                p.drawArc(ring, 90 * 16, -int(std::lround(turn * 360 * 16)));
            }
            if (arriving && ms < FormMs + 420) {
                // Empty until the handshake is over, then it takes its shape.
                p.setPen(QPen(peerRoleColor(peer.role), 2));
                p.setBrush(QColor(0x06, 0x1b, 0x22));
                p.drawEllipse(at, r, r);
                p.setOpacity(motion::part(ms, FormMs, FormMs + 420));
                drawPeer(p, peer.role, at, r, dim, focused || chosen);
                p.setOpacity(motion::part(ms, 0, 400));
            } else drawPeer(p, peer.role, at, r, dim, focused || chosen);
            if (arriving && ms > FormMs) {
                for (const double late : {0., 160.}) material::ripple(p, at, r + 4, r + 24, peerRoleColor(peer.role), (ms - FormMs - late) / (ArrivalMs - FormMs - 160), 2);
            }
            if (showLabels_ || focused || chosen) {
                p.setFont(small);
                p.setPen(dim ? withAlpha(secondary, 110) : (focused ? QColor(0xe8, 0xff, 0xfb) : secondary));
                const auto text = QStringLiteral("#%1 · %2").arg(peer.id).arg(peer.pingMs ? peerLatencyText(*peer.pingMs) : QStringLiteral("—"));
                const double gap = still + 8;
                const QRectF box = peer.inbound ? QRectF(at.x() - gap - 110, at.y() - 8, 110, 16)
                                                : QRectF(at.x() + gap, at.y() - 8, 110, 16);
                p.drawText(box, (peer.inbound ? Qt::AlignRight : Qt::AlignLeft) | Qt::AlignVCenter, text);
            }
            p.setOpacity(1);
            if (const double shown = checkShown(peer.id, ms); shown > 0) {
                // This peer has the block too: read from Core, not guessed.
                const double side = peer.inbound ? -1 : 1, opacity = dim ? .45 : 1.;
                const QPointF mark = at + (showLabels_ ? QPointF(side * 24, 17) : QPointF(side * (r + 11), 0));
                motion::drawCheck(p, mark, .85, shown, motion::faded(blockBlue, opacity));
                if (showLabels_) {
                    p.setFont(small);
                    p.setPen(motion::faded(blockBlue, shown * opacity));
                    p.drawText(QRectF(peer.inbound ? mark.x() - 90 : mark.x() + 10, mark.y() - 8, 80, 16),
                               (peer.inbound ? Qt::AlignRight : Qt::AlignLeft) | Qt::AlignVCenter, QString::number(block_));
                }
            }
        }
        for (const auto& gone : gone_) {
            if (ms >= DepartureMs) break;
            const double u = motion::part(ms, 200, 700), left = u * (1 - motion::soft(motion::part(ms, 1800, DepartureMs)));
            const double side = gone.peer.inbound ? -1 : 1;
            const QPointF at = gone.at + QPointF(side * 10 * u, 0);
            p.setOpacity(1 - u);
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(line, 2));
            p.drawEllipse(at, gone.radius + 4, gone.radius + 4);
            drawPeer(p, gone.peer.role, at, gone.radius, false, false);
            p.setOpacity(left);
            QPen empty(quiet, 1.3, Qt::CustomDashLine);
            empty.setDashPattern({2, 3});
            p.setPen(empty);
            p.setBrush(Qt::NoBrush);
            p.drawEllipse(gone.at + QPointF(side * 10, 0), 12, 12);
            p.setFont(small);
            p.setPen(secondary);
            const auto text = QStringLiteral("#%1 left · connected %2").arg(gone.peer.id).arg(peerDurationText(gone.lasted));
            p.drawText(QRectF(std::clamp(gone.at.x() + side * 10 - 110, 4., std::max(4., width() - 224.)), gone.at.y() + 16, 220, 16), Qt::AlignCenter, text);
            p.setOpacity(1);
        }
        if (part != Part::Crowd && !hidden(QRectF(0, height() - 40, width(), 40))) drawTotals(p, small);
        if (hasFocus() && selected_ < 0 && !placed_.empty()) {
            p.setPen(QPen(withAlpha(mint, 120), 1, Qt::DotLine));
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(rect().adjusted(2, 2, -3, -3), 6, 6);
        }
    }

    static constexpr double CoreRadius = 30;
    static constexpr double Pi = 3.14159265358979323846;
    struct Placed {
        size_t index;
        QPointF at;
        double radius;
        QPointF from; // where it was drawn before the peers around it changed
    };

    static constexpr int ImagesPerSecond = 24;
    static constexpr int PacketMs = 900, CubeMs = 800, ArrivalMs = 3500, FormMs = 2600, DepartureMs = 2500, GlideMs = 900, GlideAfterDepartureMs = 800;
    static constexpr size_t MostPackets = 40; // the heaviest ones: a crowded map stays light, and the total stays true
    struct Packet { qint64 peer; size_t kind; bool in; qint64 bytes; int from; };
    struct Cube { qint64 peer; bool in; int from; };
    struct Gone { PeerFacts peer; QPointF at; double radius; qint64 lasted; };

    // ---- What changed between two readings ----
    // How long the movement lasts; 0 when nothing moves.
    int compare(const std::vector<PeerFacts>& was, qint64 before, const QHash<qint64, QPointF>& drawnAt)
    {
        packets_.clear(); cubes_.clear(); gone_.clear(); arrived_.clear(); carrying_.clear(); newChecks_.clear();
        blockArrived_ = -1;
        inboundBefore_ = outboundBefore_ = 0;
        for (const auto& placed : placed_) (was[placed.index].inbound ? inboundBefore_ : outboundBefore_)++;
        QHash<qint64, const PeerFacts*> old;
        for (const auto& peer : was) old.insert(peer.id, &peer);
        // The same number after a restart of Core is another connection.
        const auto same = [&](const PeerFacts& peer) {
            const auto* found = old.value(peer.id);
            return found && found->connectedAt == peer.connectedAt ? found : nullptr;
        };
        const auto kept = std::count_if(peers_.begin(), peers_.end(), [&](const auto& peer) { return same(peer) != nullptr; });
        const auto pause = now_ - before;
        const bool comparable = haveReading_ && pause >= 0 && pause <= 30 && (kept > 0 || was.empty() || peers_.empty());
        const bool first = !std::exchange(haveReading_, true) || (kept == 0 && !was.empty());
        received_ = sent_ = 0;
        elapsed_ = first ? -1 : pause;
        for (const auto& peer : peers_)
            if (const auto* past = same(peer)) {
                received_ = peerAddBytes(received_, qMax<qint64>(0, peer.received - past->received));
                sent_ = peerAddBytes(sent_, qMax<qint64>(0, peer.sent - past->sent));
            }
        qint64 height = -1;
        // The block this node holds too: one that a peer only announces starts nothing before it is here.
        for (const auto& peer : peers_) height = std::max(height, peer.commonBlock);
        const bool newBlock = comparable && commonHeight_ >= 0 && height > commonHeight_;
        // The highest one told: a peer that leaves with it does not make it news again.
        commonHeight_ = comparable ? std::max(commonHeight_, height) : height;
        if (!comparable) { block_ = -1; return 0; }

        int end = 0;
        QSet<qint64> hasBefore;
        if (newBlock) block_ = height;
        else if (block_ >= 0 && (height != block_ || now_ - checkedAt_ > 60)) block_ = -1;
        else if (block_ >= 0) for (const auto& peer : was) if (peer.reached() >= block_) hasBefore.insert(peer.id);
        // More than 20 peers on a side: they take their place at once, as before; only the packets move.
        const auto inbound = std::count_if(peers_.begin(), peers_.end(), [](const auto& peer) { return peer.inbound; });
        const bool crowd = std::max<qint64>(inbound, qint64(peers_.size()) - inbound) > 20;
        QSet<qint64> given, handed;
        if (block_ >= 0) {
            if (newBlock) {
                for (const auto& peer : peers_) if (const auto* past = same(peer); past && peer.lastBlockAt > past->lastBlockAt) {
                    cubes_.push_back({peer.id, true, 0});
                    given.insert(peer.id);
                }
                blockArrived_ = given.isEmpty() ? 0 : CubeMs - 50;
                end = blockArrived_ + 900;
            }
            int turn = 0;
            for (const auto& peer : peers_) {
                if (peer.reached() < block_ || hasBefore.contains(peer.id)) continue;
                const auto* past = same(peer);
                const bool fromHere = past && !given.contains(peer.id) && peer.blockBytesSent > past->blockBytesSent;
                const int leaves = (newBlock ? blockArrived_ + 250 : 0) + std::min(turn, 6) * 120;
                if (fromHere) { cubes_.push_back({peer.id, false, leaves}); handed.insert(peer.id); }
                newChecks_.insert(peer.id, given.contains(peer.id) ? 0 : leaves + (fromHere ? CubeMs - 100 : 0));
                end = std::max(end, newChecks_.value(peer.id) + 300);
                checkedAt_ = now_;
                ++turn;
            }
        }
        for (const auto& peer : peers_) {
            const auto* past = same(peer);
            if (!past) {
                if (!crowd) { arrived_.insert(peer.id); end = std::max(end, int(ArrivalMs)); }
                continue;
            }
            for (size_t kind = 0; kind < size_t(PeerExchangeKinds); ++kind) {
                const auto in = peer.receivedBy[kind] - past->receivedBy[kind], out = peer.sentBy[kind] - past->sentBy[kind];
                if (in > 0 && !(kind == 1 && given.contains(peer.id))) packets_.push_back({peer.id, kind, true, in, 0});
                if (out > 0 && !(kind == 1 && handed.contains(peer.id))) packets_.push_back({peer.id, kind, false, out, 0});
            }
        }
        if (packets_.size() > MostPackets) {
            std::nth_element(packets_.begin(), packets_.begin() + MostPackets, packets_.end(), [](const auto& a, const auto& b) { return a.bytes > b.bytes; });
            packets_.resize(MostPackets);
        }
        const double step = packets_.size() > 1 ? std::min(100., 600. / double(packets_.size() - 1)) : 0;
        for (size_t i = 0; i < packets_.size(); ++i) {
            packets_[i].from = int(step * double(i));
            carrying_.insert(packets_[i].peer);
            end = std::max(end, packets_[i].from + PacketMs + 320);
        }
        QSet<qint64> now;
        for (const auto& peer : peers_) if (same(peer)) now.insert(peer.id);
        for (const auto& peer : was)
            if (!crowd && !now.contains(peer.id) && drawnAt.contains(peer.id)) {
                gone_.push_back({peer, drawnAt.value(peer.id), nodeRadius_, now_ - peer.connectedAt});
                end = std::max(end, int(DepartureMs));
            }
        readMs_ = std::max(1, end);
        return end;
    }
    // The usual reading: some bytes were exchanged, and nobody came, left or got a block.
    bool onlyPackets() const { return arrived_.isEmpty() && gone_.empty() && cubes_.empty() && newChecks_.isEmpty() && blockArrived_ < 0 && !glide_.moving() && !waiting_; }
    // A few images a second, as in a film: the whole window is put together again for each one.
    void step()
    {
        const double ms = read_.moving() ? read_.at() * readMs_ : 1e9;
        const int frame = read_.moving() ? int(ms * ImagesPerSecond / 1000) : -1;
        if (read_.moving() && frame == frame_) return;
        frame_ = frame;
        if (!onlyPackets()) { painted_ = {}; return update(moving()); }
        // Where the packets are now, and where they were.
        const auto now = packetsAt(ms);
        update(now | std::exchange(painted_, now));
    }
    QRegion packetsAt(double ms) const
    {
        QRegion region;
        if (ms >= readMs_) return region;
        const auto around = [&](QPointF at, double by) { region += QRectF(at.x() - by, at.y() - by, 2 * by, 2 * by).toAlignedRect(); };
        const auto along = [&](QPointF a, QPointF b, double by) { region += QRectF(a, b).normalized().adjusted(-by, -by, by, by).toAlignedRect(); };
        // The links step back when the packets leave and come back at the end.
        if (showLabels_ && (ms < 240 || ms > readMs_ - 300))
            for (const auto id : carrying_) if (const auto* placed = placedFor(id)) {
                const auto [from, to] = linkEnds(drawn(*placed), placed->radius);
                constexpr int Pieces = 6;  // a slanted link is a few small rectangles, not one large
                for (int i = 0; i < Pieces; ++i) along(from + (to - from) * i / double(Pieces), from + (to - from) * (i + 1) / double(Pieces), 8);
            }
        bool lit = false;
        for (const auto& packet : packets_) {
            const auto* placed = placedFor(packet.peer);
            if (!placed) continue;
            const double u = (ms - packet.from) / PacketMs;
            if (u > 0 && u < 1) { const auto run = runOf(packet, *placed, u); along(run.tail, run.head, run.width * 2.6 + 2); }
            if (!showLabels_) continue;
            lit |= packet.in && ms > packet.from + PacketMs - 100 && ms < packet.from + PacketMs + 320;
            const double beat = packet.from + (packet.in ? -120 : PacketMs - 100);
            if (ms > beat && ms < beat + 380) around(drawn(*placed), placed->radius * 1.6 + 8);
        }
        if (lit) around(center_, CoreRadius + 32);
        return region & rect();
    }
    // Only what moves is painted again: the links that carry something, this node, and the ends of the new checks.
    QRegion moving() const
    {
        QRegion region(QRectF(center_.x() - CoreRadius - 32, center_.y() - CoreRadius - 32, 2 * CoreRadius + 64, 2 * CoreRadius + 64).toAlignedRect());
        const auto add = [&](QPointF at, double around) {
            region += QRectF(center_, at).normalized().adjusted(-around, -around, around, around).toAlignedRect();
        };
        for (const auto& placed : placed_) {
            const auto id = peers_[placed.index].id;
            if (arrived_.contains(id)) { add(drawn(placed), 40); region += QRectF(drawn(placed).x() - 260, drawn(placed).y() - 40, 520, 84).toAlignedRect(); }
            else if (carrying_.contains(id) || newChecks_.contains(id)) { add(drawn(placed), 30); region += QRectF(drawn(placed).x() - 120, drawn(placed).y() - 12, 240, 40).toAlignedRect(); }
        }
        for (const auto& cube : cubes_) if (const auto* placed = placedFor(cube.peer)) add(drawn(*placed), 30);
        for (const auto& gone : gone_) { add(gone.at, 40); region += QRectF(gone.at.x() - 240, gone.at.y() - 30, 480, 70).toAlignedRect(); }
        if (inboundBefore_ + outboundBefore_ != int(placed_.size()) || !gone_.empty() || !arrived_.isEmpty()) region += QRect(0, 6, width(), 24);
        return region & rect();
    }
    void glideFrom(const QHash<qint64, QPointF>& drawnAt)
    {
        bool moves = false;
        for (auto& placed : placed_) {
            const auto id = peers_[placed.index].id;
            if (arrived_.contains(id) || !drawnAt.contains(id)) continue;
            placed.from = drawnAt.value(id);
            moves |= std::hypot(placed.from.x() - placed.at.x(), placed.from.y() - placed.at.y()) > 2;  // a ping that wavers by a few ms is no journey
        }
        glideDelay_ = gone_.empty() ? 0 : GlideAfterDepartureMs;
        waiting_ = false;
        if (!moves || !showLabels_ || !motion::Motion::possible(this)) { settle(); return; }
        // A peer never slides away from under the mouse: the others wait with it until the mouse leaves it.
        if (hovered_ >= 0 && drawnAt.contains(hovered_)) { waiting_ = true; return; }
        glide_.play(glideDelay_ + GlideMs, QEasingCurve::Linear);
    }
    // The peers that make room, their links and their names, on their whole way.
    QRegion gliding() const
    {
        QRegion region;
        for (const auto& placed : placed_) {
            if (placed.from == placed.at) continue;
            region += QRectF(placed.from, placed.at).normalized().adjusted(-140, -30, 140, 30).toAlignedRect();
            region += QRectF(center_, placed.from).normalized().united(QRectF(center_, placed.at).normalized()).adjusted(-10, -10, 10, 10).toAlignedRect();
        }
        return region & rect();
    }
    void releaseGlide()
    {
        if (!waiting_ || hovered_ >= 0) return;
        waiting_ = false;
        glideDelay_ = 0;
        glide_.play(GlideMs, QEasingCurve::Linear);
    }
    void settle() { waiting_ = false; for (auto& placed : placed_) placed.from = placed.at; }
    QPointF drawn(const Placed& placed) const
    {
        if (waiting_) return placed.from;
        if (!glide_.moving()) return placed.at;
        const double ms = glide_.at() * (glideDelay_ + GlideMs);
        return placed.from + (placed.at - placed.from) * motion::eased(motion::standard(), motion::part(ms, glideDelay_, glideDelay_ + GlideMs));
    }
    double checkShown(qint64 id, double ms) const
    {
        if (block_ < 0) return 0;
        if (const auto at = newChecks_.constFind(id); at != newChecks_.constEnd()) return motion::part(ms, *at, *at + 300);
        const auto peer = std::find_if(peers_.begin(), peers_.end(), [id](const auto& p) { return p.id == id; });
        return peer != peers_.end() && peer->reached() >= block_ ? 1. : 0.;
    }

    // ---- Drawing ----
    std::pair<QPointF, QPointF> linkEnds(QPointF at, double radius) const
    {
        const QPointF direction = unit(at - center_);
        return {center_ + direction * (CoreRadius + 2), at - direction * (radius + 1)};
    }
    // The link between two shares of its length (a link that breaks keeps its two ends).
    void drawLink(QPainter& p, const PeerFacts& peer, QPointF at, double radius, bool dim, double opacity = 1, double until = 1, double again = 1) const
    {
        const QColor quiet(0x6f, 0x92, 0x96), secondary(0x9f, 0xc4, 0xc4);
        const auto [from, to] = linkEnds(at, radius);
        const QPointF direction = unit(at - center_);
        const double width = linkWidth(peer.exchanged()) * (showLabels_ ? 1. : .55);
        p.setOpacity(opacity);
        const auto piece = [&, from = from, to = to](double start, double end) {
            if (start < std::min(end, until)) p.drawLine(from + (to - from) * start, from + (to - from) * std::min(end, until));
            if (std::max(start, again) < end) p.drawLine(from + (to - from) * std::max(start, again), from + (to - from) * end);
        };
        if (peer.exchanged() <= 0) {
            p.setPen(QPen(withAlpha(quiet, dim ? 70 : 160), 1, Qt::DashLine));
            piece(0, 1);
        } else {
            // The link is a bar along its length: each kind of exchange takes its share of the bytes.
            double start = 0;
            for (size_t kind = 0; kind < size_t(PeerExchangeKinds); ++kind) {
                const auto bytes = peerAddBytes(peer.sentBy[kind], peer.receivedBy[kind]);
                if (bytes <= 0) continue;
                const double share = double(bytes) / double(qMax<qint64>(1, totalByKind(peer)));
                QPen pen(withAlpha(QColor(QString::fromLatin1(PeerExchangeKindList[kind].color)), dim ? 70 : 230), width);
                pen.setCapStyle(Qt::FlatCap);
                p.setPen(pen);
                piece(start, start + share);
                start += share;
            }
        }
        if (showLabels_ && until >= 1) { // A crowded map: the side already tells the direction.
            // A chevron in the middle: away from this node when it connected, towards it when the peer did.
            const QPointF middle = from + (to - from) * 0.5;
            const QPointF along = peer.inbound ? -direction : direction, across(-along.y(), along.x());
            const double half = 3.5 + width / 2;
            QPainterPath chevron;
            chevron.moveTo(middle - along * 3 + across * half);
            chevron.lineTo(middle + along * 3);
            chevron.lineTo(middle - along * 3 - across * half);
            p.setPen(QPen(withAlpha(QColor(0x04, 0x16, 0x1b), dim ? 90 : 255), 2.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            p.setBrush(Qt::NoBrush);
            p.drawPath(chevron);
            p.setPen(QPen(withAlpha(secondary, dim ? 80 : 240), 1.3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            p.drawPath(chevron);
        }
        p.setOpacity(1);
    }
    // A new connection: the side that opened it draws a dotted line to the other, one round trip, then the real link.
    void drawHandshake(QPainter& p, const PeerFacts& peer, QPointF at, double radius, bool dim, double ms) const
    {
        const double pulled = motion::eased(motion::standard(), motion::part(ms, 650, 1130)), done = motion::soft(motion::part(ms, 2200, FormMs));
        if (done > 0) drawLink(p, peer, at, radius, dim, done);
        const auto [from, to] = linkEnds(at, radius);
        const QPointF opener = peer.inbound ? to : from, other = peer.inbound ? from : to;
        QPen pen(withAlpha(QColor(0x6f, 0x92, 0x96), int(230 * (1 - done))), 1.2, Qt::CustomDashLine);
        pen.setDashPattern({2.5, 2.5});
        p.setPen(pen);
        if (pulled > 0 && done < 1) p.drawLine(opener, opener + (other - opener) * pulled);
        for (const auto& [starts, a, b] : {std::tuple{1200., opener, other}, std::tuple{1650., other, opener}}) {
            const double u = (ms - starts) / 420;
            if (u <= 0 || u >= 1) continue;
            material::comet(p, [&, a = a, b = b, u = u](int back) { return a + (b - a) * motion::soft(u - back * .035); }, QColor(0xc9, 0xee, 0xe7), 3);
            material::ripple(p, b, 3, 15, QColor(0xc9, 0xee, 0xe7), (u - .9) / .1 * .5);
        }
    }
    static QColor blockColor() { return QColor("#6ea8ff"); }
    // Where a packet is on its link, at the share `u` of its way.
    struct Run { QPointF tail, head; double width; };
    Run runOf(const Packet& packet, const Placed& placed, double u) const
    {
        const auto [from, to] = linkEnds(drawn(placed), placed.radius);
        const double head = motion::soft(u), weight = std::log10(double(packet.bytes));
        const double tail = std::max(0., head - std::clamp(.05 + weight / 24, .06, .32));
        const QPointF start = packet.in ? to : from, way = packet.in ? from - to : to - from;
        return {start + way * tail, start + way * head, std::clamp(weight * 1.15, 3., 7.) * (showLabels_ ? 1. : .6)};
    }
    // The packets and the blocks on their way; says how much this node lights up when one reaches it (0 to 1).
    double drawPackets(QPainter& p, double ms) const
    {
        double received = 0;
        for (const auto& packet : packets_) {
            const double u = (ms - packet.from) / PacketMs;
            const auto* placed = placedFor(packet.peer);
            const QColor kindColor(QString::fromLatin1(PeerExchangeKindList[packet.kind].color));
            if (packet.in && packets_.size() <= 12) material::ripple(p, center_, CoreRadius, CoreRadius + 22, kindColor, (ms - packet.from - PacketMs + 60) / 380);
            if (packet.in) received = std::max(received, motion::bump(ms, packet.from + PacketMs - 100, packet.from + PacketMs + 320));
            if (u <= 0 || u >= 1 || !placed) continue;
            const auto run = runOf(packet, *placed, u);
            const double edge = std::min(1., std::min(u, 1 - u) * 8);
            material::comet(p, [&](int back) { return run.head + (run.tail - run.head) * (back / 9.); }, kindColor, run.width * .6, edge);
        }
        const QColor blockBlue = blockColor();
        for (const auto& cube : cubes_) {
            const double u = (ms - cube.from) / CubeMs;
            const auto* placed = placedFor(cube.peer);
            if (u <= 0 || u >= 1 || !placed) continue;
            const auto [from, to] = linkEnds(drawn(*placed), placed->radius);
            const QPointF start = cube.in ? to : from, way = cube.in ? from - to : to - from;
            const auto at = [&](int back) { return start + way * motion::soft(u - back * .028); };
            const double size = (cube.in ? 8.5 : 6.5) * (.55 + .45 * motion::soft(std::min(u, 1 - u) * 6 + .2));
            material::comet(p, at, blockBlue, size * .55, .9);
            material::cube(p, at(0), size, blockBlue);
        }
        return received;
    }
    // What the last two readings say, in figures: right at once, and still there when everything is at rest.
    void drawTotals(QPainter& p, const QFont& small) const
    {
        const QColor quiet(0x6f, 0x92, 0x96), secondary(0x9f, 0xc4, 0xc4);
        p.setFont(small);
        const auto line = [&](int above, const QColor& leftColor, const QString& left, const QColor& rightColor, const QString& right) {
            const QRectF box(14, height() - above, width() - 28, 16);
            p.setPen(leftColor);
            p.drawText(box, Qt::AlignLeft | Qt::AlignVCenter, left);
            p.setPen(rightColor);
            p.drawText(box, Qt::AlignRight | Qt::AlignVCenter, right);
        };
        if (elapsed_ >= 0)
            line(20, quiet, elapsed_ > 0 ? QStringLiteral("Since the last reading, %1 ago").arg(peerDurationText(elapsed_)) : QStringLiteral("Since the last reading"),
                 secondary, QStringLiteral("↓ %1   ↑ %2").arg(peerBytesText(received_), peerBytesText(sent_)));
        if (block_ < 0) return;
        int have = 0, known = 0;
        for (const auto& peer : peers_)
            if (peer.reached() >= 0) { ++known; have += peer.reached() >= block_; }
        line(38, QColor(0xe8, 0xff, 0xfb), QStringLiteral("Block %1").arg(block_), secondary,
             QStringLiteral("%1 of %2 peer%3 %4 it").arg(have).arg(known).arg(known == 1 ? "" : "s", known == 1 ? "has" : "have"));
    }

    static QColor withAlpha(QColor color, int alpha)
    {
        color.setAlpha(alpha);
        return color;
    }
    static QPointF unit(QPointF v)
    {
        const double length = std::hypot(v.x(), v.y());
        return length > 0 ? v / length : QPointF(1, 0);
    }
    static qint64 totalByKind(const PeerFacts& peer)
    {
        qint64 total = 0;
        for (size_t kind = 0; kind < size_t(PeerExchangeKinds); ++kind) total = peerAddBytes(total, peerAddBytes(peer.sentBy[kind], peer.receivedBy[kind]));
        return total;
    }
    // 1 px under 3 kB, 4 px near a megabyte, 6 px from 100 MB.
    static double linkWidth(qint64 bytes)
    {
        return bytes <= 0 ? 1. : std::clamp(std::log10(double(bytes)) - 2.5, 1., 6.);
    }
    double radiusFor(double ms) const
    {
        const double inner = CoreRadius + 26, span = qMax(10., outer_ * 0.9 - inner);
        return inner + span * std::clamp(std::log10(std::max(1., ms)) / 3., 0., 1.);
    }
    const Placed* placedFor(qint64 id) const
    {
        for (const auto& placed : placed_)
            if (peers_[placed.index].id == id) return &placed;
        return nullptr;
    }
    qint64 peerAt(QPointF at) const
    {
        qint64 best = -1;
        double nearest = 1e9;
        for (const auto& placed : placed_) {
            const auto spot = drawn(placed);
            const double distance = std::hypot(at.x() - spot.x(), at.y() - spot.y());
            if (distance <= std::max(placed.radius + 5, 10.) && distance < nearest) {
                nearest = distance;
                best = peers_[placed.index].id;
            }
        }
        return best;
    }
    // After a new layout the peers move: the hovered one is whatever is under the mouse now, and a selected peer
    // that the legend hides is no longer selected (here and in the table).
    void followLayout()
    {
        hovered_ = mouse_ ? peerAt(*mouse_) : -1;
        setCursor(hovered_ >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
        if (selected_ >= 0 && !placedFor(selected_)) select(-1);
    }
    void select(qint64 id)
    {
        if (id == selected_) return;
        selected_ = id;
        update();
        emitFocus();
        if (onSelected) onSelected(id);
    }
    void emitFocus()
    {
        const auto focus = focusedPeer();
        if (focus == lastFocus_ && !focusDirty_) return;
        lastFocus_ = focus;
        focusDirty_ = false;
        if (onFocusChanged) onFocusChanged(focus);
    }

    void relayout()
    {
        waiting_ = false;
        glide_.finish();
        ++layouts_;
        placed_.clear();
        focusDirty_ = true;
        center_ = QPointF(width() / 2., 44 + (height() - 44) / 2.);
        outer_ = std::max(60., std::min((height() - 44) / 2. - 22, width() / 2. - 150));
        anyUnmeasured_ = false;
        std::vector<size_t> sides[2];
        for (size_t i = 0; i < peers_.size(); ++i)
            if (!hidden_.contains(int(peers_[i].role))) sides[peers_[i].inbound ? 0 : 1].push_back(i);
        size_t crowd = 0;
        for (auto& side : sides) {
            // Grouped by role, then by latency: a sector per role, the fastest first.
            std::sort(side.begin(), side.end(), [&](size_t a, size_t b) {
                const auto& x = peers_[a];
                const auto& y = peers_[b];
                if (x.role != y.role) return int(x.role) < int(y.role);
                const double lx = x.pingMs.value_or(1e9), ly = y.pingMs.value_or(1e9);
                return lx != ly ? lx < ly : x.id < y.id;
            });
            crowd = std::max(crowd, side.size());
        }
        const double nodeRadius = nodeRadius_ = crowd <= 16 ? 8. : crowd <= 48 ? 6. : 4.;
        showLabels_ = crowd <= 20;
        for (int s = 0; s < 2; ++s) {
            const auto& side = sides[s];
            const double centre = s == 0 ? Pi : 0., span = 140. * Pi / 180.;
            for (size_t k = 0; k < side.size(); ++k) {
                const auto& peer = peers_[side[k]];
                // Spread evenly over the half; a lone peer sits on the horizontal axis.
                const double offset = side.size() == 1 ? 0. : -span / 2 + span * (double(k) + .5) / double(side.size());
                const double angle = s == 0 ? centre - offset : centre + offset;
                const double r = peer.pingMs ? radiusFor(*peer.pingMs) : outer_;
                anyUnmeasured_ |= !peer.pingMs.has_value();
                const QPointF at = center_ + QPointF(std::cos(angle), std::sin(angle)) * r;
                placed_.push_back({side[k], at, nodeRadius, at});
            }
        }
        update();
    }

    static void drawPeer(QPainter& p, PeerRole role, QPointF at, double r, bool dim, bool strong)
    {
        const QColor color = peerRoleColor(role);
        const QColor outline = strong ? QColor(0xff, 0xff, 0xff) : QColor(0x04, 0x16, 0x1b);
        p.setPen(QPen(withAlpha(outline, dim ? 120 : 255), strong ? 2 : 1.5));
        if (role == PeerRole::LightMiner) {
            QPainterPath diamond;
            const double d = r * 1.25;
            diamond.moveTo(at + QPointF(0, -d));
            diamond.lineTo(at + QPointF(d, 0));
            diamond.lineTo(at + QPointF(0, d));
            diamond.lineTo(at + QPointF(-d, 0));
            diamond.closeSubpath();
            QLinearGradient cut(at - QPointF(d * .6, d), at + QPointF(d * .6, d));
            cut.setColorAt(0, withAlpha(motion::between(color, QColor("#ffffff"), .45), dim ? 110 : 255));
            cut.setColorAt(.45, withAlpha(color, dim ? 110 : 255));
            cut.setColorAt(1, withAlpha(color.darker(150), dim ? 110 : 255));
            p.setBrush(cut);
            p.drawPath(diamond);
        } else if (role == PeerRole::Probe || role == PeerRole::Other) {
            p.setBrush(QColor(0x06, 0x1b, 0x22));
            p.drawEllipse(at, r, r);
            p.setPen(QPen(withAlpha(color, dim ? 110 : 255), 2));
            p.setBrush(Qt::NoBrush);
            p.drawEllipse(at, r - 1.5, r - 1.5);
        } else {
            material::bead(p, at, r, withAlpha(color, dim ? 110 : 255), p.pen());
        }
    }

    std::vector<PeerFacts> peers_;
    std::vector<Placed> placed_;
    QSet<int> hidden_;
    QPointF center_;
    double outer_{120};
    qint64 now_{}, hovered_{-1}, selected_{-1}, lastFocus_{-2};
    std::optional<QPointF> mouse_;
    bool showLabels_{true}, anyUnmeasured_{}, focusDirty_{true};

    // The last two readings, compared.
    std::vector<Packet> packets_;
    std::vector<Cube> cubes_;
    std::vector<Gone> gone_;
    QSet<qint64> arrived_, carrying_;
    QHash<qint64, int> newChecks_; // peer -> when its check is drawn, in this movement
    qint64 received_{}, sent_{}, elapsed_{-1}, commonHeight_{-1}, block_{-1}, checkedAt_{};
    int blockArrived_{-1}, inboundBefore_{}, outboundBefore_{}, readMs_{1}, glideDelay_{};
    double nodeRadius_{8};
    bool haveReading_{}, waiting_{};
    quint64 layouts_{};
    int frame_{-1}, glideFrame_{-1};
    QRegion painted_;
    QPixmap scene_;
    QString sceneShown_;
    std::optional<std::pair<std::vector<PeerFacts>, qint64>> next_;
    motion::Motion read_{this}, glide_{this};
};

// ---- What a peer exchanges, one bar per kind ------------------------------------------------------------------------
class PeerExchangeBars final : public QWidget {
public:
    explicit PeerExchangeBars(QWidget* parent = nullptr) : QWidget(parent)
    {
        setObjectName(QStringLiteral("pgn-peers-exchanges"));
        setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    }
    void setBytes(const PeerExchangeBytes& received, const PeerExchangeBytes& sent)
    {
        received_ = received;
        sent_ = sent;
        QStringList lines;
        for (size_t kind = 0; kind < size_t(PeerExchangeKinds); ++kind)
            if (peerAddBytes(received_[kind], sent_[kind]) > 0)
                lines.append(QStringLiteral("%1: %2 received, %3 sent. %4")
                                 .arg(QString::fromLatin1(PeerExchangeKindList[kind].name), peerBytesText(received_[kind]),
                                      peerBytesText(sent_[kind]), QString::fromLatin1(PeerExchangeKindList[kind].meaning)));
        setToolTip(lines.join(u'\n'));
        setAccessibleDescription(lines.join(QStringLiteral(" ")));
        updateGeometry();
        update();
    }
    int rows() const
    {
        int count = 0;
        for (size_t kind = 0; kind < size_t(PeerExchangeKinds); ++kind) count += peerAddBytes(received_[kind], sent_[kind]) > 0;
        return count;
    }
    QSize sizeHint() const override { return {280, std::max(1, rows()) * 22}; }
    QSize minimumSizeHint() const override { return sizeHint(); }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setFont(peerUiFont(11));
        qint64 largest = 1;
        for (size_t kind = 0; kind < size_t(PeerExchangeKinds); ++kind) largest = std::max(largest, peerAddBytes(received_[kind], sent_[kind]));
        if (rows() == 0) {
            p.setPen(QColor(0x9f, 0xc4, 0xc4));
            p.drawText(rect(), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("Nothing exchanged yet"));
            return;
        }
        const auto amounts = [this](size_t kind) { return QStringLiteral("\u2193 %1  \u2191 %2").arg(peerBytesText(received_[kind]), peerBytesText(sent_[kind])); };
        double nameWidth = 0, valueWidth = 0;
        for (size_t kind = 0; kind < size_t(PeerExchangeKinds); ++kind) {
            if (peerAddBytes(received_[kind], sent_[kind]) <= 0) continue;
            nameWidth = std::max(nameWidth, p.fontMetrics().horizontalAdvance(QString::fromLatin1(PeerExchangeKindList[kind].name)) + 2.);
            valueWidth = std::max(valueWidth, p.fontMetrics().horizontalAdvance(amounts(kind)) + 2.);
        }
        const double barWidth = std::max(30., width() - nameWidth - valueWidth - 12);
        int row = 0;
        for (size_t kind = 0; kind < size_t(PeerExchangeKinds); ++kind) {
            const auto total = peerAddBytes(received_[kind], sent_[kind]);
            if (total <= 0) continue;
            const double y = row++ * 22.;
            const QColor color(QString::fromLatin1(PeerExchangeKindList[kind].color));
            p.setPen(QColor(0xcf, 0xe3, 0xe6));
            p.drawText(QRectF(0, y, nameWidth, 22), Qt::AlignLeft | Qt::AlignVCenter, QString::fromLatin1(PeerExchangeKindList[kind].name));
            // Received in full colour, sent lighter, on a logarithmic length so that small kinds stay visible.
            const double length = barWidth * std::log10(1. + double(total)) / std::log10(1. + double(largest));
            const double receivedLength = length * double(received_[kind]) / double(total);
            const QRectF bar(nameWidth + 6, y + 7, length, 8);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(0x17, 0x43, 0x4d));
            p.drawRoundedRect(QRectF(nameWidth + 6, y + 7, barWidth, 8), 3, 3);
            QColor light = color;
            light.setAlpha(120);
            p.setBrush(light);
            p.drawRoundedRect(bar, 3, 3);
            p.setBrush(color);
            p.drawRoundedRect(QRectF(bar.x(), bar.y(), receivedLength, bar.height()), 3, 3);
            p.setPen(QColor(0x9f, 0xc4, 0xc4));
            p.drawText(QRectF(width() - valueWidth, y, valueWidth, 22), Qt::AlignRight | Qt::AlignVCenter, amounts(kind));
        }
    }

private:
    PeerExchangeBytes received_{}, sent_{};
};

} // namespace pgn::ui
