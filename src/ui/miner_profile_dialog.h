#pragma once
#include "social/social_miner_profile.h"
#include "ui/dialog_style.h"
#include "ui/merit_palette.h"
#include "ui/social_miner_profile_panel.h"
#include "ui/social_presentation.h"
#include <QDialog>
#include <QGridLayout>
#include <QHeaderView>
#include <QLabel>
#include <QStyledItemDelegate>
#include <QTableWidget>
#include <QVBoxLayout>
#include <functional>

// What a part of a miner's sheet opens: its exact figures, line by line, and the Golds behind them, newest first. Every
// line of a Gold opens its block in the Explorer. Nothing is read again: it is what the sheet already holds.
namespace pgn::ui {
class MinerDetail final : public QDialog {
    using Gold = social::MinerCareer::Gold;
    // A thin rule between two Golds, the line under the pointer lit, the first word in the accent of a link.
    class Line final : public QStyledItemDelegate {
    public:
        using QStyledItemDelegate::QStyledItemDelegate;
        void paint(QPainter* p, const QStyleOptionViewItem& option, const QModelIndex& index) const override
        {
            namespace D = SocialDark;
            p->save();
            const auto* table = static_cast<const QTableWidget*>(parent());
            const bool lit = index.row() == table->property("lit").toInt() || (table->hasFocus() && index.row() == table->currentRow());
            p->fillRect(option.rect, D::color(lit ? D::Raised : D::Base));
            p->setPen(D::color(D::Border));
            p->drawLine(option.rect.bottomLeft(), option.rect.bottomRight());
            QFont font("Segoe UI");
            font.setPixelSize(13);
            p->setFont(font);
            const auto ink = index.data(Qt::ForegroundRole);
            p->setPen(ink.isValid() ? ink.value<QBrush>().color() : D::color(index.column() ? D::TextSoft : D::Accent));
            auto area = option.rect.adjusted(10, 0, -12, 0);
            if (!index.column()) {
                gapRosetteIcon(MeritTier::Gold, false).paint(p, QRect(area.left(), area.center().y() - 9, 16, 19));
                area.setLeft(area.left() + 24);
            }
            p->drawText(area, (index.column() > 1 ? Qt::AlignRight : Qt::AlignLeft) | Qt::AlignVCenter, index.data().toString());
            p->restore();
        }
    };
    QVBoxLayout* box_{};
    QGridLayout* facts_{};
    int fact_{};

