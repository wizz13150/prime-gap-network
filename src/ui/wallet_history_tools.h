#pragma once
#include "ui/wallet_history_view.h"
#include "ui/wallet_motion.h"
#include "ui/wallet_widgets.h"
#include "wallet/csv_text.h"
#include <QDate>
#include <QPainter>
#include <QPointer>
#include <QRegion>
#include <QTableView>
#include <optional>
#include <utility>

// What makes a long history readable: its days, a choice of dates, and a table to take away.
namespace pgn::ui {
// The first row of each day carries its name and the sum of what is shown for it: in its first and its amount cell.
inline constexpr int HistoryDay = HistoryEntry + 1, HistoryDayHeight = 24, HistoryRowHeight = 32;

// Set on the table when it is not in the order of the dates: no day has a name above it, and each line gives its own.
inline constexpr char HistoryNoDays[] = "pgn_history_no_days";

inline QString walletDayName(const QDate& day, const QDate& today)
{
    if (!day.isValid()) return QStringLiteral("Date unknown");
    const auto days = day.daysTo(today);
    return days == 0 ? QStringLiteral("Today") : days == 1 ? QStringLiteral("Yesterday")
        : QLocale(QLocale::English).toString(day, day.year() == today.year() ? QStringLiteral("dddd d MMMM") : QStringLiteral("d MMMM yyyy"));
}
enum class HistoryPeriod { All, Today, Week, Month, Year, Chosen };
// The first and the last day of a period, both included; empty: no limit.
inline std::pair<QDate, QDate> walletPeriod(HistoryPeriod period, const QDate& today, const QDate& from = {}, const QDate& to = {})
{
    switch (period) {
    case HistoryPeriod::Today: return {today, today};
    case HistoryPeriod::Week: return {today.addDays(-6), today};
    case HistoryPeriod::Month: return {today.addDays(-29), today};
    case HistoryPeriod::Year: return {QDate(today.year(), 1, 1), today};
    case HistoryPeriod::Chosen: return from <= to ? std::pair(from, to) : std::pair(to, from);
    default: return {};
    }
}
// The State of an entry is drawn: six small blocks while a payment waits for its confirmations, a check when it has them,
// a ring for the 101 of a reward. The words stay the text of the cell, for the search, the copies and the screen readers.
class WalletDayDelegate final : public WalletMoneyDelegate {
public:
    static constexpr int StateColumn = 4, Settles = 6, NextMs = 160, FillMs = 900;
    WalletDayDelegate(QSet<int> money, QTableView* table) : WalletMoneyDelegate(std::move(money), table), table_(table), motion_(new motion::Motion(table->viewport()))
    {
        motion_->onStep = [this] { table_->viewport()->update(moving()); };
        motion_->onDone = [this] { steps_.clear(); };
    }
    // The entries that wait for confirmations, or have just had the last one: found with the lines, on their thread.
    struct Count { int confirmations{}, most{}; };
    using Counts = QHash<QString, Count>;
    static Counts counting(const std::vector<WalletHistoryRow>& rows)
    {
        Counts now;
        for (const auto& row : rows) {
            const int most = depth(row.entry), confirmations = int(row.entry.value("confirmations").toInteger());
            if (most && confirmations <= most + 100) now.insert(row.identity, {confirmations, most}); // beyond, it was never waited for
        }
        return now;
    }
    // After each reading of the wallet: the entries on screen that have more confirmations than before move together, once.
    // Those of another page, or further down, are only written.
    void follow(const Counts& now)
    {
        QHash<QString, Step> steps;
        int longest = 0;
        const int first = std::max(0, table_->rowAt(0)), last = table_->rowAt(table_->viewport()->height() - 1);
        if (before_) for (int row = first; row < table_->model()->rowCount() && (last < 0 || row <= last); ++row) {
            const auto identity = table_->model()->index(row, 0).data(HistoryIdentity).toString();
            const auto was = before_->constFind(identity), is = now.constFind(identity);
            if (was == before_->cend() || is == now.cend()) continue;
            const int there = std::min(is->confirmations, is->most);
            if (was->confirmations < 0 || was->confirmations >= there) continue;
            steps.insert(identity, {was->confirmations, there});
            longest = std::max(longest, there - was->confirmations);
        }
        before_ = now;
        motion_->finish();
        if (steps.isEmpty() || walletAmountsHidden() || !motion::Motion::possible(table_->viewport())) return;
        steps_ = std::move(steps);
        length_ = (std::min(longest, Settles) - 1) * NextMs + FillMs + 400;
        motion_->play(length_, QEasingCurve::Linear);
    }
    void forget() { before_.reset(); motion_->finish(); }
    motion::Motion& movement() { return *motion_; }
    // The table asks it for each cell of a page to find the width of its columns, and the style takes long to answer: it is
    // asked once for a font, and the room it leaves around the words is the same for the others.
    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        QStyleOptionViewItem cell(option);
        initStyleOption(&cell, index);
        const auto wide = cell.fontMetrics.horizontalAdvance(cell.text);
        if (around_.isEmpty() || font_ != cell.font) {
            around_ = WalletMoneyDelegate::sizeHint(option, index) - QSize(wide - 1, 0); // a pixel for what the style rounds
            font_ = cell.font;
            // The same for every line and every state: the columns do not move when a payment settles.
            stateWide_ = std::max(cell.fontMetrics.horizontalAdvance("Confirmed \u00b7 000000") + IconWide + 20, Settles * BoxStep + cell.fontMetrics.horizontalAdvance("Unconfirmed") + 26);
        }
        const auto size = around_ + QSize(wide, 0);
        return index.column() == StateColumn ? QSize(std::max(size.width() + IconWide, stateWide_), size.height()) : size;
    }
    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        auto cell = option;
        if (index.siblingAtColumn(0).data(HistoryDay).isValid()) {
            const QRect strip(option.rect.left(), option.rect.top(), option.rect.width(), HistoryDayHeight);
            painter->fillRect(strip, QColor("#04161b"));
            painter->setPen(QColor("#17434d"));
            painter->drawLine(strip.bottomLeft(), strip.bottomRight());
            QFont font("Segoe UI");
            font.setPixelSize(12);
            font.setWeight(QFont::DemiBold);
            painter->setFont(font);
            painter->setPen(index.column() == 0 ? QColor("#e8fffb") : QColor("#9fc4c4"));
            // The name of a day may be longer than the first column: the next two go on with it.
            const auto* table = qobject_cast<const QTableView*>(option.widget);
            if (index.column() < 3 && table) {
                painter->save();
                painter->setClipRect(strip.adjusted(0, 0, 1, 0), Qt::IntersectClip);
                painter->setPen(QColor("#e8fffb"));
                painter->drawText(QRect(table->columnViewportPosition(0) + 8, strip.top(), 600, strip.height()), Qt::AlignLeft | Qt::AlignVCenter, index.siblingAtColumn(0).data(HistoryDay).toString());
                painter->restore();
            } else if (const auto day = index.data(HistoryDay).toString(), words = index.column() == 0 || day.isEmpty() ? day : shownMoney(day); !words.isEmpty())
                painter->drawText(strip.adjusted(8, 0, -8, 0), (index.column() == 0 ? Qt::AlignLeft : Qt::AlignRight) | Qt::AlignVCenter | Qt::TextDontClip, words);
            cell.rect.setTop(strip.bottom() + 1);
        }
        if (index.column() == StateColumn && depth(index.siblingAtColumn(0).data(HistoryEntry).toJsonObject())) return paintState(painter, cell, index);
        WalletMoneyDelegate::paint(painter, cell, index);
    }

