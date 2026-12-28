#include "ui/wallet_earnings.h"
#include "ui/gap_rosette.h"
#include "ui/motion_paint.h"
#include "ui/render/chart_chip.h"
#include "ui/wallet_widgets.h"
#include <QFileInfo>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QThreadPool>
#include <cmath>

namespace pgn::ui {
namespace {
const std::array<QColor, 3> Inks{QColor("#ffd46b"), QColor("#b79cff"), QColor("#69efc5")};
const std::array<const char*, 3> Names{"Golds", "Rosettes", "Audit pay"};
QString money(qint64 amount) { return shownMoney(wallet::formatAtomicPgn(amount, true)); }
QString barName(const wallet::EarnedBar& bar)
{
    const QLocale english(QLocale::English);
    const auto today = QDate::currentDate();
    if (bar.step == wallet::EarnedStep::Month && bar.from.day() == 1 && (bar.to == today || bar.to.day() == bar.to.daysInMonth())) return english.toString(bar.from, "MMMM yyyy");
    const QString year = bar.from.year() == today.year() ? "" : " yyyy"; // told when it is not this one
    if (bar.from == bar.to) return bar.to == today ? QString("Today") : english.toString(bar.from, "dddd d MMMM" + year);
    return english.toString(bar.from, "d MMM" + year) + " to " + english.toString(bar.to, "d MMM" + year);
}
constexpr int MostBars = 366; // a year day by day: more would be thinner than two pixels
enum class Period { Latest, Year, ThisYear, All, Chosen };
// 1, 2 or 5 times a power of ten: lines one can read.
double niceStep(double most)
{
    const double raw = std::max(most, 1e-9) / 3, power = std::pow(10, std::floor(std::log10(raw))), part = raw / power;
    return power * (part <= 1 ? 1 : part <= 2 ? 2 : part <= 5 ? 5 : 10);
}
}

EarningsChart::EarningsChart(const QString& unit, QWidget* parent) : QWidget(parent), unit_(unit), motion_(this)
{
    setObjectName("pgn-wallet-earnings-chart");
    setMouseTracking(true);
    setFocusPolicy(Qt::TabFocus);
    setAccessibleName("Coins earned over time");
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    // Only the bars that receive something are painted again while it falls.
    motion_.onStep = [this] { update(falling()); };
    motion_.onDone = [this] { before_.clear(); update(); };
}
void EarningsChart::present(QList<wallet::EarnedBar> bars)
{
    const bool same = bars.size() == bars_.size() && !bars.isEmpty() && bars.first().from == bars_.first().from;
    bool other = !same, grown = false, news = !same;
    QList<wallet::EarnedSum> before;
    for (qsizetype i = 0; same && i < bars.size(); ++i) {
        before.append(bars_[i].sum);
        other |= bars_[i].sum.coins != bars[i].sum.coins;
        grown |= bars_[i].sum.total() < bars[i].sum.total();
        news |= bars_[i].sum.coins != bars[i].sum.coins || bars_[i].sum.rewards != bars[i].sum.rewards || bars_[i].to != bars[i].to;
    }
    if (other || walletAmountsHidden()) motion_.finish(); // the same bars again do not stop what falls
    if (!same) chosen_ = -1;
    bars_ = std::move(bars);
    if (grown && !walletAmountsHidden() && motion::Motion::possible(this)) { before_ = std::move(before); motion_.play(LandMs, QEasingCurve::Linear); }
    QStringList words;
    for (const auto& bar : bars_) if (bar.sum.total()) words.append(barName(bar) + ": " + money(bar.sum.total()) + " " + unit_);
    const auto told = words.join(". ");
    if (!news && told == accessibleDescription()) return; // the wallet is read every five seconds: the same bars are not painted again
    setAccessibleDescription(told);
    update();
}
QRectF EarningsChart::area() const { return QRectF(rect()).adjusted(64, 34, -16, -28); }
QRegion EarningsChart::falling() const
{
    const auto place = area();
    const double wide = place.width() / std::max<double>(1, double(bars_.size()));
    QRegion part;
    for (qsizetype i = 0; i < before_.size(); ++i)
        if (before_[i].total() < bars_[i].sum.total()) part += QRectF(place.left() + wide * double(i) - 14, place.top() - 4, wide + 28, place.height() + 5).toAlignedRect();
    return part;
}
void EarningsChart::paintEvent(QPaintEvent* event)
{
    ++frames_;
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(QColor(hasFocus() ? "#69efc5" : "#17434d"), 1));
    p.setBrush(QColor("#061b22"));
    p.drawRoundedRect(QRectF(rect()).adjusted(.5, .5, -.5, -.5), 8, 8);
    const auto place = area();
    qint64 most = 0;
    for (const auto& bar : bars_) most = std::max(most, bar.sum.total());
    QFont font("Segoe UI");
    font.setPixelSize(12);
    p.setFont(font);
    const double coin = double(wallet::parsePgnTransfer("1").value_or(1)), top = std::max(double(most) / coin, 1e-9) * 1.08, step = niceStep(top);
    if (bars_.isEmpty() || !most || place.height() < 30) {
        p.setPen(QColor("#9fc4c4"));
        p.drawText(rect(), Qt::AlignCenter, bars_.isEmpty() ? QString() : QString("No reward in this period."));
        return;
    }
    const auto y = [&](double coins) { return place.bottom() - place.height() * coins / top; };
    for (int i = 0; i * step <= top; ++i) {
        p.setPen(QPen(QColor(i ? "#0d323a" : "#23474b"), 1));
        p.drawLine(QPointF(place.left(), y(i * step)), QPointF(place.right(), y(i * step)));
        p.setPen(QColor("#7fa3a7"));
        p.drawText(QRectF(4, y(i * step) - 9, place.left() - 12, 18), Qt::AlignRight | Qt::AlignVCenter, shownMoney(QLocale(QLocale::English).toString(i * step, 'g', 6)));
    }
    const double wide = place.width() / double(bars_.size()), body = std::clamp(wide * .72, std::min(2., wide), 46.);
    // One sum on a bar, from the bottom; `base`: what is under it already.
    const auto pile = [&](double x, double base, const std::array<qint64, 3>& coins, double lift) {
        for (size_t kind = 0; kind < 3; ++kind) {
            const double part = double(coins[kind]) / coin;
            if (part <= 0) continue;
            // Two pixels between the parts, so that they are told apart without their colour.
            const QRectF piece(x - body / 2, y(base + part) - lift, body, std::max(1., y(base) - y(base + part) - (base > 0 ? 1.5 : 0)));
            QLinearGradient round(piece.topLeft(), piece.topRight()); // a column, lit from its left
            const QColor ink = Inks[kind];
            round.setColorAt(0, ink.darker(118));
            round.setColorAt(.28, motion::between(ink, QColor("#ffffff"), .22));
            round.setColorAt(.6, ink);
            round.setColorAt(1, ink.darker(142));
            p.fillRect(piece, body >= 8 ? QBrush(round) : QBrush(ink));
            base += part;
        }
    };
    const int every = std::max(1, int(std::ceil(82 / wide))); // the last date is moved to the left to stay whole
    for (qsizetype i = 0; i < bars_.size(); ++i) {
        const auto& bar = bars_[i];
        if (place.left() + wide * (double(i) + 1) + 40 < event->rect().left() || place.left() + wide * double(i) - 40 > event->rect().right()) continue;
        const double x = place.left() + wide * (double(i) + .5);
        if (i == chosen_) p.fillRect(QRectF(x - wide / 2, place.top(), wide, place.height()), QColor("#0a2830"));
        if (motion_.moving() && i < before_.size() && before_[i].total() < bar.sum.total()) {
            // What has just been earned falls in its colour on what was there, and melts into the bar.
            const double at = motion_.at() * LandMs, melted = motion::soft(motion::part(at, MeltsAt, LandMs));
            const auto& old = before_[i];
            std::array<qint64, 3> added{};
            for (size_t kind = 0; kind < 3; ++kind) added[kind] = std::max<qint64>(0, bar.sum.coins[kind] - old.coins[kind]);
            const double base = double(old.total()) / coin, high = y(base) - y(base + double(added[0] + added[1] + added[2]) / coin);
            const double lift = (y(base) - place.top() + 4) * (1 - motion::soft(motion::part(at, 0, FallMs)));
            p.save();
            p.setClipRect(QRectF(x - wide / 2 - 14, place.top() - 4, wide + 28, place.height() + 5), Qt::IntersectClip);
            pile(x, 0, old.coins, 0);
            pile(x, base, added, lift);
            if (added[0] && body >= 14) {
                const int side = 16;
                p.setOpacity(1 - melted);
                p.setPen(Qt::NoPen);
                p.setBrush(QColor("#04161b")); // a gold rosette on a gold bar would not be seen
                p.drawEllipse(QPointF(x, y(base) - lift - high / 2), 10.5, 10.5);
                gapRosetteIcon(MeritTier::Gold, false).paint(&p, QRect(int(x) - side / 2, int(y(base) - lift - high / 2) - side / 2, side, side));
            }
            p.setOpacity(melted);
            pile(x, 0, bar.sum.coins, 0);
            p.setOpacity(1);
            motion::drawGlow(p, QPointF(x, y(base)), std::min(24., wide / 2 + 14), added[0] ? Inks[0] : added[1] ? Inks[1] : Inks[2], motion::bump(at, FallMs - 50, FallMs + 750));
            p.restore();
        } else
            pile(x, 0, bar.sum.coins, 0);
        if ((bars_.size() - 1 - i) % every == 0) {
            p.setPen(QColor("#7fa3a7"));
            const bool month = bar.step == wallet::EarnedStep::Month, years = month && bars_.size() > 12;
            const auto text = QLocale(QLocale::English).toString(bar.from, years ? "MMM yyyy" : month ? "MMM" : "d MMM");
            const double left = std::min(x - 40, double(width()) - 84);
            p.drawText(QRectF(left, place.bottom() + 5, 80, 18), Qt::AlignCenter, text);
        }
    }
    // One line above, always at the same place: the bar under the mouse or the keys, or what the colours mean.
    double at = place.left();
    const auto say = [&](const QString& text, const QColor& ink, bool mark) {
        if (mark) { p.fillRect(QRectF(at, 14, 9, 9), ink); at += 14; }
        p.setPen(mark ? QColor("#c9eee7") : ink);
        p.drawText(QPointF(at, 23), text);
        at += p.fontMetrics().horizontalAdvance(text) + 16;
    };
    if (chosen_ >= 0 && chosen_ < bars_.size()) {
        const auto& bar = bars_[chosen_];
        say(barName(bar) + ": " + money(bar.sum.total()) + " " + unit_, QColor("#e8fffb"), false);
        for (size_t kind = 0; kind < 3; ++kind) if (const auto count = bar.sum.rewards[kind]) {
            const auto coins = money(bar.sum.coins[kind]);
            // One payment covers all the audits of a week: its count says nothing about them (Alex, 26 Dec 2026).
            if (kind == size_t(wallet::Earned::Audits)) { say("Weekly audit pay, " + coins, Inks[kind], true); continue; }
            auto name = QString(Names[kind]).toLower();
            if (count == 1) name.chop(1);
            say(QString("%1 %2, %3").arg(count).arg(name, coins), Inks[kind], true);
        }
    } else for (size_t kind = 0; kind < 3; ++kind) say(Names[kind], Inks[kind], true);
}
void EarningsChart::choose(int index)
{
    index = index >= 0 && index < bars_.size() ? index : -1;
    if (index == chosen_) return;
    chosen_ = index;
    setCursor(index >= 0 && onSee ? Qt::PointingHandCursor : Qt::ArrowCursor);
    update();
}
void EarningsChart::mouseMoveEvent(QMouseEvent* event)
{
    const auto place = area();
    choose(bars_.isEmpty() || !place.contains(event->position()) ? -1 : int((event->position().x() - place.left()) / place.width() * double(bars_.size())));
}
void EarningsChart::mousePressEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton && chosen_ >= 0 && onSee) onSee(bars_[chosen_].from, bars_[chosen_].to);
}
void EarningsChart::leaveEvent(QEvent* event) { QWidget::leaveEvent(event); if (!hasFocus()) choose(-1); }
void EarningsChart::hideEvent(QHideEvent* event) { QWidget::hideEvent(event); motion_.finish(); }
void EarningsChart::focusInEvent(QFocusEvent* event) { QWidget::focusInEvent(event); if (chosen_ < 0) choose(int(bars_.size()) - 1); update(); }
void EarningsChart::focusOutEvent(QFocusEvent* event) { QWidget::focusOutEvent(event); choose(-1); update(); }
void EarningsChart::keyPressEvent(QKeyEvent* event)
{
    const int last = int(bars_.size()) - 1;
    switch (event->key()) {
    case Qt::Key_Left: return choose(std::max(0, chosen_ - 1));
    case Qt::Key_Right: return choose(std::min(last, chosen_ + 1));
    case Qt::Key_Home: return choose(0);
    case Qt::Key_End: return choose(last);
    case Qt::Key_Return: case Qt::Key_Enter: case Qt::Key_Space: if (chosen_ >= 0 && onSee) onSee(bars_[chosen_].from, bars_[chosen_].to); return;
    default: QWidget::keyPressEvent(event);
    }
}