    explicit MinerDetail(QWidget* parent, const QString& title, const QString& miner) : QDialog(parent)
    {
        setObjectName("pgn-social-miner-detail");
        setAttribute(Qt::WA_DeleteOnClose);
        setWindowTitle(title);
        setStyleSheet(dialogStyle() + QStringLiteral("QLabel,QPushButton{font-family:\"Segoe UI\";}"));
        resize(610, 200);
        box_ = new QVBoxLayout(this);
        box_->setContentsMargins(18, 16, 18, 16);
        box_->setSpacing(4);
        const auto line = [this](const QString& words, int px, bool strong, QRgb ink) {
            auto* label = new QLabel(words);
            label->setTextFormat(Qt::PlainText);
            label->setStyleSheet(QStringLiteral("font-size:%1px;font-weight:%2;color:%3;").arg(px).arg(strong ? 600 : 400).arg(SocialDark::color(ink).name()));
            box_->addWidget(label);
            return label;
        };
        line(title, 18, true, SocialDark::Text);
        line(miner, 13, false, SocialDark::TextMuted);
        facts_ = new QGridLayout;
        facts_->setContentsMargins(0, 8, 0, 8);
        facts_->setHorizontalSpacing(0);
        facts_->setVerticalSpacing(0);
        facts_->setColumnStretch(1, 1);
        box_->addLayout(facts_);
    }
    void fact(const QString& name, const QString& value, bool mono = false)
    {
        if (value.isEmpty()) return;
        const auto cell = [&](const QString& words, bool strong) {
            auto* label = new QLabel(words);
            label->setTextFormat(Qt::PlainText);
            label->setMinimumHeight(34);
            label->setStyleSheet(QStringLiteral("font-size:%1px;font-weight:%2;color:%3;border-bottom:1px solid %4;padding-right:%6;%5").arg(mono && strong ? 12 : 13).arg(strong ? 600 : 400)
                .arg(SocialDark::color(strong ? SocialDark::Text : SocialDark::TextMuted).name(), SocialDark::color(SocialDark::Border).name(), mono && strong ? "font-family:Consolas;" : "", strong ? "2px" : "20px"));
            return label;
        };
        facts_->addWidget(cell(name, false), fact_, 0);
        auto* shown = cell(value, true);
        shown->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        shown->setTextInteractionFlags(Qt::TextSelectableByMouse);
        shown->setWordWrap(!mono);
        facts_->addWidget(shown, fact_++, 1);
    }
    void golds(const QVector<Gold>& found, const std::function<void(const QString&)>& openBlock, bool utc = false)
    {
        if (found.isEmpty()) return;
        auto* list = new QTableWidget(int(found.size()), 5);
        list->setObjectName("pgn-social-miner-golds");
        list->setHorizontalHeaderLabels({"Block", utc ? QStringLiteral("Time · UTC") : QStringLiteral("Time"), "Gap", "Merit", "Ticket"});
        list->setAccessibleName("Golds of this miner, newest first");
        list->verticalHeader()->hide();
        list->verticalHeader()->setMinimumSectionSize(32);
        list->verticalHeader()->setDefaultSectionSize(32);
        list->setShowGrid(false);
        list->setMouseTracking(true);
        list->setProperty("lit", -1);
        list->setEditTriggers(QAbstractItemView::NoEditTriggers);
        list->setSelectionMode(QAbstractItemView::NoSelection);
        list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
        list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        list->setItemDelegate(new Line(list));
        list->setCursor(Qt::PointingHandCursor);
        list->horizontalHeader()->setHighlightSections(false);
        list->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
        list->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Fixed);
        list->horizontalHeader()->resizeSection(1, 150);
        list->horizontalHeader()->setSectionResizeMode(4, QHeaderView::Fixed);
        list->horizontalHeader()->resizeSection(4, 124);
        list->setStyleSheet(QStringLiteral("QTableWidget{background:%1;border:1px solid %2;border-radius:8px;}QHeaderView::section{background:%3;color:%4;border:0;border-bottom:1px solid %2;padding:6px 12px;font:600 11px \"Segoe UI\";}QHeaderView{background:%3;border:0;}")
            .arg(SocialDark::color(SocialDark::Base).name(), SocialDark::color(SocialDark::Border).name(), SocialDark::color(SocialDark::Hover).name(), SocialDark::color(SocialDark::TextMuted).name()));
        for (int col = 0; col < 5; ++col) list->horizontalHeaderItem(col)->setTextAlignment((col > 1 ? Qt::AlignRight : Qt::AlignLeft) | Qt::AlignVCenter);
        for (int row = 0; row < found.size(); ++row) {
            const auto& g = found[row];
            const auto put = [&](int col, const QString& words) { auto* item = new QTableWidgetItem(words); list->setItem(row, col, item); return item; };
            put(0, social::profileNumber(QString::number(g.height)))->setData(Qt::UserRole, g.block);
            put(1, utc ? utcDateText(g.time).chopped(4) : localDateText(g.time));
            put(2, g.gap ? social::profileNumber(QString::number(g.gap)) : QStringLiteral("—"));
            auto* merit = put(3, std::isfinite(g.merit) ? QString::number(g.merit, 'f', 3) : QStringLiteral("—"));
            if (std::isfinite(g.merit)) merit->setForeground(meritInk(quint64(std::floor(g.merit * 100)), g.merit >= 40));
            auto* ticket = put(4, g.ticket.isEmpty() ? QStringLiteral("audit pending") : g.ticket);
            if (g.ticket.isEmpty()) ticket->setForeground(SocialDark::color(SocialDark::TextMuted));
        }
        const auto open = [this, list, openBlock](int row) {
            const auto* item = list->item(row, 0);
            if (!item || !openBlock) return;
            const auto block = item->data(Qt::UserRole).toString();
            accept();
            openBlock(block);
        };
        connect(list, &QTableWidget::cellClicked, this, [open](int row, int) { open(row); });
        connect(list, &QTableWidget::cellEntered, list, [list](int row, int) { list->setProperty("lit", row); list->viewport()->update(); });
        connect(list, &QTableWidget::activated, this, [open](const QModelIndex& at) { open(at.row()); });
        list->setCurrentCell(0, 0);
        const int shown = int(std::min<qsizetype>(found.size(), 12));
        list->setMinimumHeight(32 * std::min(shown, 4) + 34);
        box_->addWidget(list, 1);
        resize(610, 158 + 34 * fact_ + 32 * shown + 34);
    }
    void finish(const QString& note)
    {
        if (!note.isEmpty()) {
            auto* label = new QLabel(note);
            label->setWordWrap(true);
            label->setStyleSheet(QStringLiteral("font-size:12px;color:%1;").arg(SocialDark::color(SocialDark::TextMuted).name()));
            box_->addWidget(label);
        }
        auto* close = new QPushButton("Close");
        dressDialogButton(close);
        close->setDefault(true);
        connect(close, &QPushButton::clicked, this, &QDialog::accept);
        box_->addSpacing(8);
        box_->addWidget(close, 0, Qt::AlignRight);
        open();
    }

public:
    static bool handles(const QString& action)
    {
        return action == "identity" || action == "work" || action == "golds" || action == "recent" || action == "streak" || action.startsWith("award:") || action.startsWith("day:");
    }
    static QString exact(const social::Counter& counter)
    {
        if (!counter.value) return QStringLiteral("—");
        QString out;
        const auto& digits = *counter.value;
        for (int i = 0; i < digits.size(); ++i) { if (i && (digits.size() - i) % 3 == 0) out += QChar(0x202f); out += digits[i]; }
        return out;
    }
    static void show(QWidget* parent, const social::Miner& miner, const social::MinerProfile& profile, const QString& action, const std::shared_ptr<const social::MinerCareer>& career,
                     const std::shared_ptr<const social::MinerCareer>& other, const QVector<social::Miner>& rows, const QString& with, const std::function<void(const QString&)>& openBlock)
    {
        const auto name = SocialDisplayName(miner.id, miner.name);
        const auto count = [](qint64 n) { return n == 1 ? QStringLiteral("1 Gold") : social::profileNumber(QString::number(n)) + " Golds"; };
        const auto day = [](qint64 julian) { return QLocale::c().toString(QDate::fromJulianDay(julian), "dddd d MMMM yyyy"); };
        const auto of = [&](const QString& title) { return new MinerDetail(parent, title, name); };
        if (action == "identity") {
            auto* sheet = of("Miner identity");
            sheet->fact("Miner", name);
            sheet->fact("Full miner ID", miner.id, true);
            if (miner.publicIdentity) for (const auto& key : miner.publicIdentity->signingScripts) sheet->fact("Signing key", key, true);
            sheet->finish(!miner.publicIdentity ? "This miner has not linked a public name." : profile.signingKeysComplete ? QString{} : "This miner has more signing keys than the network lists here.");
            return;
        }
        if (action == "work") {
            auto* sheet = of("Work on the chain");
            sheet->fact("Validated positions", exact(miner.validatedSearchPositions));
            if (profile.share) sheet->fact("Share of the loaded rows", *profile.share);
            sheet->fact("Tickets reported", exact(miner.ticketsReported));
            sheet->fact("Tickets validated", exact(miner.ticketsValidated));
            sheet->fact("Audits validated", exact(miner.validatedAudits));
            sheet->fact("Last activity", miner.lastActivityHeight.value ? "Block " + exact(miner.lastActivityHeight) + (profile.blocksAgo ? QStringLiteral(" · ") + social::blocksAgoLabel(*profile.blocksAgo) : QString{}) : QString{});
            sheet->finish("Exact figures of the period chosen above, from the validated reports of the chain.");
            return;
        }
        if (action.startsWith("award:")) {
            const int k = std::clamp(action.mid(6).toInt(), 0, 4);
            const auto rosette = k ? MinerProfilePanel::rosetteName(k) : QStringLiteral("Quadrigantium");
            auto* sheet = of(rosette + (k ? " rosettes" : " rosettes · merit 40"));
            sheet->fact("Recorded by this miner", exact(miner.rosettes[k]));
            const auto sum = [&](const auto& pick) { double all = 0; for (const auto& row : rows) all += pick(row); return all; };
            const auto mine = miner.rosettes[k].value.value_or("0").toDouble();
            const auto everybody = sum([&](const auto& row) { return row.rosettes[k].value.value_or("0").toDouble(); });
            if (everybody > 0) sheet->fact("Share of the loaded rows", QString::number(100 * mine / everybody, 'f', 1) + " %");
            double own = 0;
            for (int i = 1; i < 5; ++i) own += miner.rosettes[i].value.value_or("0").toDouble();
            if (k && own > 0) sheet->fact("Share of its own rosettes", QString::number(100 * mine / own, 'f', 1) + " %");
            if (k == 1 && career) sheet->golds(career->recent, openBlock);
            sheet->finish(k ? QString{} : "A Quadrigantium is counted apart from the four others.");
            return;
        }
        if (!career) return;
        if (action == "golds") {
            auto* sheet = of("All its Golds");
            sheet->fact("Golds", social::profileNumber(QString::number(career->golds)));
            sheet->golds(career->recent, openBlock);
            sheet->finish({});
        } else if (action == "recent") {
            const int blocks = std::min(100, career->tip);
            QVector<Gold> found;
            for (const auto& g : career->recent) if (g.height > career->tip - 100) found.append(g);
            auto* sheet = of(QStringLiteral("Its Golds of the last %1 blocks").arg(blocks));
            sheet->fact("Blocks", social::profileNumber(QString::number(std::max(1, career->tip - 99))) + " to " + social::profileNumber(QString::number(career->tip)));
            sheet->fact("Golds", QStringLiteral("%1 of %2").arg(career->last100).arg(blocks));
            sheet->golds(found, openBlock);
            sheet->finish({});
        } else if (action == "streak") {
            // The longest run, the newest one when several are as long.
            QVector<Gold> run, longest;
            for (const auto& g : career->recent) {
                if (!run.isEmpty() && g.height != run.last().height - 1) run.clear();
                run.append(g);
                if (run.size() > longest.size()) longest = run;
            }
            auto* sheet = of("Golds one after the other");
            sheet->fact("Now, up to block " + social::profileNumber(QString::number(career->tip)), count(career->streak));
            sheet->fact("Longest streak", count(career->longest));
            if (longest.size() > 1) sheet->fact("Its blocks", social::profileNumber(QString::number(longest.last().height)) + " to " + social::profileNumber(QString::number(longest.first().height)));
            sheet->golds(longest, openBlock);
            sheet->finish({});
        } else if (action.startsWith("day:")) {
            const qint64 to = action.section(':', 1, 1).toLongLong(), since = action.count(':') > 1 ? action.section(':', 2, 2).toLongLong() : to;
            const auto on = [&](const social::MinerCareer& c) { QVector<Gold> found; for (const auto& g : c.recent) if (const auto at = QDateTime::fromSecsSinceEpoch(g.time, QTimeZone::utc()).date().toJulianDay(); at >= since && at <= to) found.append(g); return found; };
            const auto found = on(*career);
            auto* sheet = of((since < to ? QLocale::c().toString(QDate::fromJulianDay(since), "d MMMM") + " to " + QLocale::c().toString(QDate::fromJulianDay(to), "d MMMM yyyy") : day(to)) + QStringLiteral(" · UTC"));
            sheet->fact(name, count(found.size()));
            if (other) for (const auto& row : rows) if (row.id == with) sheet->fact(SocialDisplayName(row.id, row.name), count(on(*other).size()));
            sheet->golds(found, openBlock, true);
            sheet->finish(found.isEmpty() ? QStringLiteral("No Gold of this miner then.") : QString{});
        }
    }
};
}
