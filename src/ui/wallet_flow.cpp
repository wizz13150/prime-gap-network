#include "ui/wallet_flow.h"
#include "ui/gap_flow_motion.h"
#include "ui/wallet_contacts.h"
#include "ui/wallet_widgets.h"
#include "wallet/exact_rpc_money.h"
#include <QApplication>
#include <QDateTime>
#include <QElapsedTimer>
#include <QLinearGradient>
#include <QEvent>
#include <QKeyEvent>
#include <QMap>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QStyle>
#include <QToolTip>
#include <array>
#include <cmath>
#include <memory>
#include <numbers>

namespace pgn::ui {
namespace {
double ease(double x) { x = std::clamp(x, 0., 1.); return x * x * (3 - 2 * x); }
QColor faded(QColor color, double strength) { color.setAlphaF(float(std::clamp(strength, 0., 1.))); return color; }
const QColor Gold("#ffd46b"), Living("#69efc5"), Leaving("#7fd0ff"), Quiet("#7fa3a7"), Bright("#e8fffb");
double along(double from, double to, qint64 movedAt, qint64 now, int duration)
{
    return from + (to - from) * ease(double(now - movedAt) / duration);
}
double stepPlace(WalletFlowModel::Step step) { return std::array{.12, .40, .68, 1.}[std::size_t(step)]; }
}

// ---- The facts -----------------------------------------------------------------------------------------------------
double WalletFlowModel::Reward::place(qint64 now) const { return along(from, to, movedAt, now, isNew ? EnterMs : MoveMs); }
double WalletFlowModel::Payment::place(qint64 now) const { return along(from, place_, movedAt, now, MoveMs); }
void WalletFlowModel::forget() { *this = {}; }
bool WalletFlowModel::waitingPayment() const { return std::ranges::any_of(payments_, [](const Payment& one) { return one.step != Step::Settled; }); }
qint64 WalletFlowModel::ripening() const { qint64 sum = 0; for (const auto& one : rewards_) sum += one.amount; return sum; }
std::optional<qint64> WalletFlowModel::readyAt(const Reward& reward, qint64 nowSeconds) const
{
    return nowSeconds + qint64(std::max(0, RewardDepth - reward.confirmations) * blockSeconds_);
}
std::optional<qint64> WalletFlowModel::nextReady(qint64 nowSeconds) const
{
    if (rewards_.isEmpty()) return {};
    const auto oldest = std::ranges::max_element(rewards_, {}, &Reward::confirmations);
    return readyAt(*oldest, nowSeconds);
}
bool WalletFlowModel::moving(qint64 now) const
{
    const auto fresh = [now](qint64 at, int duration) { return at >= 0 && now - at < duration; };
    if (fresh(blockAt_, BlockMs) || (arrival_ && fresh(arrival_->at, ArrivalMs))) return true;
    for (const auto& one : rewards_) if (one.from != one.to && fresh(one.movedAt, one.isNew ? EnterMs : MoveMs)) return true;
    for (const auto& one : payments_) if (one.from != one.place_ && fresh(one.movedAt, MoveMs)) return true;
    return false;
}
void WalletFlowModel::read(const Reading& reading, qint64 now)
{
    QMap<int, Reward> blocks; // by confirmations: the coins of one block
    QList<Payment> payments;
    struct Mark { int confirmations{}; qint64 time{}; } oldest, newest; // blocks of this wallet, to measure the time between two
    QHash<QString, int> confirmed;
    bool block = false;
    qint64 landed = 0;
    more_ = 0;
    for (const auto& entry : reading.entries) {
        const auto category = entry.value("category").toString(), txid = entry.value("txid").toString();
        const int confirmations = entry.value("confirmations").toInt();
        const auto amount = wallet::exactAtomicField(entry, "amount").value_or(0), time = qint64(entry.value("time").toDouble());
        const auto blockTime = qint64(entry.value("blocktime").toDouble(double(time)));
        confirmed.insert(txid, confirmations);
        if (const auto before = confirmations_.constFind(txid); before != confirmations_.cend() && confirmations > *before) block = true;
        if (confirmations > 0 && blockTime > 0) {
            if (!newest.confirmations || confirmations < newest.confirmations) newest = {confirmations, blockTime};
            if (confirmations > oldest.confirmations) oldest = {confirmations, blockTime};
        }
        if (entry.value("abandoned").toBool()) continue; // given up in the wallet: it goes nowhere
        if (category == "immature" && confirmations > 0) {
            auto& one = blocks[confirmations];
            one.confirmations = confirmations;
            one.amount += amount;
            one.time = time;
            one.txid = txid;
            ++one.coins;
        } else if ((category == "send" && confirmations >= 0 && confirmations < PaymentDepth) || (category == "receive" && confirmations == 0)) {
            if (payments.size() == MostPayments) { ++more_; continue; }
            Payment one;
            one.txid = txid;
            one.incoming = category == "receive";
            one.confirmations = confirmations;
            one.amount = std::abs(amount);
            one.time = time;
            // Of a payment received, the wallet knows the address it arrived on, and not who sent it.
            const auto address = one.incoming ? QString{} : entry.value("address").toString();
            const auto [name, color] = reading.nameOf && !address.isEmpty() ? reading.nameOf(address) : std::pair(QString{}, 7);
            one.to = name;
            one.address = address;
            one.color = color;
            one.probable = entry.value("payee_probable").toBool();
            one.step = confirmations > 0 ? Step::InBlock : one.incoming || reading.seen.value(txid) ? Step::Seen : Step::Sent;
            payments.append(one);
        }
    }
    // What has just arrived stays a moment at the end of its way.
    for (const auto& before : payments_) {
        if (std::ranges::any_of(payments, [&](const Payment& one) { return one.txid == before.txid && one.incoming == before.incoming; })) continue;
        if (confirmed.value(before.txid) < (before.incoming ? 1 : PaymentDepth) || payments.size() == MostPayments) continue;
        if (before.step == Step::Settled && now - before.movedAt > ArrivalMs) continue;
        auto one = before;
        one.confirmations = confirmed.value(before.txid);
        if (before.incoming && before.step != Step::Settled) landed += one.amount;
        one.step = Step::Settled;
        payments.append(one);
    }
    // Six blocks at least: fewer tell more of luck than of the network.
    if (reading.blockSeconds > 0) blockSeconds_ = reading.blockSeconds;
    else if (oldest.confirmations - newest.confirmations >= 6 && newest.time > oldest.time)
        blockSeconds_ = std::clamp(double(newest.time - oldest.time) / (oldest.confirmations - newest.confirmations), 60., 7200.);

    QList<Reward> rewards;
    for (auto one : blocks) {
        const double place = double(one.confirmations) / RewardDepth;
        const auto before = std::ranges::find_if(rewards_, [&](const Reward& old) { return old.txid == one.txid; });
        one.to = place;
        if (before != rewards_.end()) {
            const bool same = before->to == place;
            one.from = same ? before->from : before->place(now);
            one.movedAt = same ? before->movedAt : now;
            one.isNew = same && before->isNew;
        } else {
            one.from = known_ ? 0 : place;
            one.movedAt = now;
            one.isNew = known_;
        }
        rewards.append(one);
    }
    // A reward that ripened between two readings has just entered the balance.
    for (const auto& old : rewards_)
        if (std::ranges::any_of(reading.entries, [&](const QJsonObject& entry) { return entry.value("txid") == old.txid && entry.value("category") == "generate"; })) landed += old.amount;
    for (auto& one : payments) {
        const auto before = std::ranges::find_if(payments_, [&](const Payment& old) { return old.txid == one.txid && old.incoming == one.incoming; });
        // In a block, it goes on to the end with each block that covers it.
        one.place_ = one.step == Step::InBlock ? std::lerp(stepPlace(Step::InBlock), 1., double(one.confirmations - 1) / (PaymentDepth - 1)) : stepPlace(one.step);
        const bool same = before != payments_.end() && before->place_ == one.place_;
        one.from = same ? before->from : before != payments_.end() ? before->place(now) : known_ ? 0 : one.place_;
        one.movedAt = same ? before->movedAt : now;
    }
    if (landed > 0) arrival_ = Arrival{landed, now};
    else if (arrival_ && now - arrival_->at > ArrivalMs) arrival_.reset();
    if (block) blockAt_ = now;
    confirmations_ = std::move(confirmed);
    rewards_ = std::move(rewards);
    payments_ = std::move(payments);
    known_ = true;
}

// ---- The picture ---------------------------------------------------------------------------------------------------
WalletFlowView::WalletFlowView(const QString& unit, bool paymentsOnly, QWidget* parent) : QWidget(parent), unit_(unit), paymentsOnly_(paymentsOnly)
{
    setObjectName(paymentsOnly ? "pgn-wallet-way" : "pgn-wallet-flow");
    setMouseTracking(true);
    setFocusPolicy(Qt::TabFocus); // the arrows go from coin to coin, Enter opens the one chosen
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    auto clock = std::make_shared<QElapsedTimer>();
    clock->start();
    milliseconds_ = [clock] { return clock->elapsed(); };
    connect(&clock_, &QTimer::timeout, this, [this] {
        if (!isVisible() || window()->isMinimized()) { clock_.stop(); return; }
        update();
        pace();
    });
    describe();
}
QString WalletFlowView::money(qint64 amount) { return shownMoney(wallet::formatAtomicPgn(amount, true)); }
bool WalletFlowView::animated() { return QApplication::style()->styleHint(QStyle::SH_Widget_Animation_Duration) != 0; }
void WalletFlowView::read(WalletFlowModel::Reading reading)
{
    model_.read(reading, milliseconds_());
    describe();
    update();
    pace();
}
void WalletFlowView::forget()
{
    model_.forget();
    available_.reset();
    ripening_.reset();
    describe();
    update();
    pace();
}
void WalletFlowView::setSums(std::optional<qint64> available, std::optional<qint64> ripening)
{
    if (available_ == available && ripening_ == ripening) return;
    available_ = available;
    ripening_ = ripening;
    describe();
    update();
}
void WalletFlowView::pace()
{
    if (!isVisible() || window()->isMinimized() || !animated()) return clock_.stop();
    // 30 pictures a second while something changes place, 12 while something waits, none at rest.
    const int wanted = model_.moving(milliseconds_()) ? 33 : model_.waiting() ? 83 : 0;
    if (!wanted) return clock_.stop();
    if (!clock_.isActive() || clock_.interval() != wanted) clock_.start(wanted);
}
void WalletFlowView::showEvent(QShowEvent* event) { QWidget::showEvent(event); pace(); }
void WalletFlowView::hideEvent(QHideEvent* event) { QWidget::hideEvent(event); clock_.stop(); }
void WalletFlowView::resizeEvent(QResizeEvent* event) { QWidget::resizeEvent(event); update(); }
// The wallet reads its latest entries first. When the older rewards are not among them, the picture shows the latest ones
// and gives no hour that could be wrong.
QString WalletFlowView::nextWords() const
{
    const auto next = model_.nextReady(QDateTime::currentSecsSinceEpoch());
    if (!next) return {};
    return ripening_ && *ripening_ > model_.ripening() ? QString("the latest ones are drawn") : "the next can be spent " + walletClockWords(*next);
}
// The same facts in words, for a screen reader and for whoever does not want to look at a picture.
void WalletFlowView::describe()
{
    QStringList words;
    if (!model_.rewards().isEmpty()) {
        words.append(money(ripening_.value_or(model_.ripening())) + " " + unit_ + " of rewards on their way");
        if (const auto next = nextWords(); !next.isEmpty()) words.append(next);
    }
    for (const auto& one : model_.payments())
        words.append(money(one.amount) + " " + unit_ + (one.incoming ? QString(" coming in") : one.to.isEmpty() ? QString() : " to " + one.to) + ": " +
                     (one.step == WalletFlowModel::Step::Settled ? QString("settled") : one.step == WalletFlowModel::Step::InBlock ? QString("in a block") :
                      one.step == WalletFlowModel::Step::Seen ? QString("seen by the network") : QString("sent")));
    setAccessibleName("Coins on their way");
    setAccessibleDescription(words.isEmpty() ? QString("No coin is on its way.") : words.join(". "));
}
const QImage& WalletFlowView::light(const QColor& color)
{
    auto& image = lights_[color.rgb()];
    if (!image.isNull()) return image;
    image = QImage(40, 40, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter p(&image);
    QRadialGradient glow(QPointF(20, 20), 20);
    glow.setColorAt(0, faded(color, .78));
    glow.setColorAt(1, faded(color, 0));
    p.fillRect(image.rect(), glow);
    return image;
}
// The balance stands where the two ways meet; payments keep a third of the width.
double WalletFlowView::heart() const { return paymentsOnly_ ? 48 : width() * (width() < 700 ? .56 : .62); }
double WalletFlowView::leftEnd() const { return heart() - 46; }
double WalletFlowView::rightStart() const { return heart() + 46; }
void WalletFlowView::paintEvent(QPaintEvent*)
{
    ++frames_;
    spots_.clear();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(hasFocus() ? Living : QColor("#17434d"), 1));
    p.setBrush(QColor("#061b22"));
    p.drawRoundedRect(QRectF(rect()).adjusted(.5, .5, -.5, -.5), 8, 8);
    const auto now = milliseconds_();
    const bool live = animated();
    const double seconds = live ? now / 1000. : 0;
    if (!paymentsOnly_) drawRewards(p, now, seconds, live);
    drawPayments(p, now, seconds, live);
    // A block arrives: its light goes through the whole picture once, and pushes everything one step.
    if (const auto age = model_.blockAt() < 0 ? qint64(-1) : now - model_.blockAt(); live && age >= 0 && age < WalletFlowModel::BlockMs) {
        const double u = double(age) / WalletFlowModel::BlockMs, x = ease(u) * width();
        QLinearGradient wave(x - 110, 0, x + 6, 0);
        wave.setColorAt(0, faded(Living, 0));
        wave.setColorAt(1, faded(Living, .20 * (1 - u * .6)));
        p.fillRect(QRectF(x - 110, 2, 116, height() - 4), wave);
    }
    drawHeart(p, now);
}
void WalletFlowView::drawRewards(QPainter& p, qint64 now, double seconds, bool live)
{
    const auto today = QDateTime::currentSecsSinceEpoch();
    const double x0 = 22, x1 = leftEnd(), y = height() * .56;
    QFont title("Segoe UI"), small("Segoe UI");
    title.setPixelSize(13);
    title.setWeight(QFont::DemiBold);
    small.setPixelSize(12);
    p.setFont(title);
    p.setPen(Bright);
    const bool none = model_.rewards().isEmpty();
    const auto head = none ? QString("Rewards on their way") : money(ripening_.value_or(model_.ripening())) + " " + unit_ + " on their way";
    p.drawText(QRectF(18, 10, x1 - 18, 20), Qt::AlignLeft | Qt::AlignVCenter, head);
    const double told = QFontMetricsF(title).horizontalAdvance(head) + 14;
    p.setFont(small);
    p.setPen(Quiet);
    const auto more = none ? (model_.known() ? QString("No reward is ripening.") : QString("Reading the wallet\u2026")) : nextWords();
    p.drawText(QRectF(18 + told, 10, std::max(0., x1 - 18 - told), 20), Qt::AlignLeft | Qt::AlignVCenter, QFontMetricsF(small).elidedText(more, Qt::ElideRight, std::max(0., x1 - 18 - told)));

    // The way, and the clock along it: a place is a remaining time.
    QLinearGradient bed(x0, 0, x1, 0);
    bed.setColorAt(0, faded(Gold, .10));
    bed.setColorAt(1, faded(Living, .34));
    p.setPen(QPen(QBrush(bed), 2, Qt::SolidLine, Qt::RoundCap));
    p.drawLine(QPointF(x0, y), QPointF(x1, y));
    const double whole = WalletFlowModel::RewardDepth * model_.blockSeconds();
    const int parts = x1 - x0 < 420 ? 2 : 4;
    for (int i = 0; i < parts; ++i) {
        const double u = double(i) / parts, x = std::lerp(x0, x1, u), hours = whole * (1 - u) / 3600;
        p.setPen(QPen(faded(Quiet, .45), 1));
        p.drawLine(QPointF(x, y + 12), QPointF(x, y + 16));
        p.setPen(Quiet);
        p.drawText(QRectF(x - (i ? 60 : 4), y + 18, 120, 18), (i ? Qt::AlignHCenter : Qt::AlignLeft) | Qt::AlignVCenter,
                   hours >= 1.5 ? QString("in %1 h").arg(std::lround(hours)) : QString("in %1 min").arg(std::lround(hours * 60)));
    }
    double largest = 1;
    for (const auto& one : model_.rewards()) largest = std::max(largest, double(one.amount));
    for (const auto& one : model_.rewards()) {
        const double u = one.place(now), seed = flowSeed(std::uint32_t(qHash(one.txid)));
        const double radius = 3.2 + 4.3 * std::sqrt(double(one.amount) / largest);
        QPointF at(std::lerp(x0, x1, u), y);
        // What waits floats, less and less as it ripens: at the balance it is still.
        if (live) at += QPointF(flowNoise(seed + .37, seconds * .5) * 2.2, flowNoise(seed, seconds * .42 + seed * 31) * 9 + std::sin(seconds * (.5 + seed) + seed * 9) * 3) * (1 - .8 * u);
        else at.ry() += (seed - .5) * 10;
        const double fresh = one.isNew ? 1 - ease(double(now - one.movedAt) / (3. * WalletFlowModel::EnterMs)) : 0;
        const auto color = QColor::fromRgbF(float(std::lerp(Gold.redF(), Living.redF(), u * u)), float(std::lerp(Gold.greenF(), Living.greenF(), u * u)), float(std::lerp(Gold.blueF(), Living.blueF(), u * u)));
        if (live && one.from != one.to) {
            const double done = double(now - one.movedAt) / (one.isNew ? WalletFlowModel::EnterMs : WalletFlowModel::MoveMs);
            if (done < 1) {
                p.setPen(QPen(faded(color, .5 * (1 - done)), radius * .9, Qt::SolidLine, Qt::RoundCap));
                p.drawLine(QPointF(std::lerp(x0, x1, std::max(one.from, u - .03)), at.y()), at);
            }
        }
        const double halo = radius * (3.1 + fresh * 2.5);
        p.setOpacity(hovered_ == one.txid ? 1 : .55 + .45 * fresh);
        p.drawImage(QRectF(at.x() - halo, at.y() - halo, halo * 2, halo * 2), light(color));
        p.setOpacity(1);
        p.setPen(hovered_ == one.txid ? QPen(Bright, 1.4) : QPen(faded(color.lighter(140), .8), .8));
        p.setBrush(color);
        p.drawEllipse(at, radius, radius);
        if (one.isNew && fresh > 0 && live) {
            const double ring = double((now - one.movedAt) % 1200) / 1200;
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(faded(color, (1 - ring) * fresh), 1.2));
            p.drawEllipse(at, radius + ring * 16, radius + ring * 16);
        }
        spots_.append({at, radius + 4, one.txid, QString("%1 %2 · found %3\nCan be spent %4").arg(money(one.amount), unit_, walletWhen(one.time).toLower(), walletClockWords(*model_.readyAt(one, today)))});
    }
}
void WalletFlowView::drawHeart(QPainter& p, qint64 now)
{
    const QPointF at(heart(), height() * .56);
    const auto arrival = model_.arrival();
    const double age = arrival ? double(now - arrival->at) : 1e9, pulse = age < 1600 ? std::sin(std::numbers::pi * age / 1600) : 0;
    const double glow = 44 + pulse * 26;
    p.setOpacity(.5 + .5 * pulse);
    p.drawImage(QRectF(at.x() - glow, at.y() - glow, glow * 2, glow * 2), light(Living));
    p.setOpacity(1);
    p.setPen(QPen(Living, 1.6 + pulse));
    p.setBrush(QColor("#06211f"));
    p.drawEllipse(at, 25 + pulse * 3, 25 + pulse * 3);
    // The coins of the balance: three discs, the sign used by the whole wallet.
    p.setPen(QPen(Living, 1.3));
    for (int i = 0; i < 3; ++i) {
        p.setBrush(faded(Living, .16 + .1 * i + .4 * pulse));
        p.drawEllipse(QPointF(at.x(), at.y() + 7 - i * 6), 11, 4.4);
    }
    QFont small("Segoe UI");
    small.setPixelSize(12);
    p.setFont(small);
    p.setPen(Quiet);
    p.drawText(QRectF(at.x() - 60, at.y() + 30, 120, 18), Qt::AlignHCenter | Qt::AlignVCenter, "Your balance");
    if (arrival && age < WalletFlowModel::ArrivalMs) {
        small.setWeight(QFont::DemiBold);
        small.setPixelSize(14);
        p.setFont(small);
        const double rise = animated() ? ease(age / 900) : 1;
        p.setPen(faded(Living, animated() ? std::min(1., (WalletFlowModel::ArrivalMs - age) / 1200) : 1));
        p.drawText(QRectF(at.x() - 110, at.y() - 34 - 14 * rise, 220, 20), Qt::AlignHCenter | Qt::AlignVCenter, "+" + money(arrival->amount));
    }
}
void WalletFlowView::drawPayments(QPainter& p, qint64 now, double seconds, bool live)
{
    const double x0 = rightStart(), x1 = width() - 26;
    QFont title("Segoe UI"), small("Segoe UI");
    title.setPixelSize(13);
    title.setWeight(QFont::DemiBold);
    small.setPixelSize(12);
    p.setFont(title);
    p.setPen(Bright);
    const int count = int(model_.payments().size());
    p.drawText(QRectF(x0, 10, x1 - x0, 20), Qt::AlignLeft | Qt::AlignVCenter,
               count ? QString("%1 payment%2 on the way").arg(count + model_.morePayments()).arg(count + model_.morePayments() == 1 ? "" : "s") : QString("Payments on the way"));
    p.setFont(small);
    const double top = 38, bottom = height() - 26, gap = count > 1 ? (bottom - top - 12) / (count - 1) : 0;
    const std::array names{QString("Sent"), QString("Seen"), QString("In a block"), QString("Settled")};
    int furthest = -1;
    for (const auto& one : model_.payments()) furthest = std::max(furthest, int(one.step));
    for (int i = 0; i < 4; ++i) {
        const double x = std::lerp(x0, x1, stepPlace(WalletFlowModel::Step(i)));
        p.setPen(QPen(faded(Quiet, .22), 1, Qt::DotLine));
        p.drawLine(QPointF(x, top - 4), QPointF(x, bottom));
        p.setPen(i <= furthest ? Bright : Quiet);
        const double wide = i == 3 ? 60 : 90;
        p.drawText(QRectF(i == 3 ? x - wide + 14 : x - wide / 2, bottom + 2, wide, 18), (i == 3 ? Qt::AlignRight : Qt::AlignHCenter) | Qt::AlignVCenter, names[i]);
    }
    if (!count) {
        p.setPen(Quiet);
        p.drawText(QRectF(x0, top, x1 - x0, bottom - top), Qt::AlignCenter | Qt::TextWordWrap, model_.known() ? "The next one is followed here, step by step." : "");
        return;
    }
    for (int i = 0; i < count; ++i) {
        const auto& one = model_.payments()[i];
        const double y = count == 1 ? (top + bottom) / 2 : top + 6 + i * gap, u = one.place(now), seed = flowSeed(qHash(one.txid) % 99991);
        // A received coin comes the other way: from its sender to the balance.
        const auto place = [&](double at) { return one.incoming ? std::lerp(x1, x0, at) : std::lerp(x0, x1, at); };
        const auto color = one.incoming ? Living : Leaving;
        p.setPen(QPen(faded(color, .16), 2, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(x0, y), QPointF(x1, y));
        p.setPen(QPen(faded(color, .75), 2, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(place(0), y), QPointF(place(u), y));
        const bool waits = one.step != WalletFlowModel::Step::Settled;
        QPointF at(place(u), y);
        if (live && waits) {
            at.ry() += flowNoise(seed, seconds * .6) * 3;
            // It waits for something further on: sparks go there, and only the node brings it closer.
            for (int k = 0; k < 4; ++k) {
                const double travel = seconds * (.22 + seed * .1) + k * .25 + seed, w = travel - std::floor(travel);
                const auto spark = livingFlowPoint(at, QPointF(place(std::min(1., u + .28)), y), w, flowSeed(std::uint32_t(k * 7919 + int(std::floor(travel)))), seconds, 7);
                p.setPen(Qt::NoPen);
                p.setBrush(faded(color, .6 * std::sin(std::numbers::pi * w)));
                p.drawEllipse(spark, 1.5, 1.5);
            }
        }
        p.drawImage(QRectF(at.x() - 22, at.y() - 22, 44, 44), light(color));
        const int face = count > 2 ? 18 : 22;
        p.drawPixmap(QPointF(at.x() - face / 2., at.y() - face / 2.), contactBadge(one.to, one.color, face));
        // Who and how much, on the side the coin has left free.
        const auto told = (one.incoming ? "+" + money(one.amount) : QString(QChar(0x2212)) + money(one.amount) + (one.to.isEmpty() ? QString() : (one.probable ? "  probably " : "  ") + one.to));
        const bool right = at.x() < (x0 + x1) / 2;
        p.setPen(one.incoming ? Living : Bright);
        p.drawText(QRectF(right ? at.x() + 16 : x0, y - 17, right ? x1 - at.x() - 16 : at.x() - 16 - x0, 16), (right ? Qt::AlignRight : Qt::AlignLeft) | Qt::AlignVCenter,
                   QFontMetricsF(small).elidedText(told, Qt::ElideRight, right ? x1 - at.x() - 16 : at.x() - 16 - x0));
        if (hovered_ == one.txid) { p.setBrush(Qt::NoBrush); p.setPen(QPen(Bright, 1.4)); p.drawEllipse(at, face / 2. + 2, face / 2. + 2); }
        const QString state = one.step == WalletFlowModel::Step::Settled ? one.incoming ? QString("Arrived. You can spend it.") : QString("Settled. It can't be undone.")
            : one.step == WalletFlowModel::Step::InBlock ? QString("In a block. Settled %1").arg(walletClockWords(QDateTime::currentSecsSinceEpoch() + qint64((WalletFlowModel::PaymentDepth - one.confirmations) * model_.blockSeconds())))
            : one.incoming ? QString("On its way to you. You can spend it once it is in a block.")
            : one.step == WalletFlowModel::Step::Seen ? QString("Another node has it. It waits for the next block.") : QString("Sent. Waiting for another node to take it.");
        spots_.append({at, face / 2. + 5, one.txid, QString("%1 %2 %3\n%4").arg(money(one.amount), unit_, one.incoming ? QString("coming in") : one.to.isEmpty() ? one.address.isEmpty() ? QString() : (one.probable ? "probably to " : "to ") + one.address : (one.probable ? "probably to " : "to ") + one.to, state)});
    }
}

// ---- The hand ------------------------------------------------------------------------------------------------------
void WalletFlowView::mouseMoveEvent(QMouseEvent* event)
{
    const Spot* near = nullptr;
    double best = 1e9;
    for (const auto& spot : spots_) {
        const double far = std::hypot(spot.at.x() - event->position().x(), spot.at.y() - event->position().y());
        if (far < spot.radius + 5 && far < best) { best = far; near = &spot; }
    }
    setCursor(near ? Qt::PointingHandCursor : Qt::ArrowCursor);
    choose(near ? near->txid : QString{}, event->globalPosition().toPoint());
}
void WalletFlowView::choose(const QString& txid, const QPoint& where)
{
    if (txid == hovered_) return;
    hovered_ = txid;
    const auto spot = std::ranges::find_if(spots_, [&](const Spot& one) { return one.txid == txid; });
    if (!txid.isEmpty() && spot != spots_.end()) QToolTip::showText(where, spot->words, this); else QToolTip::hideText();
    update();
}
void WalletFlowView::keyPressEvent(QKeyEvent* event)
{
    const bool forward = event->key() == Qt::Key_Right || event->key() == Qt::Key_Down, back = event->key() == Qt::Key_Left || event->key() == Qt::Key_Up;
    if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter || event->key() == Qt::Key_Space) && !hovered_.isEmpty()) { if (onSee) onSee(hovered_); return; }
    if ((!forward && !back) || spots_.isEmpty()) return QWidget::keyPressEvent(event);
    auto spots = spots_;
    std::ranges::stable_sort(spots, {}, [](const Spot& one) { return one.at.x(); });
    const auto now = std::ranges::find_if(spots, [this](const Spot& one) { return one.txid == hovered_; });
    const auto count = spots.size(), at = now == spots.end() ? (forward ? count - 1 : 0) : qsizetype(now - spots.begin());
    const auto& next = spots[(at + (forward ? 1 : count - 1)) % count];
    choose(next.txid, mapToGlobal(next.at.toPoint() + QPoint(8, 12)));
}
void WalletFlowView::focusOutEvent(QFocusEvent* event)
{
    QWidget::focusOutEvent(event);
    choose({}, {});
    update();
}
void WalletFlowView::mousePressEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton && !hovered_.isEmpty() && onSee) onSee(hovered_);
}
void WalletFlowView::leaveEvent(QEvent* event)
{
    QWidget::leaveEvent(event);
    if (hovered_.isEmpty()) return;
    hovered_.clear();
    update();
}
bool WalletFlowView::event(QEvent* event)
{
    // Back from the task bar, or the setting of the system has changed.
    if (event->type() == QEvent::WindowActivate || event->type() == QEvent::StyleChange) pace();
    return QWidget::event(event);
}
}
