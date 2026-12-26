#pragma once
// The life of a block (Alex, 23 Dec 2026: "real time, from the back end, as the Mining tab"; 24 Dec: 3A and 4A).
// Who hands in tickets on the left, the block in the middle, who is paid on the right, the chain below.
//   A block of the chain: each of its tickets takes its place in it and gets its two audits, the Gold closes it, the
//   coins leave, it joins the chain. The bar above it goes back to a step in one click, or can be dragged. Everything
//   comes from the block; the order inside it is that of the drawing, the chain does not record it.
//   The block being built: each ticket stands in one of three columns and changes column when the node reports it.
//   No fact, no movement.
// The still picture says everything the movement says. Nothing is drawn again once it has arrived, nor while the view is
// hidden, nor when the system asks for no animation.
#include "ui/calm_motion.h"
#include "ui/audit_status_presentation.h"
#include "ui/gap_flow_motion.h"
#include "ui/gap_rosette.h"
#include "ui/motion_material.h"
#include "ui/render/chart_bubble.h"
#include <QElapsedTimer>
#include <QHash>
#include <QSet>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QTextDocument>
#include <QToolTip>
#include <QVector>
#include <QWidget>
#include <array>
#include <cmath>
#include <functional>
#include <algorithm>
#include <numeric>

namespace pgn::ui {
struct BlockLife {
    // stage: the legend key of tab 02; passed: audits handed in; auditors: who handed them in; held: who holds one now
    struct Ticket { QString number,owner,stage;int passed{};QStringList auditors,held;bool operator==(const Ticket&)const=default; };
    struct Payee { QString owner;qint64 coins{},audit{};int golds{},rosettes[3]{};bool waiting{};bool operator==(const Payee&)const=default; };
    int height{};QString hash;bool live{};
    QString finder,ticket;quint64 gap{};double merit{std::nan("")};
    QVector<Ticket> tickets;QVector<Payee> payees;int inscribed[3]{};
    bool operator==(const BlockLife& o)const{return height==o.height&&hash==o.hash&&live==o.live&&finder==o.finder&&ticket==o.ticket&&(merit==o.merit||(std::isnan(merit)&&std::isnan(o.merit)))&&std::equal(inscribed,inscribed+3,o.inscribed)&&tickets==o.tickets&&payees==o.payees;}
};
// One thing the node said while the view was open.
struct LifeFact { QString text,link,owner;QColor color; };

class BlockLifeView final : public QWidget {
public:
    std::function<QString(const QString&)> name;  // a miner's name, or its address made short
    std::function<QString(qint64)> money, exact;  // as the scene writes it, and to the last digit on hover
    std::function<void(QString)> onLink;          // "m" script, "h" height, "t" ticket
    QStringList mine;                             // the scripts this person mines with, on every computer
    int tip{-1};                                  // the newest block: only after it does a block wait to be built
    static constexpr int LeastHeight = 160;       // below it the owner hides the scene: it never holds the window open

    // The five steps of a block of the chain, in milliseconds.
    enum Step { Tickets, Audits, Gold, Payments, Chain };
    static constexpr int StepAt[]{0, 2850, 4950, 6150, 8100}, Whole = 9500, NewsMs = 1100, PlaceMs = 620;

    explicit BlockLifeView(QWidget* parent = nullptr) : QWidget(parent), film_(this), news_(this)
    {
        setObjectName("pgn-explorer-life");
        setMouseTracking(true);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        news_.onDone = [this] { settle(); };
    }
    static bool calm() { return calmMotion(); }

    // A block of the chain. play: from its first ticket to its place in the chain; otherwise its still picture.
    void present(BlockLife life, bool play)
    {
        rest();
        life_ = std::move(life);
        build();
        describe();
        if (play) replay();
    }
    void replay() { if (!life_.live) playFrom(life_.tickets.isEmpty() ? StepAt[Gold] : 0); }
    // The block that just arrived while the reader watched it being built: its tickets are in it already.
    void arrive(const BlockLife& block)
    {
        rest();
        life_ = block;
        life_.live = seen_ = false;
        build();
        describe();
        playFrom(StepAt[Gold]);
    }
    // The block being built, as the node sees it now. What changed since the last look moves, all of it together; the
    // first look moves nothing. Returns what changed, newest last.
    QVector<LifeFact> observe(BlockLife now)
    {
        QVector<LifeFact> facts;
        const bool compare = life_.live && seen_ && life_.height == now.height;
        QHash<QString, BlockLife::Ticket> before;
        QHash<QString, QRectF> stood;
        if (compare) for (int i = 0; i < life_.tickets.size(); ++i) {
            before.insert(life_.tickets[i].number, life_.tickets[i]);
            if (const auto place = standing(i); !place.isEmpty()) stood.insert(life_.tickets[i].number, place);
        }
        const auto counted = compare ? std::array{columns_[0].count, columns_[1].count, columns_[2].count} : std::array{0, 0, 0};
        rest();
        life_ = std::move(now);
        life_.live = true;
        build();
        describe();
        seen_ = true;
        if (!compare) return facts;
        for (const auto& t : life_.tickets) {
            const auto old = before.constFind(t.number);
            const auto link = "t" + t.number, ticket = "Ticket " + t.number;
            if (old == before.cend()) {
                changed_.insert(t.number, {});
                facts << LifeFact{t.stage == "reserved" ? ticket + " reserved" : t.stage == "assigned" ? ticket + ": its range is being computed" : ticket + " seen for the first time", link, t.owner, stageColor(t.stage)};
                continue;
            }
            if (old->stage == t.stage && old->passed == t.passed) continue;
            changed_.insert(t.number, old->stage);
            if (rank(old->stage) < 2 && rank(t.stage) >= 2) facts << LifeFact{ticket + ": range finished, report handed in", link, t.owner, stageColor("pending_audits")};
            else if (old->stage == "reserved" && t.stage == "assigned") facts << LifeFact{ticket + ": its range is being computed", link, t.owner, stageColor(t.stage)};
            // Who did this one: an auditor that had not handed anything in at the last look. Unknown: said without a name, and nothing flies.
            auto who = t.auditors;
            for (const auto& a : old->auditors) who.removeOne(a);
            for (int k = old->passed; k < t.passed; ++k) {
                const auto by = who.value(k - old->passed);
                if (!by.isEmpty()) handed_.append({by, t.number});
                facts << LifeFact{QString(k ? "%1: second audit done" : "%1: first audit done").arg(ticket), link, by, stageColor("audits_committed")};
            }
            if (t.stage == "audits_passed" && old->stage != "audits_passed") facts << LifeFact{ticket + ": both audits passed, ready for the block", link, t.owner, stageColor(t.stage)};
            if (t.stage == "audits_assigned" && old->stage == "pending_audits") facts << LifeFact{ticket + ": taken by an auditor", link, t.held.value(0), stageColor(t.stage)};
            if (t.stage == "audit_failed") facts << LifeFact{ticket + ": an audit does not match", link, t.owner, stageColor(t.stage)};
        }
        if (changed_.isEmpty() && before.size() == life_.tickets.size()) return facts;
        // A crowd would be a cloud: an even sample of it flies. The columns and the list below give every one.
        if (handed_.size() > MostDots) {
            QVector<Hand> some;
            for (int k = 0; k < MostDots; ++k) some << handed_[k * handed_.size() / MostDots];
            handed_ = some;
        }
        // Nothing moves under the pointer: the tickets are at their new place at once, and only shine.
        if (!underMouse() || !block_.contains(mapFromGlobal(QCursor::pos()))) stood_ = std::move(stood);
        counted_ = counted;
        newsMs_ = NewsMs;
        news_.play(newsMs_, QEasingCurve::Linear);
        return facts;
    }
    void forget() { seen_ = false; }  // the next look compares with nothing
    bool moving() const { return film_.moving() || news_.moving(); }
    bool replaying() const { return film_.moving(); }
    const BlockLife& life() const { return life_; }
    void setEmptyText(const QString& text) { empty_ = text; update(); }
    // Two audits for each range handed in: a ticket that is ready had both.
    // The outline of the block being built closes with the audits of the tickets it holds.
    double auditsShare() const { const auto [done, all] = auditsCount(); return all ? double(done) / all : 0.; }
    QString auditsDone() const { const auto [done, all] = auditsCount(); return all ? QString("%1 of %2 audits done").arg(done).arg(all) : QString(); }
    std::pair<int, int> auditsCount() const
    {
        int done = 0, all = 0;
        for (const auto& t : life_.tickets) if (const int column = columnOf(t.stage); column > 0 && rank(t.stage) >= 0) { all += 2; done += column == 2 ? 2 : std::min(2, t.passed); }
        return {done, all};
    }
    int frames() const { return frames_; }
    qint64 paintNs() const { return paintNs_; }
    // The instant shown, from 0 to Whole. A test, or the hand of the reader, stops on one.
    int instant() const { return held_ >= 0 ? held_ : film_.moving() ? from_ + int(film_.at() * (Whole - from_)) : Whole; }
    void holdAt(int ms) { held_ = std::clamp(ms, 0, Whole); film_.finish(); update(); }
    void holdNews(int ms) { news_.hold(ms); }
    QRectF stepBar() const { return life_.live || !life_.height ? QRectF() : QRectF(left_.right() + 18, 3, std::max(0., right_.left() - left_.right() - 36), 26); }

