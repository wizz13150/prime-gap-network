#pragma once
// The amount of a payment asked to somebody is an empty outline; it fills when the coins are seen, as far as they go,
// and turns green with a check when a block has them. A sum that is covered shows no outline: it would tell how much came.
#include "ui/wallet_motion.h"
#include "ui/wallet_widgets.h"
#include <QHash>
#include <QRegion>
#include <QTableWidget>

namespace pgn::ui {
class WalletRequestDelegate final : public WalletMoneyDelegate {
public:
    static constexpr int AmountColumn = 2, IdRole = Qt::UserRole, PartRole = Qt::UserRole + 1, BlockRole = Qt::UserRole + 2, FillMs = 900, TurnMs = 500;
    WalletRequestDelegate(QSet<int> money, QTableWidget* table) : WalletMoneyDelegate(std::move(money), table), table_(table), motion_(new motion::Motion(table->viewport()))
    {
        motion_->onStep = [this] { table_->viewport()->update(moving()); };
        motion_->onDone = [this] { from_.clear(); };
    }
    // The table has just been written. The first reading of a request is no event.
    void follow()
    {
        QHash<qint64, State> now, from;
        for (int row = 0; row < table_->rowCount(); ++row) {
            const auto* first = table_->item(row, 0);
            if (!first) continue;
            const auto id = first->data(IdRole).toLongLong();
            const auto state = read(table_->model()->index(row, AmountColumn));
            if (const auto before = before_.constFind(id); before != before_.cend() && (before->part < state.part || before->block < state.block)) from.insert(id, *before);
            now.insert(id, state);
        }
        if (now == before_) return;
        before_ = std::move(now);
        motion_->finish();
        if (from.isEmpty() || walletAmountsHidden() || !motion::Motion::possible(table_->viewport())) return;
        from_ = std::move(from);
        motion_->play(FillMs + TurnMs, QEasingCurve::Linear);
    }
    void forget() { before_.clear(); motion_->finish(); }
    motion::Motion& movement() { return *motion_; }
    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        auto size = WalletMoneyDelegate::sizeHint(option, index);
        if (index.column() == AmountColumn) size.rwidth() += 34; // the outline and its check
        // The state has the room for its longest words from the start: the amounts do not move while they fill.
        if (index.column() == AmountColumn + 1) size.setWidth(std::max({size.width(), option.fontMetrics.horizontalAdvance("Arrived, not in a block yet") + 16, option.fontMetrics.horizontalAdvance(QString(QChar(0x2713)) + " Received Yesterday 00:00") + 16}));
        return size;
    }
    void paint(QPainter* p, const QStyleOptionViewItem& cell, const QModelIndex& index) const override
    {
        if (index.column() != AmountColumn || walletAmountsHidden()) return WalletMoneyDelegate::paint(p, cell, index);
        auto option = cell;
        initStyleOption(&option, index);
        const auto words = std::exchange(option.text, QString{});
        (option.widget ? option.widget->style() : QApplication::style())->drawControl(QStyle::CE_ItemViewItem, &option, p, option.widget);
        const auto now = read(index), before = from_.value(index.siblingAtColumn(0).data(IdRole).toLongLong(), now);
        const qreal at = motion_->at() * (FillMs + TurnMs), filled = std::lerp(before.part, now.part, motion::soft(motion::part(at, 0, FillMs)));
        // Seen and in its block between two readings: it fills first, then turns.
        const qreal green = std::lerp(before.block, now.block, motion::part(at, before.part < now.part ? FillMs : 0, before.part < now.part ? FillMs + TurnMs : TurnMs));
        const QRectF box = QRectF(cell.rect).adjusted(3.5, 4.5, -3.5, -4.5);
        const auto color = motion::between(ink::Leaving, ink::Mint, green);
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        p->setPen(QPen(ink::Line, 1.1, Qt::CustomDashLine));
        if (filled < 1) { auto pen = p->pen(); pen.setDashPattern({4, 3}); p->setPen(pen); p->setBrush(ink::Dark); p->drawRoundedRect(box, 6, 6); }
        if (filled > 0) {
            p->save();
            p->setClipRect(QRectF(box.left() - 1, box.top() - 1, (box.width() + 2) * filled, box.height() + 2), Qt::IntersectClip);
            QLinearGradient deep(box.topLeft(), box.bottomLeft());
            deep.setColorAt(0, motion::faded(color, .30));
            deep.setColorAt(1, motion::faded(color, .13));
            p->setPen(QPen(color, 1.3));
            p->setBrush(deep);
            p->drawRoundedRect(box, 6, 6);
            const qreal front = box.left() + box.width() * filled;
            if (filled < 1) { // where the coins have come to
                QLinearGradient edge(front - 26, 0, front, 0);
                edge.setColorAt(0, motion::faded(color, 0));
                edge.setColorAt(.9, motion::faded(color, .45));
                edge.setColorAt(1, motion::faded(QColor("#f2fffb"), .9));
                p->fillRect(QRectF(front - 26, box.top() + 1, 26, box.height() - 2), edge);
            }
            p->restore();
            if (green > 0 && green < 1) material::gleam(*p, box, 6, QColor("#c9ffee"), green, .55);
        }
        motion::drawCheck(*p, QPointF(box.left() + 14, box.center().y()), .95, green, ink::Mint, 1.8);
        p->setFont(option.font);
        p->setPen(ink::Text);
        p->drawText(box.adjusted(24, 0, -8, 0), Qt::AlignRight | Qt::AlignVCenter, words);
        p->restore();
    }
private:
    struct State { qreal part{}, block{}; bool operator==(const State&) const = default; };
    static State read(const QModelIndex& index) { return {index.data(PartRole).toDouble(), index.data(BlockRole).toBool() ? 1. : 0.}; }
    QRegion moving() const
    {
        QRegion all;
        for (int row = 0; row < table_->rowCount(); ++row) if (const auto* first = table_->item(row, 0); first && from_.contains(first->data(IdRole).toLongLong())) all += table_->visualRect(table_->model()->index(row, AmountColumn));
        return all;
    }
    QTableWidget* table_;
    motion::Motion* motion_;
    QHash<qint64, State> before_, from_;
};
}
