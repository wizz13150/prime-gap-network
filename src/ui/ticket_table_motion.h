#pragma once
// The ticket table of tab 02 (Alex, 24 Dec 2026): a ticket that changes stage (21A), its rosettes paid (22A), a new ticket
// (23A). The table is filled at once, as before, and its own drawing is not touched. This is a sheet over it that keeps the
// former look of the cells that changed and takes it away: the new colour crosses the pill, the rosettes fill from the
// bottom. Only the rows on the screen are compared, and only the cells that changed are painted again.
#include "ui/gap_rosette.h"
#include "ui/motion_marks.h"
#include "ui/motion_material.h"
#include "ui/rows_open.h"

#include <QHeaderView>
#include <QScrollBar>
#include <QStandardItemModel>
#include <QSet>
#include <QTableWidget>
#include <memory>

namespace pgn::ui {
class TicketTableMotion final : public QWidget {
public:
    static constexpr int Cross = 420, Ring = 900, Fill = 480, Next = 220, Most = 300, News = 2200;
    enum Column { Ticket = 0, Audit1 = 2, Audit2 = 3, Stage = 4, Rosettes = 7 };

    explicit TicketTableMotion(QTableWidget* table)
        : QWidget(table->viewport()), table_(table), opening_(new RowsOpen(table)), news_(new Count(table->horizontalHeader())), motion_(this), newsMotion_(news_)
    {
        setObjectName("pgn-ticket-motion");
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_NoSystemBackground);
        setStyleSheet("background:transparent;border:0;");
        hide();
        clock_.start();
        motion_.onStep = [this] { step(); };
        motion_.onDone = [this] { hide(); cells_.clear(); };
        newsMotion_.onStep = [this] { if (!newsPace_.skip(newsMotion_)) { news_->light = std::min(motion::part(newsMotion_.at(), 0, .1), 1 - motion::part(newsMotion_.at(), .82, 1)); news_->update(); } };
        newsMotion_.onDone = [this] { news_->hide(); };
    }
    // True when the coins of this ticket have been read: the first reading of its rosettes is no payment.
    std::function<bool(const QString& number)> coinsRead;
    // Before the table is filled. `view` names what the table shows: whose tickets, which page, which filter. `news` is
    // false for the tickets remembered from the last time Horizon ran, or given by a node that still starts. `issued`: the
    // hour of each ticket to come. Tickets are drawn at random: the hour tells the new ones, not the number.
    void before(const QString& view, bool news, QHash<QString, qint64> issued)
    {
        old_.clear();
        const bool same = view == view_ && news && wasNews_ && motion::Motion::possible(table_->viewport());
        if (!same) { motion_.finish(); opening_->clock().finish(); newsMotion_.finish(); read_.clear(); waited_.clear(); }
        fresh_.clear();
        qint64 latest = 0;
        for (const auto hour : std::as_const(issued_)) latest = std::max(latest, hour);
        if (same && latest > 0)
            for (auto it = issued.cbegin(); it != issued.cend(); ++it)
                if (it.value() >= latest && !issued_.contains(it.key())) fresh_.insert(it.key());
        view_ = view;
        wasNews_ = news;
        issued_ = std::move(issued);
        opens_ = !fresh_.isEmpty() && !table_->verticalScrollBar()->value() && !table_->selectionModel()->hasSelection();
        if (!same) return;
        eachShown([this](int row) {
            auto& cells = old_[idOf(row)];
            for (const int column : {Audit1, Audit2, Stage, Rosettes}) cells.insert(column, look(row, column));
        });
        if (opens_) opening_->before([this](int row) { return idOf(row); });
    }
    // After it.
    void after()
    {
        QVector<RowsOpen::Fresh> rows;
        if (!fresh_.isEmpty())
            for (int row = 0; row < table_->rowCount(); ++row)
                if (fresh_.contains(idOf(row))) rows.append({row, look(row, Stage).value(Qt::ForegroundRole).value<QBrush>().color()});
        // The tickets that change wait until the lines are in their place.
        const qint64 start = clock_.elapsed() + (opens_ && !rows.isEmpty() ? RowsOpen::Shown : 0);
        int changed = 0;
        eachShown([&](int row) {
            const auto id = idOf(row);
            const auto was = old_.constFind(id);
            if (was == old_.cend()) return;
            const qint64 at = start + std::min(changed * 60, Most);
            bool any = false;
            const auto begin = [&](int column, const Look* from = nullptr) -> Cell& {
                any = true;
                cells_.removeIf([&](const Cell& one) { return one.id == id && one.column == column; });
                cells_.append(cell(row, column, at, from ? *from : was->value(column)));
                return cells_.last();
            };
            const auto old = was->value(Stage), now = look(row, Stage);
            const bool moved = old.value(Qt::DisplayRole) != now.value(Qt::DisplayRole) || old.value(Qt::ForegroundRole) != now.value(Qt::ForegroundRole);
            if (moved) begin(Stage);
            for (const int column : {Audit1, Audit2}) {
                const auto before = was->value(column).value(Qt::UserRole + 2).toString();
                // An audit whose details have only just been read has not changed.
                if (before != look(row, column).value(Qt::UserRole + 2).toString() && (moved || (before != "unavailable" && !before.isEmpty()))) begin(column);
            }
            const auto count = [](const Look& from, int role, int k) { return from.value(role).toList().value(k).toInt(); };
            auto rosettes = was->value(Rosettes);
            const auto paid = look(row, Rosettes);
            // The list of those that wait can empty before the payment is read: what waited is remembered until it is paid.
            const auto some = [](const QVariant& list) { for (const auto& one : list.toList()) if (one.toInt() > 0) return true; return false; };
            if (some(rosettes.value(gapRosetteWaitingRole))) waited_.insert(id, rosettes.value(gapRosetteWaitingRole));
            else if (waited_.contains(id)) rosettes.insert(gapRosetteWaitingRole, waited_.value(id));
            QVector<int> places;
            for (int k = 0; k < 4; ++k)
                if (count(rosettes, gapRosetteWaitingRole, k) > 0 && count(paid, gapRosetteCountsRole, k) > count(rosettes, gapRosetteCountsRole, k)) places.append(k);
            if (!places.isEmpty()) waited_.remove(id);
            if (!places.isEmpty() && read_.contains(id)) begin(Rosettes, &rosettes).places = places;
            changed += any;
        });
        old_.clear();
        read_.clear();
        for (int row = 0; row < table_->rowCount(); ++row)
            if (coinsRead && coinsRead(table_->item(row, Ticket)->text().section(' ', -1))) read_.insert(idOf(row));
        if (changed) {
            setGeometry(table_->viewport()->rect());
            show();
            raise();
            motion_.play(Ring + Fill + 3 * Next + Most + int(start - clock_.elapsed()), QEasingCurve::Linear);
        }
        // The picture of the new table is taken with the former cells over it: they change once the lines are down.
        if (opens_) opening_->after([this](int row) { return idOf(row); }, rows);
        if (!rows.isEmpty()) says(int(rows.size()));
    }
    motion::Motion& clock() { return motion_; }
    RowsOpen* opening() const { return opening_; }
    int moving() const { return motion_.moving() ? int(cells_.size()) : 0; }
    QString news() const { return news_->isVisible() ? news_->text : QString(); }

protected:
    void paintEvent(QPaintEvent* event) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        for (const auto& one : cells_) {
            const int row = rowOf(one);
            if (row < 0) continue;
            const QRect at = table_->visualRect(table_->model()->index(row, one.column));
            const QRect edge(0, at.top() + 3, 3, at.height() - 6);
            if (!event->region().intersects(at) && !event->region().intersects(edge)) continue;
            const qreal age = clock_.elapsed() - one.born;
            if (one.column == Stage) stage(p, one, row, at, edge, age);
            else if (one.column == Rosettes) rosettes(p, one, row, at, age);
            else audit(p, one, row, at, age);
        }
    }