    static QColor stageColor(const QString& stage) { return stage == "audits_committed" ? auditStatusPresentation("committed").color : ticketStagePresentation(stage).color; }
    static int rank(const QString& stage)
    {
        static const QStringList order{"reserved", "assigned", "pending_audits", "audits_assigned", "audits_committed", "audits_passed"};
        return int(order.indexOf(stage));
    }

protected:
    void resizeEvent(QResizeEvent* e) override { QWidget::resizeEvent(e); if (news_.moving()) news_.finish(); build(); }
    void leaveEvent(QEvent*) override { hover({}); }
    void mousePressEvent(QMouseEvent* e) override
    {
        if (e->button() != Qt::LeftButton || !stepBar().contains(e->position())) return QWidget::mousePressEvent(e);
        pressed_ = e->position().x();
        dragging_ = false;
    }
    void mouseMoveEvent(QMouseEvent* e) override
    {
        if (pressed_ >= 0) {
            if (std::abs(e->position().x() - pressed_) >= 4) dragging_ = true;
            if (dragging_) holdAt(barTime(e->position().x()));
            return;
        }
        hover(stepBar().contains(e->position()) ? QString("s%1").arg(stepAt(e->position().x())) : linkAt(e->position()));
        const auto tip = tipAt(e->position());
        setToolTip(tip.contains('<') ? Qt::convertFromPlainText(tip) : tip);  // a name is never markup
    }
    void mouseReleaseEvent(QMouseEvent* e) override
    {
        if (e->button() != Qt::LeftButton) return;
        if (std::exchange(pressed_, -1.) >= 0) {
            const int step = stepAt(e->position().x());
            // Without animations a step is still a picture to look at: the block as it is once the step is done.
            if (calm()) return holdAt(dragging_ ? barTime(e->position().x()) : step == Chain ? Whole : StepAt[step + 1] - 1);
            return playFrom(dragging_ ? barTime(e->position().x()) : StepAt[step]);
        }
        const auto link = linkAt(e->position());
        if (!link.isEmpty() && onLink) onLink(link);
    }
    void paintEvent(QPaintEvent*) override
    {
        QElapsedTimer cost;
        cost.start();
        ++frames_;
        QPainter p(this);
        p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
        if (!life_.height) {
            panel(p);
            p.setFont(ChartTextFont(14));
            p.setPen(QColor("#9fc4c4"));
            p.drawText(rect().adjusted(24, 24, -24, -24), Qt::AlignCenter | Qt::TextWordWrap, empty_);
            return;
        }
        const int t = instant();
        // What does not move is painted once: each image of a movement only lays it down.
        const double sharp = devicePixelRatioF();
        if (ground_.isNull() || groundFor_ != hover_ || ground_.devicePixelRatio() != sharp) {
            ground_ = QPixmap(size() * sharp);
            ground_.setDevicePixelRatio(sharp);
            ground_.fill(Qt::transparent);
            groundFor_ = hover_;
            QPainter g(&ground_);
            g.setRenderHint(QPainter::Antialiasing);
            drawGround(g);
        }
        p.drawPixmap(0, 0, ground_);
        if (!life_.live && t >= SealMs) for (const auto& l : lanes_) if (l.owner == life_.finder) ribbon(p, l.box.right(), l.box.center().y(), block_.left(), portY(l.box.center().y()), 0, QColor("#ffd700"), true);
        drawSides(p, t);
        if (life_.live) drawBuilt(p);
        else { drawBlock(p, t); drawChain(p, t, 0, 2); drawFlights(p, t); drawSteps(p, t); }
        paintNs_ = cost.nsecsElapsed();
    }

private:
    void panel(QPainter& p) const
    {
        p.setPen(QPen(QColor("#17434d"), 1));
        p.setBrush(QColor("#061b22"));
        p.drawRoundedRect(QRectF(rect()).adjusted(.5, .5, -.5, -.5), 8, 8);
    }
    void drawGround(QPainter& p)
    {
        panel(p);
        // What each side is.
        p.setFont(ChartTextFont(12, true));
        p.setPen(QColor("#9fc4c4"));
        p.drawText(QRectF(14, 8, left_.width(), 18), Qt::AlignLeft | Qt::AlignVCenter, life_.live ? "MINERS AT WORK" : "TICKETS FROM");
        p.drawText(QRectF(right_.left(), 8, right_.width(), 18), Qt::AlignRight | Qt::AlignVCenter, life_.live ? "PAID BY THIS BLOCK" : "COINS TO");
        // The ribbons: as wide as the share they carry.
        double work = 0, coins = 0;
        for (const auto& l : lanes_) work += l.tickets.size() + .5 * l.audits;
        for (const auto& r : payees_) coins += double(weight(r));
        for (const auto& l : lanes_) {
            const double share = work > 0 ? (double(l.tickets.size()) + .5 * l.audits) / work : 0., y = l.box.center().y();
            ribbon(p, l.box.right(), y, block_.left(), portY(y), share, QColor("#2f7d80"), hover_ == "m" + l.owner);
        }
        for (const auto& r : payees_) {
            const double y = r.box.center().y();
            ribbon(p, block_.right(), portY(y), r.box.left(), y, coins > 0 ? double(weight(r)) / coins : 0., life_.live ? QColor("#5b6a4a") : QColor("#8d7b1e"), hover_ == "m" + r.payee.owner);
        }
        if (life_.live) drawFrame(p);
        drawChain(p, Whole, life_.live ? 0 : 2, 99);
    }
    static constexpr int MostDots = 24;
    // The film of a block: when each thing starts, and how long it flies.
    static constexpr int TicketMs = 760, AuditMs = 640, GoldAt = 5000, GoldMs = 650, SealMs = GoldAt + GoldMs, CoinMs = 680, JoinAt = 8150, JoinMs = 760;
    struct LaneBox { QString owner; QVector<int> tickets; int audits{}; QRectF box; int more{}; };
    struct PayeeBox { BlockLife::Payee payee; QRectF box; int more{}; int paidAt{}; };
    struct Column { int count{}, more{}; QRectF box; };
    struct Hop { QString owner; int ticket, slot, at; };
    struct Coin { int payee; MeritTier tier; bool audit; int at; };
    struct Hand { QString auditor, ticket; };

    static double weight(const PayeeBox& r)
    {
        const auto& p = r.payee;
        return p.waiting ? 1. : p.coins > 0 ? double(p.coins) : double(p.rosettes[0] * 16 + p.rosettes[1] * 4 + p.rosettes[2]);
    }
    QString nameOf(const QString& owner) const
    {
        const auto text = name ? name(owner) : owner.left(10);
        return mine.contains(owner) ? text + QStringLiteral(" · You") : text;
    }
    void playFrom(int ms) { held_ = -1; from_ = std::clamp(ms, 0, Whole - 1); film_.play(Whole - from_, QEasingCurve::Linear); }
    void rest() { held_ = -1; pressed_ = -1; film_.finish(); news_.finish(); settle(); }
    void settle() { changed_.clear(); handed_.clear(); stood_.clear(); }
    int newsTime() const { return news_.moving() ? int(news_.at() * newsMs_) : newsMs_; }