protected:
    // Under the name of the day, the hour is enough; the cell keeps the whole date for the search and the copies.
    void initStyleOption(QStyleOptionViewItem* option, const QModelIndex& index) const override
    {
        WalletMoneyDelegate::initStyleOption(option, index);
        if (index.column() == 0 && index.data(HistoryWhen).toLongLong() > 0 && !(option->widget && option->widget->property(HistoryNoDays).toBool())) option->text = option->text.section(' ', 1);
    }

private:
    struct Step { int from{}, to{}; };
    static constexpr int IconWide = 18, BoxStep = 13;
    // How many confirmations this entry waits for; none: its state is words only.
    static int depth(const QJsonObject& entry)
    {
        const auto kind = walletEntryKind(entry);
        return walletEntryVoid(entry) || kind == WalletEntryKind::Other ? 0 : kind == WalletEntryKind::Reward ? WalletRewardConfirmations : Settles;
    }
    QRegion moving() const
    {
        QRegion all;
        if (steps_.isEmpty()) return all;
        const int first = std::max(0, table_->rowAt(0)), last = table_->rowAt(table_->viewport()->height() - 1);
        for (int row = first; row < table_->model()->rowCount() && (last < 0 || row <= last); ++row)
            if (steps_.contains(table_->model()->index(row, 0).data(HistoryIdentity).toString())) all += table_->visualRect(table_->model()->index(row, StateColumn));
        return all;
    }
    void paintState(QPainter* p, const QStyleOptionViewItem& cell, const QModelIndex& index) const
    {
        auto option = cell;
        initStyleOption(&option, index);
        const auto words = std::exchange(option.text, QString{});
        (option.widget ? option.widget->style() : QApplication::style())->drawControl(QStyle::CE_ItemViewItem, &option, p, option.widget);
        const auto first = index.siblingAtColumn(0);
        const auto entry = first.data(HistoryEntry).toJsonObject();
        const int most = depth(entry), confirmations = int(entry.value("confirmations").toInteger());
        const auto step = steps_.value(first.data(HistoryIdentity).toString(), {confirmations, confirmations});
        const qreal at = step.from == step.to ? 1e9 : motion_->at() * length_, middle = cell.rect.center().y() + .5, left = cell.rect.left() + 8;
        const QRectF text(left, cell.rect.top(), cell.rect.width() - 14, cell.rect.height());
        const auto said = index.data(Qt::ForegroundRole).value<QBrush>().color();
        const auto write = [&](qreal x, const QString& what, qreal seen) {
            p->setPen(motion::faded(said, seen));
            p->drawText(text.adjusted(x, 0, 0, 0), Qt::AlignLeft | Qt::AlignVCenter, option.fontMetrics.elidedText(what, Qt::ElideRight, int(text.width() - x)));
        };
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        p->setFont(option.font);
        if (most != Settles && confirmations < most) {
            // The ring of a reward: one stroke for each block.
            const auto u = std::lerp(qreal(step.from), qreal(confirmations), motion::part(at, 0, 380)) / most;
            const QRectF ring(left, middle - 6, 12, 12);
            p->setBrush(Qt::NoBrush);
            p->setPen(QPen(QColor("#0d323a"), 2));
            p->drawEllipse(ring);
            p->setPen(QPen(motion::between(QColor("#2aa587"), ink::Mint, step.from == step.to ? 0 : 1 - motion::part(at, 380, 900)), 2, Qt::SolidLine, Qt::FlatCap));
            p->drawArc(ring, 90 * 16, -int(std::lround(u * 360 * 16)));
            write(IconWide, words, 1);
        } else {
            const int added = std::max(0, std::min(step.to, Settles) - step.from);
            const qreal closed = confirmations < most ? 0 : step.from == step.to || most != Settles ? motion::part(at, 0, 400) : motion::part(at, (added - 1) * NextMs + 400, (added - 1) * NextMs + 800);
            if (closed < 1 && most == Settles) {
                p->save();
                p->setOpacity(1 - closed);
                for (int k = 0; k < Settles; ++k) {
                    const bool there = k < confirmations, now = there && k >= step.from;
                    const qreal from = now ? (k - step.from) * NextMs : 0, u = !there ? 0 : now ? motion::part(at, from, from + 300) : 1, fresh = now ? 1 - motion::part(at, from, from + FillMs) : 0;
                    p->setPen(u > 0 ? QPen(Qt::NoPen) : QPen(ink::Line, 1));
                    p->setBrush(motion::between(QColor("#0d323a"), motion::between(QColor("#2aa587"), ink::Gold, fresh), u));
                    const QRectF box(left + k * BoxStep, middle - 5, 10, 10);
                    p->drawRoundedRect(box, 2.5, 2.5);
                    if (fresh > 0 && u > 0) { motion::drawGlow(*p, box.center(), 13, ink::Gold, .75 * fresh); material::ripple(*p, box.center(), 5, 11, ink::Gold, motion::part(at, from, from + 450)); }
                }
                write(Settles * BoxStep + 6, confirmations ? QString("%1 of %2").arg(std::min(confirmations, int(Settles))).arg(Settles) : words, 1);
                p->restore();
            }
            if (closed > 0) {
                motion::drawCheck(*p, QPointF(left + 6, middle), .95, closed, ink::Mint, 1.7);
                write(IconWide, words, closed);
            }
        }
        p->restore();
    }
    QTableView* table_;
    motion::Motion* motion_;
    std::optional<Counts> before_; // the confirmations at the reading before
    QHash<QString, Step> steps_; // what moves now
    int length_{1};
    mutable QSize around_;
    mutable QFont font_;
    mutable int stateWide_{};
};