private:
    using Look = QHash<int, QVariant>;
    struct Cell {
        QString id;
        int row{}, column{};
        qint64 born{};
        std::shared_ptr<QStandardItemModel> old;
        QColor ground, before, now;
        QVector<int> places;
    };
    // "3 new", in the free part of the header, for two seconds.
    struct Count final : QWidget {
        explicit Count(QWidget* parent) : QWidget(parent) { setAttribute(Qt::WA_TransparentForMouseEvents); setStyleSheet("background:transparent;border:0;"); hide(); }
        QString text;
        qreal light{};
        void paintEvent(QPaintEvent*) override
        {
            QPainter p(this);
            p.setRenderHint(QPainter::Antialiasing);
            p.setOpacity(light);
            material::plate(p, QRectF(rect()).adjusted(.5, .5, -.5, -.5), height() / 2. - .5, QColor(105, 239, 197, 170), 1, QColor("#69efc5"), .8);
            p.setPen(QColor("#69efc5"));
            p.setFont(font());
            p.drawText(rect(), Qt::AlignCenter, text);
        }
    };
    QString idOf(int row) const { const auto* item = table_->item(row, 0); return item ? item->data(Qt::UserRole).toString() : QString(); }
    Look look(int row, int column) const
    {
        Look out;
        if (const auto* item = column < table_->columnCount() ? table_->item(row, column) : nullptr)
            for (const int role : {int(Qt::DisplayRole), int(Qt::DecorationRole), int(Qt::ForegroundRole), int(Qt::TextAlignmentRole), int(Qt::UserRole + 2),
                                   gapRosetteCountsRole, gapRosetteWaitingRole, gapRosetteMeritRole})
                if (const auto value = item->data(role); value.isValid()) out.insert(role, value);
        return out;
    }
    Cell cell(int row, int column, qint64 born, const Look& old) const
    {
        Cell one{idOf(row), row, column, born, std::make_shared<QStandardItemModel>(1, 1), {}, {}, {}, {}};
        const auto index = one.old->index(0, 0);
        for (auto it = old.cbegin(); it != old.cend(); ++it) one.old->setData(index, it.value(), it.key());
        const auto ink = [](const QVariant& value) { return value.value<QBrush>().color(); };
        one.before = column == Stage ? ink(old.value(Qt::ForegroundRole)) : QColor();
        one.now = column == Rosettes ? QColor("#ffd700") : ink(look(row, Stage).value(Qt::ForegroundRole));
        if (column == Audit1 || column == Audit2) one.now = table_->item(row, column)->data(Qt::UserRole + 3).value<QColor>();
        // The ground of the row, as the table paints it: between two columns nothing is written.
        const QRect at = table_->visualRect(table_->model()->index(row, column));
        one.ground = table_->viewport()->grab(QRect(at.left() + 1, at.center().y(), 1, 1)).toImage().pixelColor(0, 0);
        return one;
    }
    void eachShown(const std::function<void(int)>& each) const
    {
        for (int row = std::max(0, table_->rowAt(0)); row < table_->rowCount() && table_->rowViewportPosition(row) < table_->viewport()->height(); ++row)
            if (!table_->selectionModel()->isRowSelected(row)) each(row);
    }
    int rowOf(const Cell& one) const
    {
        const auto fits = [&](int row) { return row < table_->rowCount() && idOf(row) == one.id; };
        return fits(one.row) && !table_->selectionModel()->isRowSelected(one.row) ? one.row : -1;
    }
    // The former look of the cell, over the new one, in the part that is given.
    void former(QPainter& p, const Cell& one, const QRect& at, const QRectF& part, qreal opacity = 1) const
    {
        if (part.width() <= 0 || part.height() <= 0) return;
        p.save();
        p.setClipRect(part);
        p.fillRect(part, one.ground);
        p.setOpacity(opacity);
        QStyleOptionViewItem option;
        option.initFrom(table_->viewport());
        option.widget = table_;
        option.font = table_->font();
        option.fontMetrics = QFontMetrics(option.font);
        option.state = QStyle::State_Enabled | QStyle::State_Active;
        option.decorationSize = table_->iconSize();
        option.rect = at;
        table_->itemDelegateForColumn(one.column)->paint(&p, option, one.old->index(0, 0));
        p.restore();
    }
    void stage(QPainter& p, const Cell& one, int, const QRect& at, const QRect& edge, qreal age) const
    {
        const qreal u = motion::soft(age / Cross);
        if (u < 1) {
            const qreal front = at.left() + 6 + (std::min(at.width() - 6, 190)) * u;
            former(p, one, at, QRectF(front, at.top(), at.right() + 1 - front, at.height()));
            if (u > 0) {
                const qreal wide = std::min<qreal>(54, front - at.left());
                QLinearGradient light(front - 54, 0, front, 0);
                light.setColorAt(0, motion::faded(one.now, 0));
                light.setColorAt(.96, motion::faded(motion::between(one.now, QColor("#ffffff"), .3), .62 * (1 - u * u)));
                light.setColorAt(1, motion::faded(QColor("#ffffff"), .9 * (1 - u * u)));
                p.fillRect(QRectF(front - wide, at.center().y() - 9, wide, 18), light);
            }
        }
        // The edge of the row follows the pill.
        const qreal down = motion::soft((age - 180) / Cross);
        if (down < 1) p.fillRect(QRectF(edge.left(), edge.top() + edge.height() * down, edge.width(), edge.height() * (1 - down)), one.before);
    }
    void audit(QPainter& p, const Cell& one, int, const QRect& at, qreal age) const
    {
        const qreal u = std::clamp(age / Cross, 0., 1.);
        const QPointF middle(at.center().x(), at.center().y());
        if (u < .5) former(p, one, at, at, 1 - 2 * u);
        // The new sign is drawn from left to right, as a hand does.
        else if (u < 1) p.fillRect(QRectF(middle.x() - 8 + 16 * (2 * u - 1), at.top(), 17 - 16 * (2 * u - 1), at.height()), one.ground);
        const qreal ring = motion::part(age, Cross / 2., Ring);
        if (ring > 0 && ring < 1) {
            motion::drawGlow(p, middle, 13, one.now, .7 * motion::bump(ring, 0, .8));
            material::ripple(p, middle, 6, 12.5, one.now, ring, 1.7);
        }
    }
    void rosettes(QPainter& p, const Cell& one, int, const QRect& at, qreal age) const
    {
        static const MeritTier tiers[]{MeritTier::Gold, MeritTier::Silver, MeritTier::Bronze, MeritTier::NearMiss};
        for (int turn = 0; turn < one.places.size(); ++turn) {
            const int k = one.places[turn];
            const QRectF place(at.right() - 5 - (4 - k) * GapRosetteSlot, at.top(), GapRosetteSlot, at.height());
            const qreal u = motion::soft((age - turn * Next) / Fill);
            if (u < 1) former(p, one, at, QRectF(place.left(), place.top(), place.width(), place.height() * (1 - u)));
            // Filled, it shines: its coins have arrived.
            const QPointF middle(place.left() + 9, place.center().y());
            const qreal mine = age - turn * Next;
            motion::drawGlow(p, middle, 14, meritColor(tiers[k]), .9 * motion::bump(mine, 260, 780));
            material::ripple(p, middle, 6, 14, meritColor(tiers[k]), motion::part(mine, Fill - 60, Fill + 300), 1.5);
        }
    }
    void step()
    {
        if (pace_.skip(motion_)) return;
        QRegion region;
        for (const auto& one : cells_) {
            const qreal age = clock_.elapsed() - one.born;
            const int length = one.column == Stage ? Cross + 180 : one.column == Rosettes ? int(one.places.size()) * Next + Fill + 300 : Ring;
            if (age < -50 || age > length + 80) continue;
            const QRect at = table_->visualRect(table_->model()->index(one.row, one.column));
            region += at;
            if (one.column == Stage) region += QRect(0, at.top(), 4, at.height());
        }
        if (!motion_.moving()) update(); else if (!region.isEmpty()) update(region);
    }
    void says(int count)
    {
        news_->text = QString("%1 new").arg(count);
        auto font = table_->font();
        font.setWeight(QFont::DemiBold);
        news_->setFont(font);
        const auto* header = table_->horizontalHeader();
        const int width = QFontMetrics(font).horizontalAdvance(news_->text) + 20, height = std::min(20, header->height() - 6);
        news_->setGeometry(header->sectionViewportPosition(Stage) + header->sectionSize(Stage) - width - 8, (header->height() - height) / 2, width, height);
        news_->light = 0;
        news_->show();
        news_->raise();
        newsMotion_.play(News, QEasingCurve::Linear);
    }
    QTableWidget* table_;
    RowsOpen* opening_;
    Count* news_;
    motion::Motion motion_, newsMotion_;
    motion::Pace pace_, newsPace_;
    QElapsedTimer clock_;
    QString view_;
    bool wasNews_{}, opens_{};
    QHash<QString, qint64> issued_;
    QSet<QString> fresh_, read_;
    QHash<QString, QVariant> waited_;
    QHash<QString, QHash<int, Look>> old_;
    QVector<Cell> cells_;
};
}  // namespace pgn::ui