    // ---- Where everything stands, for this size ----
    void build()
    {
        ground_ = sides_ = {};
        stamps_.clear();
        lanes_.clear();
        payees_.clear();
        const double w = width(), h = height(), top = life_.live ? 28 : 34, bottom = h - 44;
        const double side = life_.live ? std::clamp(w * .21, 150., 260.) : std::clamp(w * .28, 150., 340.);
        left_ = QRectF(12, top, side, std::max(20., bottom - top));
        right_ = QRectF(w - 12 - side, top, side, left_.height());
        const double card = life_.live ? std::max(120., w - 2 * side - 24 - std::clamp(w * .08, 36., 96.)) : std::clamp(w * .3, 160., 300.);
        const double tall = life_.live ? left_.height() : std::min(240., left_.height());
        block_ = QRectF((w - card) / 2, top + (left_.height() - tall) / 2, card, tall);
        QHash<QString, int> at;
        const auto lane = [&](const QString& owner) -> LaneBox& {
            if (!at.contains(owner)) { at.insert(owner, int(lanes_.size())); LaneBox l; l.owner = owner; lanes_.append(l); }
            return lanes_[at[owner]];
        };
        for (int i = 0; i < life_.tickets.size(); ++i) {
            lane(life_.tickets[i].owner).tickets.append(i);
            for (const auto& a : life_.tickets[i].auditors + life_.tickets[i].held) if (!a.isEmpty()) ++lane(a).audits;
        }
        if (!life_.live && !life_.finder.isEmpty()) lane(life_.finder);
        std::stable_sort(lanes_.begin(), lanes_.end(), [this](const LaneBox& a, const LaneBox& b) {
            const bool x = a.owner == life_.finder && !life_.live, y = b.owner == life_.finder && !life_.live;
            return x != y ? x : a.tickets.size() != b.tickets.size() ? a.tickets.size() > b.tickets.size() : a.audits > b.audits;
        });
        for (const auto& one : life_.payees) { PayeeBox b; b.payee = one; payees_.append(b); }
        fold(lanes_, [](LaneBox& into, const LaneBox& l) { into.tickets += l.tickets; into.audits += l.audits; into.owner.clear(); });
        fold(payees_, [](PayeeBox& into, const PayeeBox& r) {
            into.payee.coins += r.payee.coins;
            into.payee.audit += r.payee.audit;
            into.payee.golds += r.payee.golds;
            for (int c = 0; c < 3; ++c) into.payee.rosettes[c] += r.payee.rosettes[c];
            into.payee.owner.clear();
        });
        place(lanes_, left_);
        place(payees_, right_);
        if (life_.live) buildColumns(); else { buildCells(); writeFilm(); }
        update();
    }
    static constexpr double RowHeight = 42, RowGap = 4;
    // Nobody named above it: the only box is everybody, not "the others".
    static QString others(int more, qsizetype boxes) { return QString(boxes > 1 ? "%1 other miners" : "%1 miners").arg(more); }
    // Whoever finds the next Gold may be one of those who wait for a rosette: never counted as one person more.
    QString payeeGroup(const BlockLife::Payee& p, int more) const
    {
        if (!p.waiting || !p.golds) return others(more, payees_.size());
        return QString(more == 2 ? "Gold + %1 recipient" : "Gold + %1 recipients").arg(more - 1);
    }
    // More miners than there is room for: the last box holds all the others, and says how many.
    template <class T, class Join> void fold(QVector<T>& rows, Join join) const
    {
        const int room = std::max(1, int((left_.height() + RowGap) / (RowHeight + RowGap)));
        if (rows.size() <= room) return;
        T last = rows[room - 1];
        for (int i = room; i < rows.size(); ++i) join(last, rows[i]);
        last.more = int(rows.size()) - room + 1;
        if (last.more == 1) last.more = 0;
        rows.resize(room);
        rows[room - 1] = last;
    }
    template <class T> static void place(QVector<T>& rows, const QRectF& area)
    {
        const double total = double(rows.size()) * (RowHeight + RowGap) - RowGap;
        double y = area.top() + std::max(0., (area.height() - total) / 2);
        for (auto& r : rows) { r.box = QRectF(area.left(), y, area.width(), std::min(RowHeight, area.height())); y += RowHeight + RowGap; }
    }
    // The cell of a ticket: with its two audits when there is room, then its number alone, then a square.
    struct Grid {
        QSizeF cell;
        double gap{};
        int across{1}, down{1};
        Grid(QSizeF size, double space, const QSizeF& area) : cell(size), gap(space), across(int((area.width() + space) / (size.width() + space))), down(int((area.height() + space) / (size.height() + space))) {}
        int room() const { return std::max(0, across) * std::max(0, down); }
        QRectF at(int i, QPointF corner) const { return {corner + QPointF((i % across) * (cell.width() + gap), (i / across) * (cell.height() + gap)), cell}; }
    };
    Grid gridFor(int most, const QSizeF& area, bool audits) const
    {
        qsizetype digits = 4;
        for (const auto& t : life_.tickets) digits = std::max(digits, t.number.size());
        const double number = std::ceil(std::max(48., digits * 7.4 + 14));
        QVector<Grid> sizes;
        if (audits) sizes << Grid({std::max(70., number), 44}, 6, area);
        sizes << Grid({number, 24}, 5, area) << Grid({14, 14}, 4, area) << Grid({8, 8}, 3, area);
        for (const auto& g : sizes) if (g.room() >= most) return g;
        auto last = sizes.last();
        last.across = std::max(1, last.across);
        return last;
    }
    void buildCells()
    {
        const int n = int(life_.tickets.size());
        const bool low = block_.height() < 150;
        const QRectF area = block_.adjusted(12, 30, -12, low ? -24 : -48);
        cells_.fill({}, n);
        cellsMore_ = 0;
        if (!n || area.height() < 8) { cellsMore_ = n; return; }
        const auto grid = gridFor(n, area.size(), true);
        const int shown = std::min(n, grid.room()), across = std::min(grid.across, shown), rows = (shown + grid.across - 1) / grid.across;
        // On whole pixels: the kept pictures stay sharp.
        const QPointF corner(std::floor(area.center().x() - (across * (grid.cell.width() + grid.gap) - grid.gap) / 2), std::floor(area.center().y() - (rows * (grid.cell.height() + grid.gap) - grid.gap) / 2));
        for (int i = 0; i < shown; ++i) cells_[i] = grid.at(i, corner);
        cellsMore_ = n - shown;
    }
    static int columnOf(const QString& stage) { const int r = rank(stage); return r == 5 ? 2 : r == 0 || r == 1 ? 0 : 1; }
    void buildColumns()
    {
        const int n = int(life_.tickets.size());
        cells_.fill({}, n);
        cellsMore_ = 0;
        QVector<int> order(n);
        std::iota(order.begin(), order.end(), 0);
        // The newest ticket first, as in tab 02.
        std::sort(order.begin(), order.end(), [this](int a, int b) {
            const auto &x = life_.tickets[a].number, &y = life_.tickets[b].number;
            return x.size() != y.size() ? x.size() > y.size() : x > y;
        });
        for (auto& c : columns_) c.count = c.more = 0;
        for (const auto& t : life_.tickets) ++columns_[columnOf(t.stage)].count;
        const QRectF in = block_.adjusted(10, 32, -10, -10);
        const double gap = 8, wide = (in.width() - 2 * gap) / 3;
        for (int k = 0; k < 3; ++k) columns_[k].box = QRectF(in.left() + k * (wide + gap), in.top(), wide, std::max(10., in.height()));
        const QSizeF area(wide - 16, columns_[0].box.height() - 34);
        const auto grid = gridFor(std::max({columns_[0].count, columns_[1].count, columns_[2].count}), area, false);
        int used[3]{};
        for (const int i : order) {
            const int k = columnOf(life_.tickets[i].stage), here = used[k]++;
            if (here < grid.room()) cells_[i] = grid.at(here, QPointF(std::floor(columns_[k].box.left()) + 8, std::floor(columns_[k].box.top()) + 28)); else ++columns_[k].more;
        }
    }
    void writeFilm()
    {
        const int n = int(life_.tickets.size());
        ticketAt_.resize(n);
        for (int i = 0; i < n; ++i) ticketAt_[i] = 400 + int(i * (n > 1 ? std::min(330., 1650. / (n - 1)) : 0.));
        audits_.clear();
        checkedAt_.fill({StepAt[Gold] - 160, StepAt[Gold] - 160}, n);  // an audit whose author is not known: checked, without a flight
        for (int i = 0; i < n; ++i) for (int k = 0; k < std::min<int>(2, life_.tickets[i].auditors.size()); ++k) audits_.append({life_.tickets[i].auditors[k], i, k, i * 250 + k * 120});
        const double pace = audits_.isEmpty() ? 1. : std::min(1., 1300. / std::max(1, audits_.last().at));
        for (auto& a : audits_) { a.at = 2900 + int(a.at * pace); checkedAt_[a.ticket][a.slot] = a.at + AuditMs; }
        // At most a dozen rosettes a miner, in the colours it received; the sum itself is never split nor invented.
        coins_.clear();
        int at = 0;
        for (int row = 0; row < payees_.size(); ++row) {
            const auto& r = payees_[row].payee;
            const auto put = [&](MeritTier tier, bool audit) { coins_.append({row, tier, audit, at}); at += 90; };
            for (int i = 0; i < std::min(3, r.golds); ++i) put(MeritTier::Gold, false);
            const MeritTier tiers[]{MeritTier::Silver, MeritTier::Bronze, MeritTier::NearMiss};
            for (int c = 0; c < 3; ++c) for (int i = 0; i < std::min(4, r.rosettes[c]); ++i) put(tiers[c], false);
            if (r.audit > 0) put(MeritTier::Ordinary, true);
            at += 170;
        }
        const double run = coins_.isEmpty() ? 1. : std::min(1., 1150. / std::max(1, coins_.last().at));
        for (auto& c : coins_) { c.at = 6200 + int(c.at * run); payees_[c.payee].paidAt = c.at + CoinMs; }
    }
    double portY(double y) const { return block_.height() <= 36 ? block_.center().y() : std::clamp(y, block_.top() + 18, block_.bottom() - 18); }
    // Where a miner's box lets go of what it sends, and where it takes what it receives.
    QPointF gate(const QString& owner) const
    {
        for (const auto& l : lanes_) if (l.owner == owner) return {l.box.right(), l.box.center().y()};
        return lanes_.isEmpty() || !lanes_.last().more ? QPointF(left_.right(), left_.center().y()) : QPointF(lanes_.last().box.right(), lanes_.last().box.center().y());
    }
    // A ticket that comes into its column: a new one, or one of several that change stage together.
    bool arrives(int i) const
    {
        const auto change = changed_.constFind(life_.tickets[i].number);
        return change != changed_.cend() && (change->isEmpty() || (changed_.size() > 1 && columnOf(*change) != columnOf(life_.tickets[i].stage)));
    }
    // How much of a ticket is seen while several change place together.
    double seen(int i) const
    {
        const auto from = stood_.constFind(life_.tickets[i].number);
        if (!news_.moving() || changed_.size() < 2 || from == stood_.cend() || arrives(i)) return 1;
        const auto way = from->topLeft() - cells_[i].topLeft();
        const double u = newsTime() / double(PlaceMs);
        return std::abs(way.x()) + std::abs(way.y()) < 1 ? 1 : u < Leaves ? 1 - motion::soft(u / Leaves) : motion::soft(motion::part(u, Leaves, .65));
    }
    static constexpr double Leaves = .3;
    // The place a ticket of the block being built is drawn at, now.
    QRectF standing(int i) const
    {
        const auto& to = cells_[i];
        const auto from = stood_.constFind(life_.tickets[i].number);
        if (!news_.moving() || from == stood_.cend() || to.isEmpty()) return to;
        const double u = motion::eased(motion::standard(), newsTime() / double(PlaceMs));
        const auto was = from.value();
        if (changed_.size() > 1) {
            // Several at once would cross each other: each one leaves its place and comes back in the new one.
            return newsTime() < PlaceMs * Leaves && !arrives(i) ? was : to;
        }
        // It hops over the others when it changes column.
        const double hop = std::abs(was.left() - to.left()) > to.width() && changed_.contains(life_.tickets[i].number) ? 10 * std::sin(M_PI * u) : 0;
        return {motion::between(was.left(), to.left(), u), motion::between(was.top(), to.top(), u) - hop, motion::between(was.width(), to.width(), u), motion::between(was.height(), to.height(), u)};
    }