// One line for each entry shown, in the order of the screen.
inline QByteArray walletHistoryCsv(const QList<QJsonObject>& entries, const std::function<QString(const QString&)>& nameOf, const QString& unit)
{
    using wallet::csvQuoted;
    QString text = QStringLiteral("date,utc,type,name,address,amount,fee,unit,note,label,state,transaction,block\r\n");
    QSet<QString> charged;
    for (const auto& entry : entries) {
        const auto when = walletHistoryTime(entry);
        const auto at = QDateTime::fromSecsSinceEpoch(when);
        const auto address = entry.value("address").toString();
        const auto amount = wallet::exactAtomicField(entry, "amount");
        const auto fee = walletFeeOnce(entry, charged);
        const bool counts = !walletEntryVoid(entry), probable = entry.value("payee_probable").toBool();
        const auto kind = walletEntryKind(entry);
        text += QStringList{when ? at.toLocalTime().toString("yyyy-MM-dd HH:mm:ss") : QString{}, when ? at.toUTC().toString(Qt::ISODate) : QString{},
                            kind == WalletEntryKind::Sent ? "Sent" : kind == WalletEntryKind::Received ? "Received" : kind == WalletEntryKind::Reward ? "Mining reward" : entry.value("category").toString(),
                            csvQuoted(kind == WalletEntryKind::Sent ? nameOf(address) : QString{}), csvQuoted(address),
                            // Numbers stay numbers: a spreadsheet can add them. So a payment that never moved a coin has none, and a fee is there once.
                            amount && counts ? wallet::formatAtomicPgn(*amount) : QString{}, fee ? wallet::formatAtomicPgn(fee) : QString{}, unit,
                            csvQuoted(entry.value("note").toString()), csvQuoted(entry.value("label").toString()), csvQuoted(walletEntryState(entry) + (probable ? ", probable recipient" : "")),
                            entry.value("txid").toString(), entry.value("blockheight").isDouble() ? QString::number(entry.value("blockheight").toInteger()) : QString{}}.join(',') + "\r\n";
    }
    return wallet::CsvMark + text.toUtf8();
}
}
