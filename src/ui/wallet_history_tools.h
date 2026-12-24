#pragma once
#include "ui/wallet_history_view.h"
#include "ui/wallet_widgets.h"
#include "wallet/csv_text.h"
#include <QDate>
#include <QPainter>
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
class WalletDayDelegate final : public WalletMoneyDelegate {
public:
    using WalletMoneyDelegate::WalletMoneyDelegate;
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
        WalletMoneyDelegate::paint(painter, cell, index);
    }

    // The table asks it for each cell of a page to find the width of its columns, and the style takes long to answer: it is
    // asked once for a font, and the room it leaves around the words is the same for the others.
    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        QStyleOptionViewItem cell(option);
        initStyleOption(&cell, index);
        if (cell.text.isEmpty() || !index.data(Qt::DecorationRole).isNull()) return WalletMoneyDelegate::sizeHint(option, index);
        const auto wide = cell.fontMetrics.horizontalAdvance(cell.text);
        if (around_.isEmpty() || font_ != cell.font) {
            around_ = WalletMoneyDelegate::sizeHint(option, index) - QSize(wide, 0);
            font_ = cell.font;
        }
        return around_ + QSize(wide, 0);
    }

protected:
    // Under the name of the day, the hour is enough; the cell keeps the whole date for the search and the copies.
    void initStyleOption(QStyleOptionViewItem* option, const QModelIndex& index) const override
    {
        WalletMoneyDelegate::initStyleOption(option, index);
        if (index.column() == 0 && index.data(HistoryWhen).toLongLong() > 0 && !(option->widget && option->widget->property(HistoryNoDays).toBool())) option->text = option->text.section(' ', 1);
    }

private:
    mutable QSize around_;
    mutable QFont font_;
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