    // ---- The drawing ----
    // The way between a miner and the block, as wide as the share it carries: brighter towards where things go.
    static void ribbon(QPainter& p, double x1, double y1, double x2, double y2, double share, QColor color, bool strong)
    {
        QPainterPath path(QPointF(x1, y1));
        const double mid = (x1 + x2) / 2;
        path.cubicTo(mid, y1, mid, y2, x2, y2);
        QLinearGradient along(x1, 0, x2, 0);
        along.setColorAt(0, motion::faded(color, strong ? .55 : .16));
        along.setColorAt(1, motion::faded(color, strong ? .95 : .52));
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(QBrush(along), 1.4 + share * 13, Qt::SolidLine, Qt::FlatCap));
        p.drawPath(path);
        if (share * 13 < 3) return;
        QLinearGradient core(x1, 0, x2, 0);
        core.setColorAt(0, motion::faded(color.lighter(150), .10));
        core.setColorAt(1, motion::faded(color.lighter(165), .60));
        p.setPen(QPen(QBrush(core), 1.1, Qt::SolidLine, Qt::FlatCap));
        p.drawPath(path);
    }
    static void box(QPainter& p, const QRectF& r, bool lit, const QColor& edge, const QColor& tint = QColor("#69efc5"), double light = 0)
    {
        const auto in = r.adjusted(.5, .5, -.5, -.5);
        material::shadow(p, in, 7, 4);
        material::plate(p, in, 7, lit ? QColor("#69efc5") : edge, lit ? 1.4 : 1, tint, lit ? std::max(light, .35) : light);
    }
    // One ticket. first, second: how far the check mark of each audit is drawn.
    static void drawTicket(QPainter& p, const QRectF& r, const QString& number, const QColor& color, double first, double second, bool hollow, bool lit)
    {
        const QColor done = stageColor("audits_passed");
        if (r.width() < 40) {  // too many for a number: a square, brighter with each audit
            const double strength = hollow ? 0. : .35 + .3 * first + .3 * second;
            p.setPen(QPen(lit ? QColor("#e8fffb") : color, lit ? 1.8 : 1.1));
            p.setBrush(motion::faded(color, strength));
            p.drawRoundedRect(r.adjusted(.5, .5, -.5, -.5), 2, 2);
            return;
        }
        const auto in = r.adjusted(.7, .7, -.7, -.7);
        if (hollow) { material::well(p, in, 5); p.setPen(QPen(lit ? QColor("#e8fffb") : color, lit ? 1.8 : 1.2)); p.setBrush(Qt::NoBrush); p.drawRoundedRect(in, 5, 5); }
        else material::plate(p, in, 5, lit ? QColor("#e8fffb") : color, lit ? 1.8 : 1.2, color, .8);
        const bool large = r.height() > 36;
        p.setFont(ChartTextFont(large ? 13 : 12));
        p.setPen(QColor("#e8fffb"));
        p.drawText(large ? QRectF(r.left(), r.top() + 4, r.width(), 18) : r, Qt::AlignCenter, number);
        if (!large) return;
        const double u[]{first, second};
        for (int k = 0; k < 2; ++k) {
            const QPointF at(r.center().x() - 9 + 18 * k, r.bottom() - 12);
            // An audit still to come is an empty place; one handed in fills it with light, and its mark is cut in it.
            const double full = motion::soft(u[k] * 2), size = 5.6 + 1.5 * motion::bump(u[k], 0, 1);
            p.setPen(QPen(QColor("#45686e"), 1.1));
            p.setBrush(QColor(2, 14, 18, 150));
            p.drawEllipse(at, 5.4, 5.4);
            if (full <= 0) continue;
            p.setPen(Qt::NoPen);
            p.setBrush(motion::faded(done, full));
            p.drawEllipse(at, size, size);
            motion::drawCheck(p, at, .66, motion::part(u[k], .2, 1), QColor("#05231f"), 1.8);
        }
    }
    // The same ticket, from a picture kept until the layout changes: hundreds of them cost nothing to lay down.
    void stamp(QPainter& p, const QRectF& r, const QString& number, const QColor& color, bool first, bool second, bool hollow, bool lit)
    {
        const auto key = std::pair(r.width() < 40 ? QString() : number, quint64(color.rgba()) << 4 | quint64(first) << 3 | quint64(second) << 2 | quint64(hollow) << 1 | quint64(lit));
        auto& kept = stamps_[key];
        const double sharp = devicePixelRatioF();
        if (kept.isNull() || kept.devicePixelRatio() != sharp) {
            kept = QPixmap((r.size() * sharp).toSize());
            kept.setDevicePixelRatio(sharp);
            kept.fill(Qt::transparent);
            QPainter g(&kept);
            g.setRenderHint(QPainter::Antialiasing);
            drawTicket(g, QRectF(QPointF(), r.size()), number, color, first, second, hollow, lit);
        }
        if (r.width() < 40) p.drawPixmap(r.topLeft().toPoint(), kept); else p.drawPixmap(r.topLeft(), kept);
    }
    static void rosette(QPainter& p, MeritTier tier, QPointF at, double size)
    {
        p.save();
        p.translate(at);
        p.scale(size / 24, size / 24);
        gapRosetteIcon(tier, false).paint(&p, QRect(-12, -14, 24, 28));
        p.restore();
    }
    // Something that flies: the tail follows the way it really came.
    static void dot(QPainter& p, QPointF from, QPointF to, double u, double seed, double seconds, const QColor& color, double radius, double freedom)
    {
        const double seen = std::min(1., 9 * u);
        material::comet(p, [&](int k) { return livingFlowPoint(from, to, std::max(0., u - .021 * k), seed, seconds - .013 * k, freedom); }, color, radius, seen);
    }
public:
    // What a miner did in the block, whole at any width: the words before the numbers go first (the gold rosette beside them
    // says the same), then the letters get smaller. No number is ever cut.
    static QString laneLine(QFont& font, const QStringList& numbers, bool finder, int room)
    {
        const auto fits = [&](const QString& text) { return QFontMetrics(font).horizontalAdvance(text) <= room; };
        auto last = numbers.join(" · ");
        if (finder) for (const auto* said : {"found the Gold", "Gold"}) if (const auto text = (QStringList{said} + numbers).join(" · "); fits(text) || numbers.isEmpty()) { last = text; break; }
        for (int size = font.pixelSize() - 1; !fits(last) && size >= 8; --size) font.setPixelSize(size);
        return last;
    }
private:
    // The miners on both sides change a few times in a film: they are painted again only at an instant that changes them.
    void drawSides(QPainter& p, int t)
    {
        if (life_.live) {
            for (const auto& l : lanes_) drawLane(p, l, t);
            for (const auto& r : payees_) drawPayee(p, r, t);
            return;
        }
        // While something moves there, a picture kept for one frame would cost more than it saves.
        const auto within = [t](int from, int to) { return t > from && t < to; };
        if (within(GoldAt - 250, GoldAt + 450) || std::any_of(payees_.cbegin(), payees_.cend(), [&](const auto& r) { return within(r.paidAt, r.paidAt + 700); })) {
            sides_ = {};
            for (const auto& l : lanes_) drawLane(p, l, t);
            for (const auto& r : payees_) drawPayee(p, r, t);
            return;
        }
        QString key = hover_ + QString("|%1|%2").arg(std::clamp(t, GoldAt - 250, GoldAt + 450)).arg(devicePixelRatioF());
        if (t < StepAt[Audits]) key += QString("|%1").arg(std::count_if(ticketAt_.cbegin(), ticketAt_.cend(), [t](int at) { return t < at; }));
        for (const auto& r : payees_) key += QString("|%1").arg(std::clamp(t, r.paidAt, r.paidAt + 700));
        if (sides_.isNull() || key != sidesFor_) {
            sidesFor_ = key;
            sides_ = QPixmap(size() * devicePixelRatioF());
            sides_.setDevicePixelRatio(devicePixelRatioF());
            sides_.fill(Qt::transparent);
            QPainter g(&sides_);
            g.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
            for (const auto& l : lanes_) drawLane(g, l, t);
            for (const auto& r : payees_) drawPayee(g, r, t);
        }
        p.drawPixmap(0, 0, sides_);
    }
    void drawLane(QPainter& p, const LaneBox& l, int t) const
    {
        const bool finder = !life_.live && l.owner == life_.finder && !l.owner.isEmpty() && t >= GoldAt - 250;
        const double found = finder ? motion::part(t, GoldAt - 250, GoldAt + 250) : 0.;
        box(p, l.box, !l.owner.isEmpty() && hover_ == "m" + l.owner, motion::between(QColor("#1d4f59"), QColor("#a08a14"), found), QColor("#ffd700"), .8 * found);
        if (finder) material::gleam(p, l.box, 7, QColor("#fff3b0"), motion::part(t, GoldAt - 250, GoldAt + 450), .4);
        const auto in = l.box.adjusted(10, 3, -10, -3);
        double room = in.width();
        if (finder) { gapRosetteIcon(MeritTier::Gold, false).paint(&p, QRect(int(in.right()) - 16, int(in.center().y()) - 9, 16, 19)); room -= 22; }
        // The tickets it has not handed over yet.
        int left = 0;
        if (!life_.live && t < StepAt[Audits]) for (const int i : l.tickets) left += t < ticketAt_[i];
        for (int k = 0; k < std::min(left, 5); ++k) material::plate(p, QRectF(in.right() - 9.5 - k * 12, in.top() + 5.5, 9, 7), 2, stageColor("pending_audits"), 1.1, stageColor("pending_audits"), 1);
        if (left) room -= std::min(left, 5) * 12 + 4;
        p.setFont(ChartTextFont(13));
        p.setPen(QColor(l.more ? "#9fc4c4" : "#e8fffb"));
        p.drawText(QRectF(in.left(), in.top(), room, 18), Qt::AlignLeft | Qt::AlignVCenter, p.fontMetrics().elidedText(l.more ? others(l.more, lanes_.size()) : nameOf(l.owner), Qt::ElideMiddle, int(room)));
        p.setFont(ChartTextFont(12));
        if (!life_.live) {
            QStringList said;
            if (l.tickets.size()) said << QString("%1 ticket%2").arg(l.tickets.size()).arg(l.tickets.size() > 1 ? "s" : "");
            if (l.audits) said << QString("%1 audit%2").arg(l.audits).arg(l.audits > 1 ? "s" : "");
            p.setPen(QColor(finder ? "#e6cf5a" : "#9fc4c4"));
            QFont small = p.font();
            const auto line = laneLine(small, said, finder, int(in.width() - (finder ? 22 : 0)));
            p.setFont(small);
            p.drawText(QRectF(in.left(), in.top() + 18, in.width(), 17), Qt::AlignLeft | Qt::AlignVCenter, line);
            return;
        }
        if (l.tickets.isEmpty()) {
            p.setPen(QColor("#9fc4c4"));
            p.drawText(QRectF(in.left(), in.top() + 18, in.width(), 17), Qt::AlignLeft | Qt::AlignVCenter, QString(l.audits == 1 ? "%1 audit" : "%1 audits").arg(l.audits));
            return;
        }
        // One dot per ticket; the ones that do not fit are counted.
        const double size = 8, gap = 4;
        const int fits = std::max(1, int((in.width() - 34) / (size + gap))), n = int(l.tickets.size()), shown = std::min(n, fits);
        const double news = news_.moving() ? news_.at() : 1.;
        for (int i = 0; i < shown; ++i) {
            const auto& one = life_.tickets[l.tickets[i]];
            const QRectF at(in.left() + i * (size + gap), in.top() + 22, size, size);
            const auto color = stageColor(one.stage);
            if (news < 1 && changed_.contains(one.number)) {
                p.setPen(QPen(motion::faded(color, .8 * (1 - news)), 1.6));
                p.setBrush(Qt::NoBrush);
                p.drawEllipse(at.center(), 5 + news * 10, 5 + news * 10);
            }
            // As in tab 02: hollow while an auditor holds it, filled once there is something to show.
            if (one.stage == "audits_assigned" || one.stage == "reserved") { p.setPen(QPen(color, 1.6)); p.setBrush(Qt::NoBrush); p.drawEllipse(at.adjusted(1, 1, -1, -1)); }
            else { p.setPen(Qt::NoPen); p.setBrush(color); p.drawEllipse(at); }
        }
        if (n > shown) { p.setPen(QColor("#9fc4c4")); p.drawText(QRectF(in.left() + shown * (size + gap), in.top() + 17, 40, 18), Qt::AlignLeft | Qt::AlignVCenter, QString("+%1").arg(n - shown)); }
    }
    void drawPayee(QPainter& p, const PayeeBox& r, int t) const
    {
        // Before its last rosette arrives, a sum is only outlined: a figure is shown whole or not at all, never partly.
        const double here = life_.live || t >= Whole ? 1. : motion::part(t, r.paidAt, r.paidAt + 280);
        p.save();
        p.setOpacity(motion::between(.36, 1, here));
        const bool hovered = !r.payee.owner.isEmpty() && hover_ == "m" + r.payee.owner;
        box(p, r.box, hovered, r.payee.golds ? QColor("#8a7717") : QColor("#1d4f59"), QColor(r.payee.golds ? "#ffd700" : "#69efc5"), r.payee.golds ? .7 : 0);
        if (!life_.live && t < Whole) {
            const auto light = QColor(r.payee.golds ? "#ffd700" : "#69efc5");
            material::gleam(p, r.box, 7, r.payee.golds ? QColor("#fff3b0") : QColor("#c9fff0"), motion::part(t, r.paidAt, r.paidAt + 700), .42);
            if (const double u = motion::bump(t, r.paidAt, r.paidAt + 700); u > 0) { p.setPen(QPen(motion::faded(light, .8 * u), 1.6)); p.setBrush(Qt::NoBrush); p.drawRoundedRect(r.box.adjusted(.5, .5, -.5, -.5), 7, 7); }
        }
        const auto in = r.box.adjusted(10, 3, -10, -3);
        p.setFont(ChartTextFont(13));
        const auto coins = r.payee.coins > 0 && money ? money(r.payee.coins) : QString();
        const double sum = coins.isEmpty() ? 0 : p.fontMetrics().horizontalAdvance(coins) + 10;
        // The sum is whole or not there: a cut sum is a wrong sum. Its exact value is in the table above.
        const bool fits = sum < in.width() * .68;
        const double room = in.width() - (fits ? sum : 0);
        p.setPen(QColor(r.more ? "#9fc4c4" : "#e8fffb"));
        p.drawText(QRectF(in.left(), in.top(), room, 18), Qt::AlignLeft | Qt::AlignVCenter, p.fontMetrics().elidedText(r.payee.waiting && r.payee.golds && !r.more ? QString(p.fontMetrics().horizontalAdvance("Who finds the Gold") <= room ? "Who finds the Gold" : "Its finder") : r.more ? payeeGroup(r.payee, r.more) : nameOf(r.payee.owner), Qt::ElideMiddle, int(room)));
        if (fits && here > 0) { p.setPen(motion::faded(QColor(r.payee.golds ? "#ffd700" : "#e8fffb"), here)); p.drawText(QRectF(in.left(), in.top(), in.width(), 18), Qt::AlignRight | Qt::AlignVCenter, coins); }
        double x = in.left();
        const double y = in.top() + 18;
        p.setFont(ChartTextFont(12));
        const auto put = [&](const QIcon& icon, const QString& text) {
            if (x > in.right() - 20) return;
            icon.paint(&p, QRect(int(x), int(y), 14, 17));
            x += 16;
            p.setPen(QColor("#9fc4c4"));
            p.drawText(QRectF(x, y, 70, 17), Qt::AlignLeft | Qt::AlignVCenter, text);
            x += p.fontMetrics().horizontalAdvance(text) + 9;
        };
        if (r.payee.golds) put(gapRosetteIcon(MeritTier::Gold, false), "Gold");
        const MeritTier tiers[]{MeritTier::Silver, MeritTier::Bronze, MeritTier::NearMiss};
        for (int c = 0; c < 3; ++c) if (r.payee.rosettes[c]) put(gapRosetteIcon(tiers[c], false), QString::number(r.payee.rosettes[c]));
        if (r.payee.audit > 0) { p.setPen(stageColor("audits_committed")); p.drawText(QRectF(x, y, 90, 17), Qt::AlignLeft | Qt::AlignVCenter, "audit pay"); }
        p.restore();
    }
    // A block of the chain, with its tickets in it.
    void drawBlock(QPainter& p, int t)
    {
        using namespace motion;
        const double seal = part(t, SealMs, SealMs + 420), flash = bump(t, SealMs - 60, SealMs + 900);
        const QRectF b = block_;
        const QColor shine("#ffd700"), mint("#69efc5");
        material::shadow(p, b, 10, 10);
        if (flash > 0) drawGlow(p, b.center(), b.width() * .95, shine, .5 * flash);
        // Hollow while it fills up, its outline closing with each ticket and each audit that comes in; then the Gold seals it.
        if (seal < 1) material::well(p, b, 10);
        if (seal > 0) { p.save(); p.setOpacity(p.opacity() * seal); material::plate(p, b, 10, {}, 0, shine, .5); p.restore(); }
        if (seal < 1) drawEdge(p, b, 10, 0, filled(t), faded(mint, .85 * (1 - seal)), 2);
        if (seal > 0) {
            p.setPen(QPen(faded(material::golden(mint, seal), .5 + .5 * std::max(flash, 0.)), 1.5 + .9 * flash));
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(b, 10, 10);
            material::gleam(p, b, 10, QColor("#fff3b0"), part(t, SealMs + 60, SealMs + 820), .5);
        }
        const auto in = b.adjusted(12, 5, -12, -5);
        const bool low = b.height() < 150;
        p.setFont(ChartTextFont(15, true));
        p.setPen(QColor("#e8fffb"));
        p.drawText(QRectF(in.left(), in.top(), in.width(), 22), Qt::AlignCenter, QString("Block %1").arg(life_.height));
        for (int i = 0; i < cells_.size(); ++i) {
            const auto& r = cells_[i];
            if (r.isEmpty() || t >= ticketAt_[i] + TicketMs) continue;
            material::well(p, r.adjusted(.5, .5, -.5, -.5), std::min(5., r.width() / 4));
        }
        drawComing(p, t); // behind those that have landed: their numbers stay readable
        for (int i = 0; i < cells_.size(); ++i) if (!cells_[i].isEmpty() && t >= ticketAt_[i] + TicketMs) drawCell(p, i, t);
        // What it holds so far, in the words of the final picture.
        const int n = int(life_.tickets.size());
        int arrived = 0, audited = 0, audits = 0;
        for (int i = 0; i < n; ++i) { arrived += t >= ticketAt_[i] + TicketMs; for (int k = 0; k < 2; ++k) audited += t >= checkedAt_[i][k]; audits += 2; }
        const auto count = !n ? QString("no ticket settled") : arrived < n ? QString("%1 of %2 tickets").arg(arrived).arg(n) : audited < audits ? QString("%1 · %2 of %3 audits").arg(tickets(n)).arg(audited).arg(audits) : tickets(n) + " settled";
        const bool gold = !life_.finder.isEmpty() && std::isfinite(life_.merit);
        const auto merit = gold ? QString("gap %1 · merit %2").arg(life_.gap).arg(life_.merit, 0, 'f', 3) : QString();
        const int waiting = life_.inscribed[0] + life_.inscribed[1] + life_.inscribed[2];
        p.setFont(ChartTextFont(12));
        p.setPen(QColor("#9fc4c4"));
        auto line = count;
        if (seal >= 1 && waiting && !low) { const auto more = QString("%1 · %2 %3 inscribed").arg(count).arg(waiting).arg(waiting == 1 ? "rosette" : "rosettes"); if (p.fontMetrics().horizontalAdvance(more) <= in.width()) line = more; }
        const double base = in.bottom() - 18;
        if (!low || !gold || seal <= 0) p.drawText(QRectF(in.left(), low ? base : base - 20, in.width(), 18), Qt::AlignCenter, p.fontMetrics().elidedText(line, Qt::ElideRight, int(in.width())));
        if (gold && seal > 0) {
            p.setFont(ChartTextFont(low ? 12 : 14, true));
            p.setPen(motion::faded(QColor("#ffd700"), seal));
            p.drawText(QRectF(in.left(), base, in.width(), 18), Qt::AlignCenter, low ? tickets(n) + " · " + merit : merit);
        }
        if (!life_.finder.isEmpty() && t >= SealMs) {
            material::ripple(p, corner(), 10, 54, shine, part(t, SealMs, SealMs + 620), 2.4);
            material::sparks(p, corner(), low ? 38 : 58, shine, part(t, SealMs, SealMs + 780));
            // It is pressed on the block: large, then a little too small, then right.
            const double u = part(t, SealMs, SealMs + 460), press = u >= 1 ? 1. : 1 + std::pow(2., -8 * u) * std::cos(u * 9) * .55;
            rosette(p, MeritTier::Gold, corner(), (low ? 26 : 32) * press);
        }
    }
    // The share of what this block takes that has come in at this instant: its tickets, then their audits.
    double filled(int t) const
    {
        const int n = int(ticketAt_.size());
        if (!n) return t >= StepAt[Gold] ? 1. : 0.;
        double in = 0;
        for (int i = 0; i < n; ++i) {
            in += motion::part(t, ticketAt_[i] + TicketMs - 80, ticketAt_[i] + TicketMs + 160);
            for (int k = 0; k < 2; ++k) in += motion::part(t, checkedAt_[i][k] - 40, checkedAt_[i][k] + 200);
        }
        return in / (3. * n);
    }
    static QString tickets(int n) { return QString("%1 ticket%2").arg(n).arg(n == 1 ? "" : "s"); }
    QPointF corner() const { return block_.topRight() + QPointF(-6, 6); }
    void drawCell(QPainter& p, int i, int t)
    {
        const auto& one = life_.tickets[i];
        const auto check = [&](int k) { return motion::part(t, checkedAt_[i][k] - 40, checkedAt_[i][k] + 200); };
        const double whole = motion::part(t, std::max(checkedAt_[i][0], checkedAt_[i][1]), std::max(checkedAt_[i][0], checkedAt_[i][1]) + 260);
        const double a = check(0), b = check(1);
        const auto color = motion::between(stageColor("pending_audits"), stageColor("audits_passed"), whole);
        const bool lit = hover_ == "t" + one.number;
        if ((a <= 0 || a >= 1) && (b <= 0 || b >= 1) && (whole <= 0 || whole >= 1)) stamp(p, cells_[i], one.number, color, a > 0, b > 0, false, lit);
        else drawTicket(p, cells_[i], one.number, color, a, b, false, lit);
        // It has just landed; an audit has just been handed in; both are there.
        const auto& r = cells_[i];
        const auto shine = [&](double u, const QColor& light) { if (u <= 0) return; p.setPen(QPen(motion::faded(light, u), 1 + 1.4 * u)); p.setBrush(Qt::NoBrush); p.drawRoundedRect(r.adjusted(.7, .7, -.7, -.7), std::min(5., r.width() / 4), std::min(5., r.width() / 4)); };
        shine(.8 * (1 - motion::part(t, ticketAt_[i] + TicketMs, ticketAt_[i] + TicketMs + 320)), QColor("#fff0cf"));
        if (r.width() < 40) return;
        if (r.height() > 36) for (int k = 0; k < 2; ++k) material::ripple(p, {r.center().x() - 9 + 18 * k, r.bottom() - 12}, 5, 15, stageColor("audits_passed"), motion::part(t, checkedAt_[i][k], checkedAt_[i][k] + 420), 1.4);
        const int done = std::max(checkedAt_[i][0], checkedAt_[i][1]);
        material::gleam(p, r, 5, QColor("#d8fff3"), motion::part(t, done + 40, done + 520), .42);
    }
    // The tickets on their way to the block at this instant of the film.
    void drawComing(QPainter& p, int t) const
    {
        if (t >= Whole) return;
        const double seconds = t / 1000.;
        for (int i = 0; i < ticketAt_.size(); ++i) {
            const double u = double(t - ticketAt_[i]) / TicketMs;
            if (u <= 0 || u >= 1) continue;
            const auto to = cells_[i].isEmpty() ? QRectF(block_.center() - QPointF(4, 4), QSizeF(8, 8)) : cells_[i];
            const auto at = livingFlowPoint(gate(life_.tickets[i].owner), to.center(), u, flowSeed(std::uint32_t(i) * 2654435761u + 7u), seconds, 24);
            // It comes nearer, flies over the block a little larger than its place, and lands.
            const double size = motion::between(.3, 1, motion::soft(u * 1.35)) + .13 * motion::bump(u, .45, 1), high = motion::bump(u, 0, 1);
            const QRectF card(-to.width() / 2, -to.height() / 2, to.width(), to.height());
            p.save();
            p.setOpacity(std::min(1., 6 * u));
            p.translate(at - QPointF(0, 7 * high));
            p.scale(size, size);
            material::shadow(p, card, 5, 3 + 11 * high);
            drawTicket(p, card, life_.tickets[i].number, stageColor("pending_audits"), 0, 0, false, false);
            p.restore();
        }
    }
    // The audits, the Gold and the coins on their way.
    void drawFlights(QPainter& p, int t) const
    {
        if (t >= Whole) return;
        const double seconds = t / 1000.;
        for (int k = 0; k < audits_.size(); ++k) {
            const auto& a = audits_[k];
            const double u = double(t - a.at) / AuditMs;
            if (u <= 0 || u >= 1) continue;
            const auto& r = cells_[a.ticket];
            const auto to = r.isEmpty() ? block_.center() : r.height() > 36 ? QPointF(r.center().x() - 9 + 18 * a.slot, r.bottom() - 12) : r.center();
            dot(p, gate(a.owner), to, u, flowSeed(std::uint32_t(k) * 2654435761u + 11u), seconds, stageColor("audits_committed"), 3, 18);
        }
        if (const double u = double(t - GoldAt) / GoldMs; u > 0 && u < 1 && !life_.finder.isEmpty()) {
            const auto way = [&](int k) { return livingFlowPoint(gate(life_.finder), corner(), std::max(0., u - .024 * k), .42, seconds - .016 * k, 20); };
            material::comet(p, way, QColor("#ffd700"), 7, .8, 14);
            motion::drawGlow(p, way(0), 34, QColor("#ffd700"), .9);
            rosette(p, MeritTier::Gold, way(0), 22 + 26 * motion::soft(u));
        }
        for (int k = 0; k < coins_.size(); ++k) {
            const auto& c = coins_[k];
            const double u = double(t - c.at) / CoinMs;
            if (u <= 0 || u >= 1) continue;
            const auto& r = payees_[c.payee].box;
            const QPointF from(block_.right() - 10, block_.center().y()), to(r.left(), r.center().y());
            const double seed = flowSeed(std::uint32_t(k) * 2654435761u + 13u);
            if (c.audit) { dot(p, from, to, u, seed, seconds, stageColor("audits_committed"), 3.4, 16); continue; }
            const auto way = [&](int k) { return livingFlowPoint(from, to, std::max(0., u - .02 * k), seed, seconds - .013 * k, 16); };
            material::comet(p, way, meritColor(c.tier), 3.6, .7 * std::min(1., 8 * u));
            rosette(p, c.tier, way(0), 17 + 3 * motion::bump(u, 0, 1));
        }
        // The block goes down to its place in the chain.
        if (const double u = double(t - JoinAt) / JoinMs; u > 0 && u < 1 && !chain_.isEmpty()) {
            // A copy of the sealed block gets small on its way down, and lands as a link.
            const double v = motion::eased(motion::standard(), u), small = motion::part(v, .55, 1);
            const auto& to = chain_.first();
            const QRectF now(motion::between(block_.left(), to.left(), v), motion::between(block_.top(), to.top(), v), motion::between(block_.width(), to.width(), v), motion::between(block_.height(), to.height(), v));
            p.save();
            p.setOpacity(std::min(1., 5 * u) * motion::between(.72, 1, v));
            material::shadow(p, now, motion::between(10, 6, v), 12 * (1 - v) + 3);
            material::plate(p, now, motion::between(10, 6, v), QColor("#ffd700"), 1.6, QColor("#ffd700"), .8);
            QFont large = ChartTextFont(motion::between(26, 12, v) + .5, small > .5);
            p.setFont(large);
            p.setPen(QColor("#ffe45c"));
            p.drawText(now, Qt::AlignCenter, QString::number(life_.height));
            p.restore();
        }
    }
    // The steps, and how far the film is. A click goes back to a step, the hand can drag it.
    void drawSteps(QPainter& p, int t) const
    {
        const auto bar = stepBar();
        if (bar.width() < 80) return;
        static const char* const names[]{"Tickets", "Audits", "Gold", "Payments", "Chain"};
        const double y = bar.bottom() - 4;
        const double x = bar.left() + bar.width() * t / Whole;
        const bool playing = t < Whole;
        p.setPen(QPen(QColor("#0f323a"), 4, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(bar.left(), y), QPointF(bar.right(), y));
        if (playing && x > bar.left()) {
            QLinearGradient done(bar.left(), 0, x, 0);
            done.setColorAt(0, QColor("#1f6f68"));
            done.setColorAt(1, QColor("#69efc5"));
            p.setPen(QPen(QBrush(done), 4, Qt::SolidLine, Qt::RoundCap));
            p.drawLine(QPointF(bar.left(), y), QPointF(x, y));
        }
        for (int k = 0; k < 5; ++k) {
            const double at = bar.left() + bar.width() * StepAt[k] / Whole, next = k < 4 ? bar.left() + bar.width() * StepAt[k + 1] / Whole : bar.right() + 12;
            const bool now = playing && t >= StepAt[k] && (k == 4 || t < StepAt[k + 1]), pointed = hover_ == QString("s%1").arg(k), passed = !playing || t >= StepAt[k];
            p.setPen(QPen(QColor("#061b22"), 1.4));
            p.setBrush(QColor(now || pointed ? "#69efc5" : passed ? "#3a9c8c" : "#2a5a63"));
            p.drawEllipse(QPointF(at, y), 3.6, 3.6);
            p.setFont(ChartTextFont(12, now));
            p.setPen(QColor(now || pointed ? "#69efc5" : "#9fc4c4"));
            if (p.fontMetrics().horizontalAdvance(names[k]) <= next - at - 4) p.drawText(QRectF(at - 3, bar.top() - 1, next - at + 3, 17), Qt::AlignLeft | Qt::AlignVCenter, names[k]);
        }
        // Where the film is: the hand takes it there.
        if (playing) motion::drawGlow(p, {x, y}, 15, QColor("#69efc5"), .7);
        p.setPen(QPen(QColor("#061b22"), 1.5));
        p.setBrush(QColor(playing ? "#e8fffb" : "#7fb3b1"));
        p.drawEllipse(QPointF(x, y), 5, 5);
    }
    // The block being built and its three columns, without what is in them.
    void drawFrame(QPainter& p) const
    {
        material::shadow(p, block_, 10, 10);
        material::well(p, block_, 10);
        motion::drawEdge(p, block_, 10, 0, auditsShare(), motion::faded(QColor("#69efc5"), .85), 2);
        const auto in = block_.adjusted(12, 6, -12, -6);
        p.setFont(ChartTextFont(15, true));
        p.setPen(QColor("#e8fffb"));
        const auto title = QString("Block %1").arg(life_.height);
        p.drawText(QRectF(in.left(), in.top(), in.width(), 22), Qt::AlignLeft | Qt::AlignVCenter, title);
        const double x = in.left() + p.fontMetrics().horizontalAdvance(title) + 12;
        p.setFont(ChartTextFont(12));
        const auto audits = auditsDone();
        const double right = audits.isEmpty() ? 0 : p.fontMetrics().horizontalAdvance(audits) + 14;
        const bool both = in.right() - x - right > p.fontMetrics().horizontalAdvance("being built · waits for its Gold");
        p.setPen(QColor("#69efc5"));
        p.drawText(QRectF(x, in.top() + 1, in.right() - x, 22), Qt::AlignLeft | Qt::AlignVCenter, p.fontMetrics().elidedText(both || audits.isEmpty() ? "being built · waits for its Gold" : "being built", Qt::ElideRight, int(in.right() - x)));
        p.setPen(QColor("#9fc4c4"));
        if (!audits.isEmpty() && in.right() - x > right + 70) p.drawText(QRectF(x, in.top() + 1, in.right() - x, 22), Qt::AlignRight | Qt::AlignVCenter, audits);
        static const char* const names[]{"Searching", "In audit", "Ready"};
        for (int k = 0; k < 3; ++k) {
            const auto& c = columns_[k];
            material::well(p, c.box, 8);
            const auto head = c.box.adjusted(9, 4, -9, 0);
            p.setFont(ChartTextFont(12, true));
            p.setPen(QColor("#9fc4c4"));
            p.drawText(QRectF(head.left(), head.top(), head.width(), 18), Qt::AlignLeft | Qt::AlignVCenter, names[k]);
            if (c.more) { p.setFont(ChartTextFont(12)); p.drawText(QRectF(head.left(), c.box.bottom() - 17, head.width(), 16), Qt::AlignRight | Qt::AlignVCenter, QString("+%1 more").arg(c.more)); }
        }
    }
    // A ticket is in the column of its state, and goes to the next one when the node says so.
    void drawBuilt(QPainter& p)
    {
        const QColor colors[]{stageColor("assigned"), stageColor("audits_assigned"), stageColor("audits_passed")};
        const int ms = newsTime();
        for (int k = 0; k < 3; ++k) {
            const auto& c = columns_[k];
            const auto head = c.box.adjusted(9, 4, -9, 0);
            p.setFont(ChartTextFont(13, true));
            motion::rollText(p, QRectF(head.left(), head.top(), head.width(), 18), QString::number(news_.moving() ? counted_[k] : c.count), QString::number(c.count), news_.moving() ? motion::part(ms, 150, 510) : 1, colors[k], true);
        }
        // First those that only close up, then those the node spoke of, over them.
        for (const bool told : {false, true}) for (int i = 0; i < cells_.size(); ++i) {
            const auto& one = life_.tickets[i];
            const auto change = changed_.constFind(one.number);
            if (cells_[i].isEmpty() || (change != changed_.cend()) != told) continue;
            const auto r = standing(i);
            const bool hollow = one.stage == "reserved" || one.stage == "audits_assigned", lit = hover_ == "t" + one.number;
            if (!told || !news_.moving()) {
                p.setOpacity(seen(i));
                stamp(p, r, one.number, stageColor(one.stage), one.passed > 0, one.passed > 1, hollow, lit);
                p.setOpacity(1);
                continue;
            }
            const bool fresh = arrives(i);
            const auto left = stood_.constFind(one.number);
            if (fresh && left != stood_.cend() && ms < PlaceMs * Leaves) {
                // It fades from the column it leaves before it comes into the next one.
                p.setOpacity(1 - motion::soft(ms / (PlaceMs * Leaves)));
                stamp(p, left.value(), one.number, stageColor(*change), one.passed > 0, one.passed > 1, *change == "reserved" || *change == "audits_assigned", false);
                p.setOpacity(1);
                continue;
            }
            const double u = motion::eased(motion::standard(), fresh && changed_.size() > 1 ? motion::part(ms, PlaceMs * .5, PlaceMs) : ms / double(PlaceMs));
            const auto color = !change->isEmpty() ? motion::between(stageColor(*change), stageColor(one.stage), u) : stageColor(one.stage);
            motion::drawGlow(p, r.center(), r.width() * .7 + 6, color, .5 * motion::bump(ms, 0, NewsMs));
            p.setOpacity(fresh ? u : seen(i));
            material::shadow(p, fresh ? r.translated(0, -14 * (1 - u)) : r, 5, 9 * motion::bump(ms, 0, PlaceMs));
            drawTicket(p, fresh ? r.translated(0, -14 * (1 - u)) : r, one.number, color, one.passed > 0, one.passed > 1, hollow, lit);
            p.setOpacity(1);
            material::gleam(p, r, 5, QColor("#d8fff3"), motion::part(ms, PlaceMs - 40, NewsMs), .45);
        }
        if (!news_.moving()) return;
        // Who handed an audit in: from the auditor to the ticket.
        for (int k = 0; k < handed_.size(); ++k) {
            const double start = handed_.size() > 1 ? 350. * k / (handed_.size() - 1) : 0, u = (ms - start) / 700.;
            if (u <= 0 || u >= 1) continue;
            for (int i = 0; i < cells_.size(); ++i) if (life_.tickets[i].number == handed_[k].ticket) {
                dot(p, gate(handed_[k].auditor), cells_[i].isEmpty() ? columns_[columnOf(life_.tickets[i].stage)].box.center() : standing(i).center(), u, flowSeed(std::uint32_t(k) * 2654435761u + 17u), ms / 1000., stageColor("audits_committed"), 3, 16);
                break;
            }
        }
    }
    static double snapped(double u) { return u <= 0 ? 0. : u >= 1 ? 1. : 1 + std::pow(2., -9 * u) * std::sin((u * 9 - .75) * 2.0944) * 1.1; }
    // What waits is on the left of the line, what is in the chain on its right, the newest first: the way mempool.space
    // shows a chain, and the way the list on the left of this page reads from top to bottom.
    void drawChain(QPainter& p, int t, int first, int last)
    {
        chain_.clear();
        const double y = height() - 34., tall = 26, gap = 14, wide = 62;
        const int count = std::clamp(int((width() - 60) / (wide + gap)), 2, 9), n = std::min(count, life_.height + 1);
        double x = (width() - (n * wide + (n - 1) * gap)) / 2;
        const bool there = !life_.live && t >= JoinAt + JoinMs;
        p.setFont(ChartTextFont(12));
        const auto line = [&](double at) { p.setPen(QPen(QColor("#9fc4c4"), 1.4, Qt::DashLine)); p.drawLine(QPointF(at, y - 5), QPointF(at, y + tall + 5)); };
        if (!life_.live && !first) {
            line(x - gap / 2);
            // The newest block has joined the chain: the next one is already waited for.
            if (const double u = motion::part(t, JoinAt + JoinMs, JoinAt + JoinMs + 380); life_.height == tip && u > 0 && x - gap - wide > 8) {
                p.setOpacity(u);
                const QRectF next(x - gap - wide, y, wide, tall);
                material::well(p, next, 6);
                p.setPen(QColor("#69efc5"));
                p.drawText(next, Qt::AlignCenter, QString::number(life_.height + 1));
                p.setOpacity(1);
            }
        }
        for (int i = 0; i < n; ++i) {
            const int h = life_.height - i;
            const bool pending = !i && (life_.live || !there);
            const QRectF one(x, y, wide, tall);
            chain_.append(one);
            if (i < first || i >= last) { x += wide + gap; continue; }
            if (i == 1 && life_.live) line(x - gap / 2);
            const bool pointed = hover_ == QString("h%1").arg(h), newest = !i && !pending;
            const double lit = newest ? 1 - .5 * motion::part(t, JoinAt + JoinMs, Whole) : 0;
            if (pending) material::well(p, one, 6);
            else {
                if (newest) motion::drawGlow(p, one.center(), wide * .85, QColor("#ffd700"), .8 * motion::bump(t, JoinAt + JoinMs, Whole));
                material::plate(p, one, 6, pointed ? QColor("#69efc5") : newest ? QColor("#d9b90a") : QColor("#2c6f78"), pointed || newest ? 1.5 : 1.1, newest ? QColor("#ffd700") : QColor("#69efc5"), newest ? lit : pointed ? .5 : 0);
            }
            p.setFont(ChartTextFont(12, newest));
            p.setPen(QColor(pending ? "#69efc5" : newest ? "#ffe45c" : "#a9cccb"));
            p.drawText(one, Qt::AlignCenter, QString::number(h));
            // The ring that holds it to the newer one: closed when that one has joined the chain.
            if (i && !(i == 1 && life_.live)) {
                const double closed = i > 1 || (!life_.live && t >= Whole) ? 1. : i == 1 && there ? snapped(motion::part(t, JoinAt + JoinMs, JoinAt + JoinMs + 420)) : 0.;
                material::ring(p, QRectF(x - gap / 2 - 10, y + tall / 2 - 4.5, 20, 9), closed, motion::between(QColor("#3a7f82"), QColor("#ffd700"), i == 1 && there ? 1 - motion::part(t, JoinAt + JoinMs + 300, Whole) : 0));
            }
            x += wide + gap;
        }
    }

    // ---- The pointer ----
    int barTime(double x) const { const auto bar = stepBar(); return int(std::clamp((x - bar.left()) / std::max(1., bar.width()), 0., 1.) * Whole); }
    int stepAt(double x) const { const int t = barTime(x); int step = 0; for (int k = 1; k < 5; ++k) if (t >= StepAt[k]) step = k; return step; }
    int cellAt(const QPointF& at) const { for (int i = 0; i < cells_.size(); ++i) if (cells_[i].contains(at)) return i; return -1; }
    QString linkAt(const QPointF& at) const
    {
        for (const auto& l : lanes_) if (!l.owner.isEmpty() && !l.more && l.box.contains(at)) return "m" + l.owner;
        for (const auto& r : payees_) if (!r.payee.owner.isEmpty() && !r.more && r.box.contains(at)) return "m" + r.payee.owner;
        for (int i = 0; i < chain_.size(); ++i) if (chain_[i].contains(at)) return i ? QString("h%1").arg(life_.height - i) : QString();
        if (const int i = cellAt(at); i >= 0) return "t" + life_.tickets[i].number;
        return {};
    }
    QString tipAt(const QPointF& at) const
    {
        if (stepBar().contains(at)) return "Click a step to play from there, or drag the bar.";
        if (const int i = cellAt(at); i >= 0) {
            const auto& t = life_.tickets[i];
            QStringList lines{QString("Ticket %1").arg(t.number), "Computed by " + nameOf(t.owner)};
            for (const auto& s : ticketStageLegend()) if (s.key == t.stage && life_.live) lines << s.text;
            for (const auto& a : t.auditors) lines << "Audited by " + nameOf(a);
            for (const auto& a : t.held) lines << "Being audited by " + nameOf(a);
            return lines.join('\n');
        }
        for (const auto& l : lanes_) if (l.box.contains(at)) {
            const auto who = l.more ? others(l.more, lanes_.size()) : nameOf(l.owner);
            if (!life_.live) return QString("%1\n%2 of this block, %3 of its audits").arg(who, tickets(int(l.tickets.size()))).arg(l.audits);
            QHash<QString, int> by;
            for (const int i : l.tickets) ++by[life_.tickets[i].stage];
            QStringList lines{who};
            for (const auto& s : ticketStageLegend()) if (by.value(s.key)) lines << QString("%1: %2").arg(s.text).arg(by[s.key]);
            if (l.audits) lines << QString("Audits of other tickets, held or handed in: %1").arg(l.audits);
            return lines.join('\n');
        }
        for (const auto& r : payees_) if (r.box.contains(at)) {
            if (r.payee.waiting) return r.payee.golds && !r.more ? QString("The next Gold pays the miner who finds it") : QString("%1Rosettes the last block inscribed: the next Gold pays them").arg(r.more ? payeeGroup(r.payee, r.more) + QChar('\n') : QString());
            return QString("%1\nreceived %2 from this block").arg(r.more ? payeeGroup(r.payee, r.more) : nameOf(r.payee.owner), exact ? exact(r.payee.coins) : QString());
        }
        if (block_.contains(at)) return life_.live ? QString("The next block. It exists once a miner finds a Gold: it then settles the tickets whose two audits passed, and pays the rosettes of the block before it.") : QString("Block %1: the tickets it settled come in on the left, the coins it pays leave on the right").arg(life_.height) + (cellsMore_ ? QString("\n%1 more than there is room to draw").arg(tickets(cellsMore_)) : QString());
        return {};
    }
    void hover(const QString& link)
    {
        if (link == hover_) return;
        hover_ = link;
        setCursor(link.isEmpty() ? Qt::ArrowCursor : Qt::PointingHandCursor);
        update();
    }
    void describe()
    {
        setAccessibleName(life_.live ? QString("Block %1 being built: %2 tickets in progress").arg(life_.height).arg(life_.tickets.size()) : QString("Block %1: %2 tickets settled, %3 miners paid").arg(life_.height).arg(life_.tickets.size()).arg(life_.payees.size()));
    }

    BlockLife life_;
    QVector<LaneBox> lanes_;
    QVector<PayeeBox> payees_;
    QVector<QRectF> chain_, cells_;
    QRectF left_, right_, block_;
    int cellsMore_{};
    Column columns_[3];
    // The film
    QVector<int> ticketAt_;
    QVector<std::array<int, 2>> checkedAt_;
    QVector<Hop> audits_;
    QVector<Coin> coins_;
    motion::Motion film_;
    int from_{}, held_{-1};
    double pressed_{-1};
    bool dragging_{};
    // What the last look at the node changed
    motion::Motion news_;
    int newsMs_{NewsMs};
    QHash<QString, QString> changed_;  // the ticket, and the state it had before; empty: a new one
    QHash<QString, QRectF> stood_;
    QVector<Hand> handed_;
    std::array<int, 3> counted_{};
    bool seen_{};
    QString hover_, empty_;
    // What was painted once
    QPixmap ground_, sides_;
    QString groundFor_, sidesFor_;
    QHash<std::pair<QString, quint64>, QPixmap> stamps_;
    int frames_{};
    qint64 paintNs_{};
};
}  // namespace pgn::ui