// ---- The page ------------------------------------------------------------------------------------------------------
WalletEarningsPage::WalletEarningsPage(const QString& unit, QWidget* parent) : QWidget(parent), unit_(unit)
{
    setObjectName("pgn-wallet-earnings");
    auto* box = new QVBoxLayout(this);
    box->setContentsMargins(0, 12, 0, 4);
    box->setSpacing(10);
    auto* figures = new QHBoxLayout;
    figures->setSpacing(10);
    const std::array names{"Today", "Last 7 days", "Last 30 days", "Since the first reward"};
    const std::array keys{"today", "week", "month", "all"};
    for (size_t i = 0; i < 4; ++i) {
        auto* card = walletCard();
        auto* inside = new QVBoxLayout(card);
        inside->setContentsMargins(14, 8, 14, 8);
        inside->setSpacing(1);
        auto* name = new QLabel(QString("%1 · %2").arg(names[i], unit_));
        name->setStyleSheet(WalletCaptionStyle());
        inside->addWidget(name);
        sums_[i] = new QLabel(QString(QChar(0x2014)));
        sums_[i]->setObjectName(QString("pgn-wallet-earned-%1").arg(keys[i]));
        sums_[i]->setStyleSheet(walletMonoStyle(18));
        inside->addWidget(sums_[i]);
        rolls_[i] = new WalletRoll(sums_[i]);
        counts_[i] = walletLabel({}, "quiet");
        counts_[i]->setWordWrap(false);
        inside->addWidget(counts_[i]);
        figures->addWidget(card, 1);
    }
    box->addLayout(figures);
    auto* tools = new QHBoxLayout;
    tools->setSpacing(6);
    steps_ = new QButtonGroup(this);
    const std::array steps{"Day by day", "By week", "By month"};
    for (int i = 0; i < 3; ++i) {
        auto* chip = new ChartChip(steps[size_t(i)]);
        chip->setObjectName(QString("pgn-wallet-earned-step-%1").arg(i));
        chip->setChecked(i == 0);
        steps_->addButton(chip, i);
        tools->addWidget(chip);
    }
    period_ = new QComboBox;
    period_->setObjectName("pgn-wallet-earned-period");
    period_->setAccessibleName("Dates shown");
    period_->setStyleSheet("QComboBox,QComboBox QAbstractItemView{font:13px 'Segoe UI';}"); // as in History
    period_->addItems({"Latest", "Last 365 days", "This year", "Since the first reward", "Choose dates\u2026"});
    tools->addSpacing(6);
    tools->addWidget(period_);
    for (auto** day : {&from_, &to_}) {
        *day = new QDateEdit(day == &from_ ? QDate::currentDate().addMonths(-1) : QDate::currentDate());
        (*day)->setObjectName(day == &from_ ? "pgn-wallet-earned-from" : "pgn-wallet-earned-to");
        (*day)->setAccessibleName(day == &from_ ? "First day" : "Last day");
        (*day)->setCalendarPopup(true);
        (*day)->setStyleSheet("QDateEdit{font:13px 'Segoe UI';}");
        (*day)->setDisplayFormat("yyyy-MM-dd");
        (*day)->hide();
        tools->addWidget(*day);
    }
    tools->addStretch(1);
    // The shares over the last thirty days, in the colours of the bars.
    for (size_t i = 0; i < 3; ++i) {
        kinds_[i] = new QLabel;
        kinds_[i]->setObjectName(std::array{"pgn-wallet-earned-share-golds", "pgn-wallet-earned-share-rosettes", "pgn-wallet-earned-share-audits"}[i]);
        kinds_[i]->setTextFormat(Qt::RichText);
        kinds_[i]->setToolTip(QString("Share of your coins of the last 30 days that came from %1").arg(QString(Names[i]).toLower()));
        tools->addWidget(kinds_[i]);
        tools->addSpacing(8);
    }
    box->addLayout(tools);
    hint_ = walletLabel({}, "quiet");
    hint_->setObjectName("pgn-wallet-earnings-hint");
    box->addWidget(hint_);
    chart_ = new EarningsChart(unit_);
    box->addWidget(chart_, 1);
    box->addStretch(0); // keeps the rest at the top while the chart is away
    // Other bars: nothing falls on them, only what is earned while they are on screen.
    const auto anew = [this] { chart_->present({}); present(); };
    connect(steps_, &QButtonGroup::idClicked, this, anew);
    connect(period_, &QComboBox::currentIndexChanged, this, [this, anew](int chosen) {
        for (auto* day : {from_, to_}) day->setVisible(chosen == int(Period::Chosen));
        anew();
    });
    for (auto* day : {from_, to_}) connect(day, &QDateEdit::dateChanged, this, anew);
    present();
}
void WalletEarningsPage::setScripts(const QStringList& scripts)
{
    if (scripts == scripts_) return;
    scripts_ = scripts;
    known_ = false;
    all_ = {};
    present();
    refresh();
}
void WalletEarningsPage::setSee(std::function<void(QDate, QDate)> see) { chart_->onSee = std::move(see); }
void WalletEarningsPage::redraw() { present(); chart_->update(); }
void WalletEarningsPage::refresh()
{
    if (reading_) { again_ = true; return; }
    const auto [file, genesis] = source ? source() : std::pair<QString, QString>{};
    if (file.isEmpty() || genesis.isEmpty() || scripts_.isEmpty()) return present();
    // Read again only when the Explorer has written something since.
    const QFileInfo base(file), journal(file + "-wal");
    const auto stamp = QString("%1 %2 %3 %4").arg(base.lastModified().toMSecsSinceEpoch()).arg(base.size()).arg(journal.exists() ? journal.lastModified().toMSecsSinceEpoch() : 0).arg(journal.size());
    if (known_ && stamp == stamp_) return present();
    stamp_ = stamp;
    reading_ = true;
    const QPointer<WalletEarningsPage> weak(this);
    QThreadPool::globalInstance()->start([weak, file, genesis, scripts = scripts_] {
        auto read = wallet::readEarnings(file, genesis, scripts);
        QMetaObject::invokeMethod(QCoreApplication::instance(), [weak, scripts, read = std::move(read)] {
            if (!weak) return;
            weak->reading_ = false;
            if (read && scripts == weak->scripts_) { weak->all_ = *read; weak->known_ = true; }
            weak->present();
            if (std::exchange(weak->again_, false)) weak->refresh();
        }, Qt::QueuedConnection);
    });
}
QList<wallet::EarnedBar> WalletEarningsPage::bars(const QDate& today) const
{
    const auto step = wallet::EarnedStep(std::max(0, steps_->checkedId()));
    const QDate one = from_->date(), other = to_->date();
    switch (Period(period_->currentIndex())) {
    case Period::Year: return wallet::earnedBars(all_, step, today.addDays(-364), today);
    case Period::ThisYear: return wallet::earnedBars(all_, step, QDate(today.year(), 1, 1), today);
    case Period::All: return all_.hours.isEmpty() ? QList<wallet::EarnedBar>{} : wallet::earnedBars(all_, step, QDateTime::fromSecsSinceEpoch(all_.hours.first().hour).toLocalTime().date(), today);
    case Period::Chosen: return wallet::earnedBars(all_, step, std::min(one, other), std::min(std::max(one, other), today));
    default: return wallet::earnedBars(all_, step, step == wallet::EarnedStep::Day ? 30 : step == wallet::EarnedStep::Week ? 26 : 12, today);
    }
}
void WalletEarningsPage::present()
{
    const auto today = QDate::currentDate();
    const std::array since{today, today.addDays(-6), today.addDays(-29), QDate()};
    std::array<wallet::EarnedSum, 4> sums;
    for (size_t i = 0; i < 4; ++i) {
        sums[i] = wallet::earnedSince(all_, since[i]);
        const auto rewards = sums[i].rewards[0] + sums[i].rewards[1] + sums[i].rewards[2];
        const auto words = known_ ? money(sums[i].total()) : QString(QChar(0x2014));
        const auto write = [&] { sums_[i]->setText(words); };
        const auto before = std::exchange(drawn_[i], known_ ? std::optional(sums[i].total()) : std::nullopt);
        if (known_ && before && *before != sums[i].total()) rolls_[i]->change(write, 460); else write();
        sums_[i]->setToolTip(known_ ? shownMoney(wallet::formatAtomicPgn(sums[i].total())) + " " + unit_ : QString{});
        counts_[i]->setText(!known_ ? QString{} : rewards == 1 ? QString("1 reward") : QString("%1 rewards").arg(rewards));
    }
    const auto month = double(std::max<qint64>(1, sums[2].total()));
    for (size_t i = 0; i < 3; ++i) {
        kinds_[i]->setVisible(known_ && sums[2].total());
        kinds_[i]->setText(QString("<span style='color:%1'>\u25a0</span> %2 %3%").arg(Inks[i].name(), Names[i]).arg(std::lround(100. * double(sums[2].coins[i]) / month)));
    }
    auto shown = known_ && sums[3].total() ? bars(today) : QList<wallet::EarnedBar>{};
    const bool cut = shown.size() > MostBars;
    if (cut) shown.remove(0, shown.size() - MostBars);
    const auto behind = known_ ? QDateTime::currentSecsSinceEpoch() - all_.readTo : 0;
    const auto hint = scripts_.isEmpty() ? QString("The wallet has no address yet: nothing can be paid to it.")
        : !known_ ? QString("The Explorer reads the blocks first. What this wallet earned appears here as soon as it has read them; opening the Explorer tab starts it.")
        : !sums[3].total() ? QString("No mining reward yet. Each one appears here with its reason: a Gold, a rosette or the weekly audit pay.")
        : cut ? QString("Day by day shows one year at most, the latest of these dates. By week and By month show them all.")
        : behind > 3 * 3600 ? "Read up to " + walletWhen(all_.readTo).toLower() + ": the Explorer reads the rest." : QString{};
    if (hint_->text() != hint) hint_->setText(hint);
    hint_->setVisible(!hint.isEmpty());
    chart_->setVisible(known_ && sums[3].total());
    chart_->present(std::move(shown));
    if (onSummary) onSummary(known_ && sums[3].total() ? QString("Earned today %1 \u00b7 last 7 days %2").arg(money(sums[0].total()), money(sums[1].total())) : QString{});
}
}
