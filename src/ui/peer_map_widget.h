#pragma once

// The peers of this node as a map (Beta 137, task PE): this node in the middle, the peers that connected to it on
// the left, the peers it connected to on the right, each one as far out as its latency. The shape and colour of a
// peer say its role, the ring around it how long it has been connected (a full ring is 24 hours), and its link what
// it exchanges with this node: as thick as the bytes, coloured by kind (Work, blocks, transactions…).
// Ideas taken from the best peer views: Bitcoin Core's peer table with its detail pane, Little Snitch's map of
// connections around the computer, and the radial node maps of block explorers.
// Everything comes from Core's getpeerinfo and getpgnworkpeers; nothing is guessed. A peer announces its Core
// build, not its Horizon version: the detail says so instead of inventing one.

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
    }
    // Called with the peer to describe (hovered first, then selected), or -1 for the summary.
    std::function<void(qint64)> onFocusChanged;
    std::function<void(qint64)> onSelected;

    void setPeers(std::vector<PeerFacts> peers, qint64 now)
    {
        peers_ = std::move(peers);
        now_ = now;
        const auto known = [&](qint64 id) { return std::any_of(peers_.begin(), peers_.end(), [&](const auto& p) { return p.id == id; }); };
        if (selected_ >= 0 && !known(selected_)) selected_ = -1;
        relayout();
        followLayout();
        emitFocus();
    }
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
        return placed ? placed->at : QPointF{};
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

    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QColor quiet(0x6f, 0x92, 0x96), secondary(0x9f, 0xc4, 0xc4), line(0x17, 0x43, 0x4d), mint(0x69, 0xef, 0xc5);
        const QFont small = peerUiFont(11);
        QFont caption = peerUiFont(11, true);
        caption.setLetterSpacing(QFont::AbsoluteSpacing, 1);

        // The two halves, named at the top.
        int inbound = 0, outbound = 0;
        for (const auto& placed : placed_) (peers_[placed.index].inbound ? inbound : outbound)++;
        p.setFont(caption);
        p.setPen(secondary);
        const QRectF top(14, 10, width() - 28, 16);
        p.drawText(top, Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("INBOUND · %1").arg(inbound));
        p.drawText(top, Qt::AlignRight | Qt::AlignVCenter, QStringLiteral("OUTBOUND · %1").arg(outbound));
        p.setFont(small);
        p.setPen(quiet);
        const QRectF under(14, 27, width() - 28, 14);
        p.drawText(under, Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("they connected to this node"));
        p.drawText(under, Qt::AlignRight | Qt::AlignVCenter, QStringLiteral("this node connected to them"));

        // Latency rings: the closer, the faster.
        QPen ringPen(line, 1, Qt::DashLine);
        for (const auto& [ms, label] : {std::pair{10., "10 ms"}, std::pair{100., "100 ms"}, std::pair{1000., "1 s"}}) {
            const auto r = radiusFor(ms);
            p.setPen(ringPen);
            p.setBrush(Qt::NoBrush);
            p.drawEllipse(center_, r, r);
            p.setPen(quiet);
            p.drawText(QRectF(center_.x() - 40, center_.y() - r - 15, 80, 14), Qt::AlignCenter, QString::fromLatin1(label));
        }
        if (anyUnmeasured_) {
            p.setPen(QPen(line, 1, Qt::DotLine));
            p.drawEllipse(center_, outer_, outer_);
            p.setPen(quiet);
            p.drawText(QRectF(center_.x() - 60, center_.y() + outer_ + 2, 120, 14), Qt::AlignCenter,
                       QStringLiteral("latency not measured"));
        }

        const auto focus = focusedPeer();
        // Links first, so that every peer is drawn over them.
        for (const auto& placed : placed_) {
            const auto& peer = peers_[placed.index];
            const bool dim = focus >= 0 && peer.id != focus;
            const QPointF direction = unit(placed.at - center_);
            const QPointF from = center_ + direction * (CoreRadius + 2), to = placed.at - direction * (placed.radius + 1);
            const double width = linkWidth(peer.exchanged()) * (showLabels_ ? 1. : .55);
            if (peer.exchanged() <= 0) {
                p.setPen(QPen(withAlpha(quiet, dim ? 70 : 160), 1, Qt::DashLine));
                p.drawLine(from, to);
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
                    p.drawLine(from + (to - from) * start, from + (to - from) * (start + share));
                    start += share;
                }
            }
            if (!showLabels_) continue; // A crowded map: the side already tells the direction.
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

        // This node.
        p.setPen(QPen(mint, 2));
        p.setBrush(QColor(0x0a, 0x28, 0x30));
        p.drawEllipse(center_, CoreRadius, CoreRadius);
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
            const auto r = placed.radius + (focused ? 2.5 : 0);
            // The ring of time connected: a full ring is 24 hours or more.
            const double age = double(qMax<qint64>(0, now_ - peer.connectedAt));
            const double turn = std::min(1., age / 86400.);
            const QRectF ring(placed.at.x() - r - 4, placed.at.y() - r - 4, 2 * (r + 4), 2 * (r + 4));
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(withAlpha(line, dim ? 120 : 255), 2));
            p.drawEllipse(ring);
            if (turn > 0) {
                p.setPen(QPen(withAlpha(secondary, dim ? 90 : 230), 2, Qt::SolidLine, Qt::FlatCap));
                p.drawArc(ring, 90 * 16, -int(std::lround(turn * 360 * 16)));
            }
            drawPeer(p, peer.role, placed.at, r, dim, focused || chosen);
            if (showLabels_ || focused || chosen) {
                p.setFont(small);
                p.setPen(dim ? withAlpha(secondary, 110) : (focused ? QColor(0xe8, 0xff, 0xfb) : secondary));
                const auto text = QStringLiteral("#%1 · %2").arg(peer.id).arg(peer.pingMs ? peerLatencyText(*peer.pingMs) : QStringLiteral("—"));
                const double gap = r + 8;
                const QRectF box = peer.inbound ? QRectF(placed.at.x() - gap - 110, placed.at.y() - 8, 110, 16)
                                                : QRectF(placed.at.x() + gap, placed.at.y() - 8, 110, 16);
                p.drawText(box, (peer.inbound ? Qt::AlignRight : Qt::AlignLeft) | Qt::AlignVCenter, text);
            }
        }
        if (hasFocus() && selected_ < 0 && !placed_.empty()) {
            p.setPen(QPen(withAlpha(mint, 120), 1, Qt::DotLine));
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(rect().adjusted(2, 2, -3, -3), 6, 6);
        }
    }

private:
    static constexpr double CoreRadius = 30;
    static constexpr double Pi = 3.14159265358979323846;
    struct Placed {
        size_t index;
        QPointF at;
        double radius;
    };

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
            const double distance = std::hypot(at.x() - placed.at.x(), at.y() - placed.at.y());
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
        const double nodeRadius = crowd <= 16 ? 8. : crowd <= 48 ? 6. : 4.;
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
                placed_.push_back({side[k], center_ + QPointF(std::cos(angle), std::sin(angle)) * r, nodeRadius});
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
            p.setBrush(withAlpha(color, dim ? 110 : 255));
            p.drawPath(diamond);
        } else if (role == PeerRole::Probe || role == PeerRole::Other) {
            p.setBrush(QColor(0x06, 0x1b, 0x22));
            p.drawEllipse(at, r, r);
            p.setPen(QPen(withAlpha(color, dim ? 110 : 255), 2));
            p.setBrush(Qt::NoBrush);
            p.drawEllipse(at, r - 1.5, r - 1.5);
        } else {
            p.setBrush(withAlpha(color, dim ? 110 : 255));
            p.drawEllipse(at, r, r);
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
        const double nameWidth = 104, valueWidth = 112, barWidth = std::max(30., width() - nameWidth - valueWidth - 12);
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
            p.drawText(QRectF(width() - valueWidth, y, valueWidth, 22), Qt::AlignRight | Qt::AlignVCenter,
                       QStringLiteral("↓%1 ↑%2").arg(peerBytesText(received_[kind]), peerBytesText(sent_[kind])));
        }
    }

private:
    PeerExchangeBytes received_{}, sent_{};
};

} // namespace pgn::ui
