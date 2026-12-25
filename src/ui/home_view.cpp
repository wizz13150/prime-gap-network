#include "ui/home_view.h"

#include "ui/block_explorer_view.h"
#include "ui/compute_lease_presentation.h"
#include "ui/date_text.h"
#include "ui/gap_rosette.h"
#include "ui/loading_outline.h"
#include "ui/motion.h"
#include "ui/motion_marks.h"
#include "ui/motion_material.h"
#include "ui/network_series_chart.h"
#include "ui/panel_style.h"
#include "ui/refresh_button.h"
#include "wallet/currency_units.h"

#include <QAbstractListModel>
#include <QButtonGroup>
#include <QDialog>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QListView>
#include <QPainter>
#include <QResizeEvent>
#include <QScrollArea>
#include <QStackedWidget>
#include <QStyledItemDelegate>
#include <QUrl>
#include <QVBoxLayout>
#include <algorithm>
#include <limits>
#include <array>
#include <cmath>
#include <numbers>
#include <utility>

namespace pgn::ui {
namespace {

const QString unknown = QStringLiteral("—");
const QColor surface("#041920"), shade("#0a2830"), line("#1b505a");
const QColor white(panelColor::Text), dim("#a1c8cc"), mint(panelColor::Accent);
const QColor blue("#8dccff"), gold("#ffd700"), amber("#ffbd69");

QString count(std::optional<quint64> value)
{
    if (!value) return unknown;
    if (*value <= quint64(std::numeric_limits<qint64>::max())) return explorerNumber(qint64(*value));
    return QLocale(QLocale::English).toString(*value);
}

QString quantity(std::optional<double> value, int decimals = 2)
{
    return value && std::isfinite(*value) ? QLocale(QLocale::English).toString(*value, 'f', decimals) : unknown;
}

QString percent(std::optional<double> value)
{
    return value && std::isfinite(*value) ? quantity(100 * *value, 0) + u'%' : unknown;
}

QString amount(std::optional<qint64> atomic, bool showPlus = false, bool wholeWhenExact = false)
{
    if (!atomic) return unknown;
    if (wholeWhenExact && *atomic % wallet::AtomicUnitsPerCoin == 0)
        return explorerNumber(*atomic / wallet::AtomicUnitsPerCoin);
    if (*atomic == std::numeric_limits<qint64>::min()) return wallet::formatAtomicPgn(*atomic, true);
    const auto sign = *atomic < 0 ? QStringLiteral("−") : showPlus && *atomic > 0 ? QStringLiteral("+") : QString{};
    return sign + explorerCoins(std::abs(*atomic), true);
}

QString known(const std::optional<QString>& value) { return value && !value->isEmpty() ? *value : unknown; }

QString clockTime(const QDateTime& value)
{
    static const auto utc = QTimeZone::utc();
    return value.isValid() ? dateText(value.toSecsSinceEpoch(), utc).right(5) : unknown;
}

QString fullTime(const QDateTime& value)
{
    return value.isValid() ? utcDateText(value.toSecsSinceEpoch()) : unknown;
}

QString periodName(HomePeriod period)
{
    switch (period) {
    case HomePeriod::Today: return QStringLiteral("Today");
    case HomePeriod::Yesterday: return QStringLiteral("Yesterday");
    case HomePeriod::AllTime: return QStringLiteral("All time");
    }
    return unknown;
}

QString tierName(HomeTier tier)
{
    switch (tier) {
    case HomeTier::Gold: return QStringLiteral("Gold");
    case HomeTier::Silver: return QStringLiteral("Silver");
    case HomeTier::Bronze: return QStringLiteral("Bronze");
    case HomeTier::Rust: return QStringLiteral("Rust");
    }
    return unknown;
}

MeritTier meritTier(HomeTier tier)
{
    switch (tier) {
    case HomeTier::Gold: return MeritTier::Gold;
    case HomeTier::Silver: return MeritTier::Silver;
    case HomeTier::Bronze: return MeritTier::Bronze;
    case HomeTier::Rust: return MeritTier::NearMiss;
    }
    return MeritTier::Ordinary;
}

QString name(HomeKind kind)
{
    switch (kind) {
    case HomeKind::Block: return QStringLiteral("Block verified");
    case HomeKind::Gold: return QStringLiteral("Gold");
    case HomeKind::Rosette: return QStringLiteral("Rosette");
    case HomeKind::Audit: return QStringLiteral("Audit passed");
    case HomeKind::Payment: return QStringLiteral("Payment");
    case HomeKind::VerifiedWork: return QStringLiteral("Work verified");
    case HomeKind::Announcement: return QStringLiteral("Announcement");
    }
    return unknown;
}

QFont type(int pixels, bool strong = false, bool mono = false)
{
    QFont font(mono ? QStringLiteral("Consolas") : QStringLiteral("Segoe UI"));
    font.setPixelSize(pixels);
    if (strong) font.setWeight(QFont::DemiBold);
    return font;
}

QLabel* label(const QString& words, int px, QColor color = white, bool strong = false, bool mono = false)
{
    auto* out = new QLabel(words);
    out->setTextFormat(Qt::PlainText);
    out->setFont(type(px, strong, mono));
    out->setStyleSheet(QStringLiteral("color:%1").arg(color.name()));
    return out;
}

QPushButton* button(const QString& words, const char* object = nullptr)
{
    auto* out = new QPushButton(words);
    if (object) out->setObjectName(object);
    out->setCursor(Qt::PointingHandCursor);
    return out;
}

QVBoxLayout* column(QWidget* owner, int h = 0, int v = 0, int spacing = 5)
{
    auto* out = new QVBoxLayout(owner);
    out->setContentsMargins(h, v, h, v);
    out->setSpacing(spacing);
    return out;
}

QHBoxLayout* row(int spacing = 8)
{
    auto* out = new QHBoxLayout;
    out->setSpacing(spacing);
    return out;
}

QLabel* decorated(const QString& words, const QIcon& icon, int px, QColor color, QHBoxLayout* into)
{
    if (!icon.isNull()) {
        auto* badge = new QLabel;
        badge->setPixmap(icon.pixmap(18, 19));
        badge->setFixedSize(20, 20);
        into->addWidget(badge);
    }
    auto* out = label(words, px, color, true);
    into->addWidget(out);
    return out;
}

QString title(const HomeFact& fact)
{
    if (fact.firstGold == true && fact.actor) return QStringLiteral("New miner · %1").arg(*fact.actor);
    if (fact.meritRecord == true && fact.merit) return QStringLiteral("New merit record · %1").arg(quantity(fact.merit));
    if (fact.kind == HomeKind::Payment && fact.block && fact.tier) {
        return QStringLiteral("Block %1 paid %2%3").arg(count(fact.block),
            fact.personal == true ? QStringLiteral("your ") : QString{}, tierName(*fact.tier));
    }
    if (fact.kind == HomeKind::Block && fact.block) return QStringLiteral("Block %1 verified").arg(count(fact.block));
    return fact.tier ? tierName(*fact.tier) : name(fact.kind);
}

QString details(const HomeFact& fact, const std::optional<QString>& unit = {})
{
    QStringList pieces;
    pieces << clockTime(fact.time);
    if (fact.actor) pieces << explorerShortHash(*fact.actor, 8);
    if (fact.ticket) pieces << QStringLiteral("Ticket %1").arg(*fact.ticket);
    if (fact.block && fact.kind != HomeKind::Block) pieces << QStringLiteral("Block %1").arg(count(fact.block));
    if (fact.merit) pieces << QStringLiteral("Merit %1").arg(quantity(fact.merit));
    if (fact.amount) pieces << QStringLiteral("%1 %2").arg(amount(fact.amount, true), known(unit));
    return pieces.join(QStringLiteral(" · "));
}

QIcon factIcon(const HomeFact& fact)
{
    if (fact.tier) return gapRosetteIcon(meritTier(*fact.tier), false);
    if (fact.kind == HomeKind::Gold) return gapRosetteIcon(MeritTier::Gold, false);
    return {};
}

class RollingValue final : public QLabel {
public:
    RollingValue(int size, QColor color, std::function<void()> changed)
        : QLabel(unknown), movement(this), tone_(std::move(color))
    {
        setFont(type(size, true));
        setStyleSheet(QStringLiteral("color:%1").arg(tone_.name()));
        setTextFormat(Qt::PlainText);
        movement.onStep = [this, changed = std::move(changed)] { if (movement.moving()) changed(); update(); };
    }
    void roll(const QString& before, int duration)
    {
        if (before == text()) return;
        before_ = before;
        movement.play(duration, QEasingCurve::Linear);
    }
    motion::Motion movement;
private:
    void paintEvent(QPaintEvent* event) override
    {
        if (!movement.moving()) return QLabel::paintEvent(event);
        QPainter p(this);
        p.setFont(font());
        p.setRenderHint(QPainter::TextAntialiasing);
        motion::rollText(p, contentsRect(), before_, text(), movement.at(), tone_);
    }
    QColor tone_;
    QString before_;
};

class GapMeasure final : public QWidget {
public:
    GapMeasure()
    {
        setFont(type(11));
        setFixedHeight(29);
    }

    void setGap(quint64 gap)
    {
        end_ = QStringLiteral("p + %1").arg(count(gap));
        inside_ = QStringLiteral("%1 integers between primes").arg(count(gap - 1));
        setAccessibleName(QStringLiteral("p, %1, %2").arg(inside_, end_));
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const qreal left = 7, right = width() - 7;
        p.setPen(QPen(motion::faded(gold, .70), 1.));
        p.drawLine(QPointF(left, 7), QPointF(right, 7));
        for (int i = 1; i < 20; ++i) {
            const auto x = motion::between(left, right, i / 20.);
            p.drawLine(QPointF(x, 7), QPointF(x, i % 5 == 0 ? 13 : 10));
        }
        p.setBrush(shade);
        for (const qreal x : {left, right}) p.drawEllipse(QPointF(x, 7), 5, 5);
        p.setPen(gold.lighter(124));
        const auto textArea = rect().adjusted(0, 12, 0, 0);
        p.drawText(textArea, Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("p"));
        p.drawText(textArea, Qt::AlignCenter, inside_);
        p.drawText(textArea, Qt::AlignRight | Qt::AlignVCenter, end_);
    }

private:
    QString inside_, end_;
};

class PulseCard final : public QFrame {
public:
    PulseCard(const char* object, std::function<void()> changed) : effect(this)
    {
        setObjectName(object);
        setProperty("homeCard", true);
        effect.onStep = [this, changed = std::move(changed)] {
            if (effect.moving()) changed();
            update(0, 0, width(), 7);
        };
    }
    void pulse(const QColor& color, int duration)
    {
        tone_ = color;
        effect.play(duration, QEasingCurve::Linear);
    }
    motion::Motion effect;
protected:
    void paintEvent(QPaintEvent* event) override
    {
        QFrame::paintEvent(event);
        if (!effect.moving()) return;
        QPainter p(this);
        motion::sweep(p, QRectF(8, 1, width() - 16, 5), tone_, effect.at());
    }
private:
    QColor tone_;
};

class LocalPicture final : public QWidget {
public:
    LocalPicture(bool node, std::function<void()> changed) : movement(this), node_(node)
    {
        setMinimumWidth(node ? 120 : 105);
        setAccessibleName(node ? QStringLiteral("Current connections") : QStringLiteral("Local cycle progress"));
        movement.onStep = [this, changed = std::move(changed)] { if (movement.moving()) changed(); update(); };
    }
    void show(const HomeState& state) { mining_ = state.mining; network_ = state.node; update(); }
    void arrive(HomeKind kind, std::optional<double> before)
    {
        kind_ = kind;
        before_ = before;
        movement.play(kind == HomeKind::Gold ? 1800 : kind == HomeKind::Rosette ? 900 : 700, QEasingCurve::Linear);
    }
    motion::Motion movement;
protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
        if (node_) paintNode(p);
        else paintMining(p);
    }
private:
    void paintNode(QPainter& p)
    {
        const auto middle = QRectF(rect()).center();
        const auto radius = std::max(16., std::min(width() * .40, height() * .47));
        const auto spread = QSizeF(radius, radius * .62);
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(line, 1, Qt::DotLine));
        p.drawEllipse(middle, spread.width(), spread.height());
        p.drawEllipse(middle, spread.width() * .77, spread.height() * .77);
        const auto peers = std::min(network_.peers.value_or(0), quint64(12));
        const auto light = std::min(network_.lightServed.value_or(0), quint64(5));
        const auto u = movement.at();
        motion::drawGlow(p, middle, radius, mint, .22);
        for (quint64 i = 0; i < peers + light; ++i) {
            const auto heads = i < peers ? peers : light;
            const auto index = i < peers ? i : i - peers;
            const auto theta = 2 * std::numbers::pi * double(index) / double(heads) + (i < peers ? -.42 : 1.13);
            const auto extent = i < peers ? 1. : .77;
            const auto end = middle + QPointF(std::cos(theta) * spread.width(), std::sin(theta) * spread.height()) * extent;
            const auto color = i < peers ? blue : mint;
            p.setPen(QPen(motion::faded(color, .57), 1, i < peers ? Qt::DashLine : Qt::SolidLine));
            p.drawLine(middle, end);
            material::bead(p, end, i < peers ? 3.9 : 5., color, QPen(shade));
        }
        for (int i = 2; i >= 0; --i) material::cube(p, middle + QPointF(0, -6. + i * 7), radius * .35, mint);
        if (u < 1) material::ripple(p, middle, radius * .24, radius * .85, mint, u);
    }
    void paintMining(QPainter& p)
    {
        const auto center = QRectF(rect()).center();
        const double side = std::max(12., double(std::min(width(), height()) - 24));
        const QRectF ring(center.x() - side / 2, center.y() - side / 2, side, side);
        const auto progress = mining_.progress && std::isfinite(*mining_.progress) ? std::clamp(*mining_.progress, 0., 1.) : 0.;
        const auto u = movement.at();
        const auto current = u < 1 && kind_ == HomeKind::VerifiedWork && before_
            ? motion::between(std::clamp(*before_, 0., 1.), progress, motion::soft(u)) : progress;
        material::progressRing(p, ring, current, mint);
        p.setPen(white);
        p.setFont(type(side > 90 ? 25 : 20, true));
        p.drawText(ring.adjusted(0, 0, 0, -8), Qt::AlignCenter, percent(mining_.progress));
        p.setPen(dim);
        p.setFont(type(11));
        p.drawText(ring.translated(0, 16), Qt::AlignCenter, QStringLiteral("Cycle"));
        if (mining_.gold == true) {
            const auto at = ring.topRight() + QPointF(-2, 8);
            if (kind_ == HomeKind::Gold && u < 1) motion::rosette(p, MeritTier::Gold, at, 29, motion::part(u, 0, .56));
            else gapRosetteIcon(MeritTier::Gold, false).paint(&p, QRect(int(at.x()) - 13, int(at.y()) - 15, 26, 30));
        }
        if (mining_.rosette) {
            const auto at = ring.topLeft() + QPointF(2, 8);
            if (kind_ == HomeKind::Rosette && u < 1) motion::rosette(p, meritTier(*mining_.rosette), at, 28, motion::part(u, 0, .9));
            else gapRosetteIcon(meritTier(*mining_.rosette), false).paint(&p, QRect(int(at.x()) - 12, int(at.y()) - 14, 25, 28));
        }
        if (kind_ == HomeKind::Audit && u < 1) motion::drawCheck(p, ring.bottomRight() - QPointF(4, 6), 1.9, motion::part(u, 0, .72), mint);
    }
    bool node_;
    HomeMining mining_;
    HomeNode network_;
    HomeKind kind_{};
    std::optional<double> before_;
};

class NewsModel final : public QAbstractListModel {
public:
    void present(HomeFacts facts)
    {
        if (facts_ == facts) return;
        beginResetModel();
        facts_ = std::move(facts);
        endResetModel();
    }
    int rowCount(const QModelIndex& parent = {}) const override { return !parent.isValid() && facts_ ? int(facts_->size()) : 0; }
    QVariant data(const QModelIndex& index, int role) const override
    {
        if (!index.isValid() || index.row() < 0 || index.row() >= rowCount()) return {};
        const auto& fact = (*facts_)[index.row()];
        if (role == Qt::DisplayRole) return title(fact) + QStringLiteral("   ·   ") + fullTime(fact.time);
        if (role == Qt::ToolTipRole) return details(fact);
        if (role == Qt::DecorationRole) return factIcon(fact);
        if (role == Qt::UserRole) return fact.id;
        return {};
    }
private:
    HomeFacts facts_;
};

} // namespace

struct HomeSummary::Display {
    QLabel *mode{}, *work{}, *chain{}, *age{};
    explicit Display(HomeSummary* owner)
    {
        owner->setObjectName("homeSummary");
        owner->setAttribute(Qt::WA_StyledBackground);
        owner->setStyleSheet(QStringLiteral("QWidget#homeSummary { background:#03141a; border-radius:5px; }"));
        auto* layout = new QHBoxLayout(owner);
        layout->setContentsMargins(3, 0, 3, 0);
        layout->setSpacing(10);
        mode = label(unknown, 12, mint, true);
        work = label(unknown, 12, dim);
        chain = label(unknown, 12, white, true, true);
        age = label(unknown, 12, dim);
        layout->addWidget(mode);
        layout->addWidget(work);
        layout->addWidget(chain);
        layout->addWidget(age);
        layout->addStretch();
    }
};

HomeSummary::HomeSummary(QWidget* parent) : QWidget(parent), d_(std::make_unique<Display>(this)) {}
HomeSummary::~HomeSummary() = default;

void HomeSummary::present(const HomeState& state, HomeMode effectiveMode)
{
    const auto mining = effectiveMode == HomeMode::Mining;
    d_->mode->setText(mining ? QStringLiteral("Mining") : QStringLiteral("Full node"));
    QStringList work, chain;
    if (mining) {
        if (state.mining.ticket) work << QStringLiteral("Ticket %1").arg(*state.mining.ticket);
        if (state.mining.progress) work << percent(state.mining.progress);
    } else if (state.node.peers) {
        work << QStringLiteral("%1 peers").arg(count(state.node.peers));
    }
    if (state.node.chain) chain << *state.node.chain;
    if (state.node.height) chain << count(state.node.height);
    d_->work->setText(work.join(QStringLiteral(" · ")));
    d_->work->setVisible(!work.isEmpty());
    d_->chain->setText(chain.join(QStringLiteral(" · ")));
    d_->chain->setVisible(!chain.isEmpty());
    d_->age->setText(state.node.blockAgeSeconds ? explorerDuration(qint64(*state.node.blockAgeSeconds)) : QString{});
    d_->age->setVisible(state.node.blockAgeSeconds.has_value());
}

struct HomeView::Display {
    struct Story {
        QPushButton* button{};
        QLabel *badge{}, *heading{}, *sub{}, *amount{};
        QString id;
    };

    HomeView* owner;
    Actions actions;
    HomeState state;
    HomeMode preference{HomeMode::Auto};
    QString reading;
    std::optional<quint64> serial;
    bool hasReading{}, reduced{}, narrow{};
    quint64 frames{};
    HomeSeries ticketsChart, walletChart;
    HomeFacts earlierNews, earlierPayments;
    NewsModel model;

    QScrollArea* scroll{};
    QWidget* content{};
    QVBoxLayout* outer{};
    QGridLayout *middle{}, *newsGrid{};
    PulseCard *banner{}, *today{}, *mining{}, *wallet{}, *news{}, *footer{};
    QLabel *noticeText{}, *noticeSource{}, *date{}, *todayTitle{}, *readStamp{};
    QPushButton *noticeLink{}, *refresh{}, *allNews{}, *autoMode{}, *openUpdates{};
    LoadingOutline* loading{};
    std::array<QPushButton*, 3> periods{};
    std::array<QPushButton*, 2> modes{};
    std::array<RollingValue*, 5> totals{};
    std::array<QLabel*, 5> captions{};
    std::array<QFrame*, 4> totalRules{};
    QLabel* totalsEmpty{};
    QStackedWidget* computer{};
    LocalPicture *minerPicture{}, *nodePicture{};
    QLabel *device{}, *ticket{}, *stage{}, *eta{}, *best{}, *auditOne{}, *auditTwo{}, *extra{};
    std::array<QLabel*, 4> nodeValues{};
    QLabel *ticketSeriesTitle{}, *difficulty{}, *walletChange{}, *walletUnit{}, *walletEmpty{}, *immature{};
    QWidget* paymentRows{};
    QLabel* paymentsEmpty{};
    RollingValue* balance{};
    NetworkSeriesChart *ticketSeries{}, *balanceSeries{};
    std::array<Story, 3> payments{};
    std::array<Story, 5> headlines{};
    QLabel* newsEmpty{};
    QLabel *featureValue{}, *featureProof{}, *sync{};
    GapMeasure* measure{};
    HomeSummary* summary{};
    QDialog* newsDialog{};
    QLabel* countNews{};
    std::vector<motion::Motion*> effects;

    Display(HomeView* view, Actions callbacks);
    ~Display() { delete loading; }
    void buildNotice();
    void buildToday();
    void buildMining();
    void buildWallet();
    void buildNews();
    void buildFooter();
    HomeMode actualMode() const;
    void updateMode();
    void updateFacts();
    void updateNotice();
    void updateToday();
    void updateComputer();
    void updateWallet();
    void updateNews();
    void updateStamp();
    void place(int width);
    void setMode(HomeMode mode, bool notify);
    void open(HomeDestination destination, const QString& id = {}) const;
    void apply(HomeState value, std::span<const HomeEvent> events);
    void animate(HomeKind kind, const HomeState& previous, const std::array<QString, 5>& previousTotals,
                 const QString& previousBalance);
    void showNews();
    Story makeStory(const char* object, HomeDestination destination, bool payment = false);
    void paintStory(Story& story, const HomeFact* fact, bool payment = false, const QString& heading = {});
    std::function<void()> tick() { return [this] { ++frames; }; }
    void finish() { for (auto* effect : effects) effect->finish(); }
};

HomeView::Display::Display(HomeView* view, Actions callbacks)
    : owner(view), actions(std::move(callbacks))
{
    owner->setObjectName("pgnHome");
    owner->setAccessibleName(QStringLiteral("Home"));
    owner->setMinimumWidth(720);
    owner->setStyleSheet(QStringLiteral(R"(
        QWidget#pgnHome, QWidget#homeContent { background:%1; color:#e8fffb; }
        QLabel { background:transparent; border:0; }
        QFrame[homeCard="true"] { background:#041920; border:1px solid #1b505a; border-radius:11px; }
        QFrame#homeBanner { background:#2a1e11; border-color:#795632; }
        QFrame#homeFooter { background:#03141a; border-color:#193f49; }
        QPushButton { color:#c7f5eb; background:#092932; border:1px solid #337884; border-radius:8px;
                      font:600 13px "Segoe UI"; min-height:28px; padding:0 12px; }
        QPushButton:hover { border-color:#69efc5; background:#10353c; }
        QPushButton:focus { border-color:#ffcd84; }
        QPushButton:disabled { color:#789da0; border-color:#21444d; }
        QPushButton:checked { color:#e8fffb; background:#124742; border-color:#69efc5; }
        QPushButton[homeMode="true"] { font-size:12px; min-height:24px; padding:0 7px; border-radius:6px; }
        QPushButton[homePeriod="true"] { font-size:13px; min-height:26px; border-radius:14px; padding:0 11px; }
        QPushButton#homeSend { background:#69efc5; color:#04161b; border-color:#69efc5; padding:0 21px; }
        QPushButton#homeSend:hover { background:#94ffdb; }
        QPushButton#homeNoticeLink { color:#ffce90; background:#3a2815; border-color:#a47b46; }
        QPushButton[homeStory="true"] { background:transparent; border:0; border-top:1px solid #22515a; border-radius:0; padding:0; }
        QPushButton[homeStory="true"]:hover { background:#0a2830; }
        QPushButton[homeStory="true"]:focus { border:1px solid #ffcd84; }
        QFrame[homeRule="true"] { background:#1b4952; border:0; }
        QScrollArea { border:0; background:%1; }
        QScrollBar:vertical { width:9px; background:#041920; margin:0; }
        QScrollBar::handle:vertical { min-height:24px; background:#256573; border-radius:4px; }
        QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height:0; }
    )").arg(panelColor::Surface));

    auto* layout = column(owner, 0, 0, 0);
    scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    content = new QWidget;
    content->setObjectName("homeContent");
    outer = column(content, 14, 11, 11);
    scroll->setWidget(content);
    layout->addWidget(scroll);
    banner = new PulseCard("homeBanner", tick());
    today = new PulseCard("homeToday", tick());
    mining = new PulseCard("homeMining", tick());
    wallet = new PulseCard("homeWallet", tick());
    news = new PulseCard("homeHeadlines", tick());
    footer = new PulseCard("homeFooter", tick());
    for (auto* card : {banner, today, mining, wallet, news, footer}) effects.push_back(&card->effect);
    buildNotice();
    buildToday();
    buildMining();
    buildWallet();
    buildNews();
    buildFooter();

    outer->addWidget(banner);
    outer->addWidget(today);
    middle = new QGridLayout;
    middle->setContentsMargins(0, 0, 0, 0);
    middle->setSpacing(11);
    outer->addLayout(middle);
    outer->addWidget(news);
    outer->addWidget(footer);
    outer->addStretch();
    place(1370);
    updateFacts();
}

void HomeView::Display::buildNotice()
{
    auto* body = new QHBoxLayout(banner);
    body->setContentsMargins(14, 6, 14, 6);
    body->setSpacing(12);
    body->addWidget(label(QStringLiteral("Announcement"), 13, amber, true), 0, Qt::AlignVCenter);
    auto* rule = new QFrame;
    rule->setProperty("homeRule", true);
    rule->setFixedWidth(1);
    body->addWidget(rule);
    noticeText = label({}, 14, QColor("#fff1d2"), true);
    noticeText->setObjectName("homeNoticeText");
    noticeText->setWordWrap(true);
    noticeText->setMaximumHeight(noticeText->fontMetrics().lineSpacing() * 3 + 2);
    body->addWidget(noticeText, 1);
    noticeLink = button(QStringLiteral("Open link"), "homeNoticeLink");
    body->addWidget(noticeLink);
    noticeSource = label({}, 12, QColor("#ebc995"));
    body->addWidget(noticeSource);
    QObject::connect(noticeLink, &QPushButton::clicked, owner, [this] {
        if (state.notice && state.notice->link) open(HomeDestination::Notice, *state.notice->link);
    });
}

void HomeView::Display::buildToday()
{
    auto* layout = column(today, 17, 12, 8);
    auto* head = row(9);
    todayTitle = label(QStringLiteral("Today"), 17, mint, true);
    todayTitle->setObjectName("homePeriodTitle");
    date = label(unknown, 13, dim);
    head->addWidget(todayTitle);
    head->addWidget(date, 1);
    auto* group = new QButtonGroup(today);
    const std::array periodObjects{"homePeriodToday", "homePeriodYesterday", "homePeriodAllTime"};
    for (int i = 0; i < int(periods.size()); ++i) {
        auto* option = button(periodName(HomePeriod(i)), periodObjects[i]);
        option->setCheckable(true);
        option->setProperty("homePeriod", true);
        group->addButton(option, i);
        periods[i] = option;
        head->addWidget(option);
    }
    QObject::connect(group, &QButtonGroup::idClicked, owner, [this](int id) {
        if (actions.period) actions.period(HomePeriod(id));
        updateToday();
    });
    refresh = button(QStringLiteral("Refresh"), "homeRefresh");
    dressRefreshButton(refresh);
    loading = new LoadingOutline(refresh, [this] { return reading; }, LoadingOutline::Presentation::Steady);
    QObject::connect(refresh, &QPushButton::clicked, owner, [this] { if (actions.refresh) actions.refresh(); });
    head->addWidget(refresh);
    layout->addLayout(head);

    auto* strip = row(0);
    const std::array titles{QStringLiteral("Ranges settled"), QStringLiteral("Largest gap, project"),
        QStringLiteral("Largest gap, you"), QStringLiteral("Coins issued"), QStringLiteral("Miners")};
    const std::array props{"homeRanges", "homeProjectGap", "homeOwnGap", "homeIssued", "homeMiners"};
    const std::array tones{white, gold, mint, white, white};
    for (int i = 0; i < int(totals.size()); ++i) {
        if (i) {
            auto* rule = new QFrame;
            rule->setProperty("homeRule", true);
            rule->setFixedWidth(1);
            totalRules[i - 1] = rule;
            strip->addWidget(rule);
        }
        auto* tile = new QWidget;
        auto* figures = column(tile, 9, 1, 0);
        auto* caption = row(5);
        const auto icon = i == 1 ? gapRosetteIcon(MeritTier::Gold, false)
            : i == 2 ? gapRosetteIcon(MeritTier::Silver, false) : QIcon{};
        decorated(titles[i], icon, 13, dim, caption);
        caption->addStretch();
        figures->addLayout(caption);
        totals[i] = new RollingValue(39, tones[i], tick());
        totals[i]->setObjectName(props[i]);
        totals[i]->setMinimumWidth(0);
        totals[i]->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        effects.push_back(&totals[i]->movement);
        captions[i] = label(unknown, 13, dim);
        figures->addWidget(totals[i]);
        figures->addWidget(captions[i]);
        strip->addWidget(tile, 1);
    }
    totalsEmpty = label(QStringLiteral("Waiting for verified totals for this period"), 13, dim);
    strip->addWidget(totalsEmpty, 1);
    layout->addLayout(strip, 1);
}

void HomeView::Display::buildMining()
{
    auto* layout = column(mining, 15, 11, 6);
    auto* head = row(6);
    head->addWidget(label(QStringLiteral("Mining"), 17, mint, true));
    device = label(unknown, 12, dim);
    device->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    head->addWidget(device, 1);
    auto* group = new QButtonGroup(mining);
    modes[0] = button(QStringLiteral("Mining"), "homeModeMining");
    modes[1] = button(QStringLiteral("Full node"), "homeModeFullNode");
    autoMode = button(QStringLiteral("Auto"), "homeModeAuto");
    for (int i = 0; i < int(modes.size()); ++i) group->addButton(modes[i], i);
    for (auto* option : {modes[0], modes[1], autoMode}) {
        option->setProperty("homeMode", true);
        option->setCheckable(true);
        head->addWidget(option);
    }
    QObject::connect(group, &QButtonGroup::idClicked, owner, [this](int id) {
        setMode(id == 0 ? HomeMode::Mining : HomeMode::FullNode, true);
    });
    QObject::connect(autoMode, &QPushButton::clicked, owner, [this] { setMode(HomeMode::Auto, true); });
    auto* go = button(QStringLiteral("Open Mining"), "homeOpenMining");
    QObject::connect(go, &QPushButton::clicked, owner, [this] { open(HomeDestination::Mining); });
    head->addWidget(go);
    layout->addLayout(head);

    computer = new QStackedWidget;
    auto* nodeSurface = new QWidget;
    auto* nodeLayout = new QHBoxLayout(nodeSurface);
    nodeLayout->setContentsMargins(0, 0, 0, 0);
    nodeLayout->setSpacing(14);
    nodePicture = new LocalPicture(true, tick());
    effects.push_back(&nodePicture->movement);
    nodeLayout->addWidget(nodePicture, 2);
    auto* readings = new QGridLayout;
    readings->setHorizontalSpacing(12);
    readings->setVerticalSpacing(3);
    const std::array titles{QStringLiteral("Blocks verified"), QStringLiteral("Audit proofs checked"),
        QStringLiteral("Light Miner links"), QStringLiteral("Peers now")};
    const std::array objects{"homeBlocksVerified", "homeAuditProofs", "homeLightServed", "homePeers"};
    for (int i = 0; i < int(titles.size()); ++i) {
        auto* item = new QWidget;
        auto* figures = column(item, 1, 0, 1);
        nodeValues[i] = label(unknown, 23, i == 3 ? blue : i == 1 ? white : mint, true);
        nodeValues[i]->setObjectName(objects[i]);
        figures->addWidget(nodeValues[i]);
        figures->addWidget(label(titles[i], 12, dim));
        readings->addWidget(item, i / 2, i % 2, Qt::AlignVCenter);
    }
    extra = label(unknown, 12, dim);
    extra->setObjectName("homeCorpus");
    readings->addWidget(extra, 2, 0, 1, 2);
    readings->setColumnStretch(0, 1);
    readings->setColumnStretch(1, 1);
    nodeLayout->addLayout(readings, 5);
    computer->addWidget(nodeSurface);

    auto* minerSurface = new QWidget;
    auto* minerLayout = new QHBoxLayout(minerSurface);
    minerLayout->setContentsMargins(0, 0, 0, 0);
    minerLayout->setSpacing(13);
    minerPicture = new LocalPicture(false, tick());
    effects.push_back(&minerPicture->movement);
    minerLayout->addWidget(minerPicture, 2);
    auto* work = new QGridLayout;
    work->setHorizontalSpacing(10);
    work->setVerticalSpacing(4);
    ticket = label(unknown, 26, white, true);
    stage = label(unknown, 13, mint, true);
    eta = label(unknown, 13, dim);
    best = label(unknown, 13, mint);
    auditOne = label(unknown, 12, blue);
    auditTwo = label(unknown, 12, blue);
    work->addWidget(ticket, 0, 0);
    work->addWidget(stage, 0, 1, Qt::AlignRight);
    work->addWidget(eta, 1, 0);
    work->addWidget(best, 1, 1, Qt::AlignRight);
    auto* audit = row(9);
    audit->addWidget(label(QStringLiteral("Service audits"), 12, dim));
    audit->addWidget(auditOne);
    audit->addWidget(auditTwo);
    audit->addStretch();
    work->addLayout(audit, 2, 0, 1, 2);
    work->setColumnStretch(0, 1);
    minerLayout->addLayout(work, 5);
    computer->addWidget(minerSurface);
    layout->addWidget(computer, 5);

    auto* rule = new QFrame;
    rule->setProperty("homeRule", true);
    rule->setFixedHeight(1);
    layout->addWidget(rule);
    auto* chartTitle = row(4);
    ticketSeriesTitle = label(QStringLiteral("Tickets settled"), 13, white, true);
    difficulty = label(unknown, 12, dim);
    chartTitle->addWidget(ticketSeriesTitle, 1);
    chartTitle->addWidget(difficulty);
    layout->addLayout(chartTitle);
    ticketSeries = new NetworkSeriesChart;
    ticketSeries->setObjectName("homeSettledChart");
    ticketSeries->setAccessibleName(QStringLiteral("Tickets settled over time"));
    ticketSeries->setAutomaticArrivals(false);
    ticketSeries->setMinimumSize(0, 54);
    ticketSeries->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    layout->addWidget(ticketSeries, 4);
}

HomeView::Display::Story HomeView::Display::makeStory(const char* object, HomeDestination destination, bool payment)
{
    Story result;
    result.button = button({}, object);
    result.button->setProperty("homeStory", true);
    result.button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    auto* line = new QHBoxLayout(result.button);
    line->setContentsMargins(3, 1, 3, 1);
    line->setSpacing(9);
    result.badge = label({}, 15, mint);
    result.badge->setAlignment(Qt::AlignCenter);
    result.badge->setFixedSize(25, payment ? 21 : 28);
    line->addWidget(result.badge);
    result.heading = label(unknown, payment ? 13 : 15, white, !payment);
    result.sub = label(unknown, 12, dim);
    if (payment) {
        line->addWidget(result.heading, 1);
        line->addWidget(result.sub);
        result.amount = label(unknown, 14, mint, true, true);
        result.amount->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        result.amount->setMinimumWidth(75);
        line->addWidget(result.amount);
    } else {
        auto* lines = new QVBoxLayout;
        lines->setSpacing(3);
        result.heading->setWordWrap(true);
        result.sub->setWordWrap(true);
        lines->addWidget(result.heading);
        lines->addWidget(result.sub);
        line->addLayout(lines, 1);
        line->addWidget(label(QStringLiteral("›"), 19, mint));
    }
    QObject::connect(result.button, &QPushButton::clicked, owner, [this, destination, widget = result.button] {
        open(destination, widget->property("homeRecord").toString());
    });
    return result;
}

void HomeView::Display::buildWallet()
{
    auto* layout = column(wallet, 15, 11, 5);
    auto* head = row(10);
    head->addWidget(label(QStringLiteral("Wallet"), 17, mint, true));
    head->addWidget(label(QStringLiteral("Available"), 13, dim), 1);
    auto* go = button(QStringLiteral("Open wallet"), "homeOpenWallet");
    QObject::connect(go, &QPushButton::clicked, owner, [this] { open(HomeDestination::Wallet); });
    head->addWidget(go);
    layout->addLayout(head);

    auto* funds = row(9);
    auto* figures = new QVBoxLayout;
    figures->setSpacing(3);
    figures->addStretch();
    auto* money = row(4);
    balance = new RollingValue(33, white, tick());
    balance->setObjectName("homeBalance");
    effects.push_back(&balance->movement);
    money->addWidget(balance);
    walletUnit = label(unknown, 15, dim, true);
    money->addWidget(walletUnit, 0, Qt::AlignVCenter);
    walletEmpty = label(QStringLiteral("Waiting for wallet balance"), 13, dim);
    money->addWidget(walletEmpty);
    money->addStretch();
    figures->addLayout(money);
    walletChange = label(unknown, 13, mint);
    figures->addWidget(walletChange);
    figures->addStretch();
    funds->addLayout(figures);
    balanceSeries = new NetworkSeriesChart;
    balanceSeries->setObjectName("homeBalanceChart");
    balanceSeries->setAccessibleName(QStringLiteral("Available balance over time"));
    balanceSeries->setAutomaticArrivals(false);
    balanceSeries->setMinimumSize(0, 53);
    balanceSeries->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    funds->addWidget(balanceSeries, 1);
    layout->addLayout(funds, 4);

    auto* paymentHeading = row(8);
    paymentHeading->addWidget(label(QStringLiteral("Latest payments"), 13, dim, true), 1);
    paymentHeading->addWidget(label(QStringLiteral("UTC"), 12, dim));
    layout->addLayout(paymentHeading);
    paymentRows = new QWidget;
    auto* paymentsLayout = column(paymentRows, 0, 0, 0);
    const std::array objects{"homePayment1", "homePayment2", "homePayment3"};
    for (int i = 0; i < int(payments.size()); ++i) {
        payments[i] = makeStory(objects[i], HomeDestination::Payment, true);
        paymentsLayout->addWidget(payments[i].button, 1);
    }
    paymentsEmpty = label(unknown, 13, dim);
    paymentsEmpty->setAlignment(Qt::AlignCenter);
    paymentsLayout->addWidget(paymentsEmpty, 1);
    layout->addWidget(paymentRows, 5);

    auto* controls = row(8);
    auto* send = button(QStringLiteral("Send"), "homeSend");
    auto* receive = button(QStringLiteral("Receive"), "homeReceive");
    controls->addWidget(send);
    controls->addWidget(receive);
    controls->addStretch();
    immature = label(unknown, 12, dim);
    controls->addWidget(immature);
    QObject::connect(send, &QPushButton::clicked, owner, [this] { open(HomeDestination::Send); });
    QObject::connect(receive, &QPushButton::clicked, owner, [this] { open(HomeDestination::Receive); });
    layout->addLayout(controls);
}

void HomeView::Display::buildNews()
{
    auto* layout = column(news, 15, 11, 7);
    auto* head = row(12);
    head->addWidget(label(QStringLiteral("Headlines"), 17, mint, true));
    head->addWidget(label(QStringLiteral("Latest from the chain · UTC"), 13, dim), 1);
    allNews = button(QStringLiteral("All news"), "homeAllNews");
    head->addWidget(allNews);
    QObject::connect(allNews, &QPushButton::clicked, owner, [this] { showNews(); });
    layout->addLayout(head);

    newsGrid = new QGridLayout;
    newsGrid->setHorizontalSpacing(17);
    newsGrid->setVerticalSpacing(1);
    auto& feature = headlines[0];
    feature.button = button({}, "homeFeatured");
    feature.button->setProperty("homeStory", true);
    feature.button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    auto* featureLayout = column(feature.button, 5, 2, 3);
    auto* kicker = row(6);
    feature.badge = label({}, 14, gold);
    feature.badge->setPixmap(gapRosetteIcon(MeritTier::Gold, false).pixmap(19, 20));
    kicker->addWidget(feature.badge);
    feature.heading = label(QStringLiteral("Largest gap today"), 13, dim, true);
    kicker->addWidget(feature.heading, 1);
    feature.sub = label(unknown, 12, dim);
    kicker->addWidget(feature.sub);
    featureLayout->addLayout(kicker);
    featureValue = label(unknown, 27, gold, true);
    featureLayout->addWidget(featureValue);
    measure = new GapMeasure;
    featureLayout->addWidget(measure);
    featureProof = label(unknown, 12, dim);
    featureProof->setWordWrap(true);
    featureLayout->addWidget(featureProof);
    QObject::connect(feature.button, &QPushButton::clicked, owner, [this] {
        open(HomeDestination::Headline, headlines[0].id);
    });
    const std::array objects{"homeHeadlinePayout", "homeHeadlinePersonal", "homeHeadlineRecord", "homeHeadlineFirst"};
    for (int i = 0; i < int(objects.size()); ++i) headlines[i + 1] = makeStory(objects[i], HomeDestination::Headline);
    newsEmpty = label(unknown, 14, dim);
    newsEmpty->setAlignment(Qt::AlignCenter);
    layout->addWidget(newsEmpty, 1);
    layout->addLayout(newsGrid, 1);
}

void HomeView::Display::buildFooter()
{
    auto* layout = new QHBoxLayout(footer);
    layout->setContentsMargins(12, 3, 12, 3);
    layout->setSpacing(8);
    summary = new HomeSummary;
    layout->addWidget(summary, 1);
    sync = label(unknown, 11, mint, true);
    readStamp = label(unknown, 12, dim);
    readStamp->setObjectName("homeReading");
    openUpdates = button(unknown, "homeUpdates");
    openUpdates->setProperty("homeMode", true);
    QObject::connect(openUpdates, &QPushButton::clicked, owner, [this] { open(HomeDestination::Updates); });
    layout->addWidget(sync);
    layout->addWidget(readStamp);
    layout->addWidget(openUpdates);
}

HomeMode HomeView::Display::actualMode() const
{
    if (preference != HomeMode::Auto) return preference;
    return state.mining.active == true ? HomeMode::Mining : HomeMode::FullNode;
}

void HomeView::Display::updateMode()
{
    const auto effective = actualMode();
    const auto work = effective == HomeMode::Mining;
    modes[work ? 0 : 1]->setChecked(true);
    autoMode->setChecked(preference == HomeMode::Auto);
    computer->setCurrentIndex(work ? 1 : 0);
    auto heading = work ? known(state.mining.device) : QStringLiteral("Full node");
    if (work && state.mining.active == false) heading = QStringLiteral("Miner idle");
    device->setText(heading);
    device->setToolTip(heading);
    summary->present(state, effective);
}

void HomeView::Display::setMode(HomeMode mode, bool notify)
{
    const auto changed = preference != mode;
    preference = mode;
    updateMode();
    if (changed && notify && actions.mode) actions.mode(mode);
}

void HomeView::Display::open(HomeDestination destination, const QString& id) const
{
    if (actions.open) actions.open(destination, id);
}

void HomeView::Display::place(int width)
{
    const bool wrap = width < 910;
    const bool shortPanel = width < 1210;
    narrow = wrap;
    outer->setContentsMargins(shortPanel ? 10 : 14, shortPanel ? 9 : 11, shortPanel ? 10 : 14, 11);
    outer->setSpacing(shortPanel ? 9 : 11);
    middle->removeWidget(mining);
    middle->removeWidget(wallet);
    middle->addWidget(mining, 0, 0);
    middle->addWidget(wallet, wrap ? 1 : 0, wrap ? 0 : 1);
    middle->setColumnStretch(0, wrap ? 1 : 135);
    middle->setColumnStretch(1, wrap ? 0 : 100);
    middle->setSpacing(shortPanel ? 9 : 11);
    banner->setMinimumHeight(shortPanel ? 36 : 47);
    today->layout()->setContentsMargins(17, shortPanel ? 7 : 12, 17, shortPanel ? 7 : 12);
    today->layout()->setSpacing(shortPanel ? 5 : 8);
    today->setFixedHeight(shortPanel ? 122 : 165);
    mining->setFixedHeight(wrap ? 285 : shortPanel ? 248 : 345);
    wallet->setFixedHeight(wrap ? 270 : shortPanel ? 248 : 345);
    news->setFixedHeight(wrap ? 270 : shortPanel ? 172 : 224);
    footer->setMinimumHeight(shortPanel ? 33 : 37);
    for (auto* metric : totals) {
        metric->setFont(type(wrap ? 25 : shortPanel ? 27 : 39, true));
        metric->setMinimumHeight(metric->fontMetrics().height());
    }
    for (auto* value : nodeValues) value->setFont(type(shortPanel ? 17 : 23, true));
    balance->setFont(type(shortPanel ? 28 : 33, true));
    featureValue->setFont(type(shortPanel ? 22 : 27, true));
    newsGrid->setHorizontalSpacing(shortPanel ? 12 : 17);
    for (auto& headline : headlines) newsGrid->removeWidget(headline.button);
    newsGrid->addWidget(headlines[0].button, 0, 0, wrap ? 1 : 2, wrap ? 2 : 1);
    for (int i = 0; i < 4; ++i)
        newsGrid->addWidget(headlines[i + 1].button, wrap ? 1 + i % 2 : i % 2, wrap ? i / 2 : 1 + i / 2);
    newsGrid->setColumnStretch(0, wrap ? 1 : 120);
    newsGrid->setColumnStretch(1, wrap ? 1 : 100);
    newsGrid->setColumnStretch(2, wrap ? 0 : 100);
    newsGrid->setRowStretch(0, wrap ? 2 : 1);
    newsGrid->setRowStretch(1, 1);
    newsGrid->setRowStretch(2, wrap ? 1 : 0);
    sync->setVisible(!wrap);
    noticeSource->setVisible(!wrap && state.notice.has_value());
}

void HomeView::Display::updateNotice()
{
    banner->setVisible(state.notice && !state.notice->text.isEmpty());
    if (!state.notice || state.notice->text.isEmpty()) return;
    noticeText->setText(state.notice->text);
    noticeText->setToolTip(state.notice->text);
    const QUrl link(state.notice->link.value_or(QString{}));
    noticeLink->setVisible(link.isValid() && !link.host().isEmpty()
                           && (link.scheme() == QStringLiteral("https") || link.scheme() == QStringLiteral("http")));
    noticeLink->setText(state.notice->linkLabel.value_or(QStringLiteral("Open link")));
    noticeLink->setToolTip(link.toDisplayString());
    noticeSource->setText(QStringLiteral("%1 · %2").arg(known(state.notice->source), fullTime(state.notice->time)));
    noticeSource->setVisible(!narrow);
}

void HomeView::Display::updateToday()
{
    const auto period = state.period.value_or(HomePeriod::Today);
    const auto heading = periodName(period);
    todayTitle->setText(heading);
    periods[int(period)]->setChecked(true);
    auto day = state.readAt.toUTC().date();
    if (period == HomePeriod::Yesterday) day = day.addDays(-1);
    if (state.periodDay.isValid()) day = state.periodDay;
    date->setVisible(day.isValid() && period != HomePeriod::AllTime);
    date->setText(day.isValid() && period != HomePeriod::AllTime
        ? utcDateText(day.startOfDay(QTimeZone::UTC).toSecsSinceEpoch()).left(10) + QStringLiteral(" UTC") : unknown);
    totals[0]->setText(count(state.totals.ranges));
    totals[1]->setText(count(state.totals.bestGap));
    totals[2]->setText(count(state.totals.personalGap));
    totals[3]->setText(amount(state.totals.issued, false, true));
    totals[4]->setText(count(state.totals.miners));
    const std::array available{bool(state.totals.ranges), bool(state.totals.bestGap), bool(state.totals.personalGap),
        bool(state.totals.issued), bool(state.totals.miners)};
    bool hasTotal = false;
    for (size_t i = 0; i < totals.size(); ++i) {
        totals[i]->parentWidget()->setVisible(available[i]);
        if (i) totalRules[i - 1]->setVisible(hasTotal && available[i]);
        hasTotal |= available[i];
    }
    totalsEmpty->setVisible(!hasTotal);
    const auto caption = [](const QString& words, const QString& value) {
        return value == unknown ? unknown : words.arg(value);
    };
    captions[0]->setText(state.totals.personalRanges ? caption(QStringLiteral("%1 by you"), count(state.totals.personalRanges))
        : caption(QStringLiteral("%1 by you"), percent(state.totals.personalShare)));
    captions[1]->setText(caption(QStringLiteral("Merit %1"), quantity(state.totals.bestMerit)));
    captions[2]->setText(caption(QStringLiteral("Merit %1"), quantity(state.totals.personalMerit)));
    captions[3]->setText(caption(QStringLiteral("%1 to you"), amount(state.totals.earned, false, true)));
    captions[4]->setText(state.totals.minersChange
        ? QStringLiteral("%1%2").arg(*state.totals.minersChange > 0 ? QStringLiteral("+") : QString{},
                                    explorerNumber(*state.totals.minersChange)) : unknown);
    for (auto* detail : captions) detail->setVisible(detail->text() != unknown);
    ticketSeriesTitle->setText(state.period
        ? QStringLiteral("Tickets settled · %1 · UTC").arg(heading.toLower())
        : QStringLiteral("Tickets settled · UTC"));
}

namespace {
std::vector<NetworkSeriesChart::CompactPoint> chartPoints(const HomeSeries& source)
{
    std::vector<NetworkSeriesChart::CompactPoint> points;
    if (!source) return points;
    points.reserve(source->size());
    for (const auto& point : *source)
        if (point.time.isValid()) points.push_back({point.time.toMSecsSinceEpoch(), point.value});
    return points;
}
}

void HomeView::Display::updateComputer()
{
    updateMode();
    minerPicture->show(state);
    nodePicture->show(state);
    const std::array readings{state.node.blocksVerified, state.node.proofsChecked, state.node.lightServed, state.node.peers};
    for (int i = 0; i < int(readings.size()); ++i) {
        nodeValues[i]->setText(count(readings[i]));
        nodeValues[i]->parentWidget()->setVisible(readings[i].has_value());
    }
    extra->setText(QStringLiteral("Extra corpus · %1").arg(known(state.node.extraCorpus)));
    extra->setVisible(state.node.extraCorpus.has_value());
    ticket->setText(state.mining.ticket ? QStringLiteral("Ticket %1").arg(*state.mining.ticket) : unknown);
    stage->setText(known(state.mining.stage));
    eta->setText(state.mining.etaSeconds
        ? QStringLiteral("%1 left").arg(explorerDuration(qint64(*state.mining.etaSeconds))) : unknown);
    best->setText(QStringLiteral("Best gap · %1").arg(count(state.mining.bestGap)));
    auditOne->setText(QStringLiteral("Audit 1 · %1").arg(known(state.mining.firstAudit)));
    auditTwo->setText(QStringLiteral("Audit 2 · %1").arg(known(state.mining.secondAudit)));
    difficulty->setText(QStringLiteral("Difficulty · %1").arg(quantity(state.node.difficulty)));
    eta->setVisible(state.mining.etaSeconds.has_value());
    best->setVisible(state.mining.bestGap.has_value());
    auditOne->setVisible(state.mining.firstAudit.has_value());
    auditTwo->setVisible(state.mining.secondAudit.has_value());
    difficulty->setVisible(state.node.difficulty.has_value());
    ticketSeriesTitle->setVisible(bool(state.settledTickets));
    ticketSeries->setVisible(bool(state.settledTickets));
    if (!hasReading || ticketsChart != state.settledTickets) {
        ticketsChart = state.settledTickets;
        ticketSeries->setUtc(true);
        ticketSeries->setCompactSeries(chartPoints(ticketsChart), NetworkSeriesChart::CompactStyle::Bars, mint, true);
    }
}

void HomeView::Display::paintStory(Story& story, const HomeFact* fact, bool payment, const QString& heading)
{
    story.button->setVisible(fact != nullptr);
    if (!fact) return;
    const auto titleText = heading.isEmpty() ? title(*fact) : heading;
    story.id = fact->id;
    story.button->setProperty("homeRecord", story.id);
    story.button->setAccessibleName(titleText);
    const auto icon = factIcon(*fact);
    story.badge->clear();
    if (!icon.isNull()) story.badge->setPixmap(payment ? icon.pixmap(19, 20) : icon.pixmap(23, 25));
    else story.badge->setText(QStringLiteral("◇"));
    if (!payment) {
        const auto description = details(*fact, state.wallet.unit);
        story.heading->setText(titleText);
        story.sub->setText(description);
        story.button->setToolTip(description);
    } else {
        QString caption = fact->tier ? tierName(*fact->tier) : name(fact->kind);
        if (fact->ticket) caption += QStringLiteral(" · Ticket %1").arg(*fact->ticket);
        else if (fact->block) caption += QStringLiteral(" · Block %1").arg(count(fact->block));
        story.heading->setText(caption);
        story.sub->setText(clockTime(fact->time));
        story.amount->setText(amount(fact->amount, true));
        if (fact->amount) story.amount->setToolTip(wallet::formatAtomicPgn(*fact->amount, true));
    }
}

void HomeView::Display::updateWallet()
{
    balance->setText(state.wallet.amountsHidden ? QStringLiteral("••••") : amount(state.wallet.balance));
    balance->setToolTip(state.wallet.balance ? wallet::formatAtomicPgn(*state.wallet.balance, true) : unknown);
    balance->setVisible(state.wallet.amountsHidden || state.wallet.balance.has_value());
    walletUnit->setText(known(state.wallet.unit));
    walletUnit->setVisible(state.wallet.balance.has_value() && state.wallet.unit.has_value());
    walletEmpty->setVisible(!state.wallet.amountsHidden && !state.wallet.balance);
    walletChange->setText(state.wallet.todayChange
        ? QStringLiteral("%1 today").arg(amount(state.wallet.todayChange, true)) : unknown);
    walletChange->setVisible(state.wallet.todayChange.has_value());
    if (state.wallet.address) walletChange->setToolTip(explorerShortHash(*state.wallet.address, 8));
    else walletChange->setToolTip({});
    immature->setText(state.wallet.immature ? QStringLiteral("%1 not spendable yet").arg(amount(state.wallet.immature)) : unknown);
    immature->setVisible(state.wallet.immature.has_value());
    balanceSeries->setVisible(bool(state.wallet.history));
    if (!hasReading || walletChart != state.wallet.history) {
        walletChart = state.wallet.history;
        balanceSeries->setUtc(true);
        balanceSeries->setCompactSeries(chartPoints(walletChart), NetworkSeriesChart::CompactStyle::Line, mint);
    }
    earlierPayments = state.wallet.payments;
    const auto paymentCount = earlierPayments ? earlierPayments->size() : 0;
    paymentsEmpty->setVisible(!paymentCount);
    paymentsEmpty->setText(state.wallet.amountsHidden ? QStringLiteral("Amounts hidden")
        : earlierPayments ? QStringLiteral("No recent payments") : QStringLiteral("Waiting for wallet history"));
    for (std::size_t i = 0; i < payments.size(); ++i)
        paintStory(payments[i], i < paymentCount ? &(*earlierPayments)[i] : nullptr, true);
}

void HomeView::Display::updateNews()
{
    earlierNews = state.chainNews;
    model.present(earlierNews);
    const auto empty = !earlierNews || earlierNews->empty();
    newsEmpty->setText(earlierNews ? QStringLiteral("No new headlines") : QStringLiteral("Waiting for chain headlines"));
    newsEmpty->setVisible(empty);
    allNews->setEnabled(!empty);
    if (countNews) countNews->setText(earlierNews
        ? QStringLiteral("%1 headlines").arg(count(earlierNews->size())) : unknown);

    std::array<const HomeFact*, 5> facts{};
    const auto day = state.readAt.toUTC().date();
    if (!empty) {
        for (const auto& entry : *earlierNews) {
            const auto today = day.isValid() && entry.time.toUTC().date() == day;
            if (today && entry.gap && (!facts[0] || *entry.gap > *facts[0]->gap)) facts[0] = &entry;
            if (!facts[1] && entry.kind == HomeKind::Payment) facts[1] = &entry;
            if (today && entry.personal == true && entry.gap && (!facts[2] || *entry.gap > *facts[2]->gap)) facts[2] = &entry;
            if (!facts[3] && entry.meritRecord == true) facts[3] = &entry;
            if (!facts[4] && entry.firstGold == true) facts[4] = &entry;
        }
        for (auto& fact : facts) {
            if (fact) continue;
            const auto next = std::ranges::find_if(*earlierNews, [&facts](const auto& item) {
                return std::ranges::find(facts, &item) == facts.end();
            });
            if (next != earlierNews->end()) fact = &*next;
        }
    }
    auto& featured = headlines[0];
    featured.button->setVisible(facts[0] != nullptr);
    if (const auto* fact = facts[0]) {
        const auto isLargest = state.chainNewsCoversToday && day.isValid() && fact->time.toUTC().date() == day && fact->gap.has_value();
        featured.id = fact->id;
        featured.heading->setText(isLargest ? QStringLiteral("Largest gap today") : title(*fact));
        featured.sub->setText(clockTime(fact->time));
        featured.button->setAccessibleName(featured.heading->text());
        featureValue->setText(fact->gap ? QStringLiteral("%1 · Merit %2").arg(count(fact->gap), quantity(fact->merit)) : title(*fact));
        measure->setVisible(fact->gap && *fact->gap > 0);
        if (fact->gap && *fact->gap > 0)
            measure->setGap(*fact->gap);
        featureProof->setText(details(*fact, state.wallet.unit));
    }
    for (std::size_t i = 1; i < headlines.size(); ++i) {
        const auto* fact = facts[i];
        const bool personal = state.chainNewsCoversToday && i == 2 && fact && fact->personal == true && fact->gap
            && day.isValid() && fact->time.toUTC().date() == day;
        paintStory(headlines[i], fact, false, personal ? QStringLiteral("Your best today · %1").arg(count(fact->gap)) : QString{});
    }
}

void HomeView::Display::updateStamp()
{
    readStamp->setText(QStringLiteral("Last read · %1").arg(fullTime(state.readAt)));
    readStamp->setToolTip(reading.isEmpty() ? readStamp->text() : reading + QStringLiteral(" · ") + readStamp->text());
}

void HomeView::Display::updateFacts()
{
    updateNotice();
    updateToday();
    updateComputer();
    updateWallet();
    updateNews();
    updateStamp();
    sync->setText(state.node.sync.value_or(QString{}));
    openUpdates->setText(state.node.updates ? QStringLiteral("Updates · %1").arg(*state.node.updates) : QStringLiteral("Updates"));
}

void HomeView::Display::apply(HomeState value, std::span<const HomeEvent> events)
{
    const auto previous = std::exchange(state, std::move(value));
    std::array<QString, 5> priorTotals;
    for (std::size_t i = 0; i < totals.size(); ++i) priorTotals[i] = totals[i]->text();
    const auto priorBalance = balance->text();

    updateNotice();
    updateToday();
    updateComputer();
    updateWallet();
    if (!hasReading || earlierNews != state.chainNews || previous.readAt.toUTC().date() != state.readAt.toUTC().date()
        || previous.chainNewsCoversToday != state.chainNewsCoversToday || previous.wallet.unit != state.wallet.unit) updateNews();
    updateStamp();
    sync->setText(state.node.sync.value_or(QString{}));
    openUpdates->setText(state.node.updates ? QStringLiteral("Updates · %1").arg(*state.node.updates) : QStringLiteral("Updates"));

    // Keep distinct areas independent within the same reading, and consume
    // events even while the user is away so they cannot replay later.
    std::array<bool, 7> fresh{};
    for (const auto& event : events) {
        if (serial && event.serial <= *serial) continue;
        serial = event.serial;
        fresh[std::size_t(event.kind)] = true;
    }
    const bool allowed = std::exchange(hasReading, true) && !reduced && motion::Motion::possible(owner);
    if (allowed)
        for (std::size_t i = 0; i < fresh.size(); ++i)
            if (fresh[i]) animate(HomeKind(i), previous, priorTotals, priorBalance);
}

void HomeView::Display::animate(HomeKind kind, const HomeState& previous,
                                const std::array<QString, 5>& priorTotals, const QString& priorBalance)
{
    switch (kind) {
    case HomeKind::Block:
        footer->pulse(mint, 1500);
        news->pulse(blue, 900);
        break;
    case HomeKind::Gold:
        news->pulse(gold, 1800);
        if (state.mining.gold == true) minerPicture->arrive(kind, previous.mining.progress);
        break;
    case HomeKind::Rosette:
        news->pulse(mint, 1200);
        if (state.mining.rosette) minerPicture->arrive(kind, previous.mining.progress);
        break;
    case HomeKind::Audit:
        mining->pulse(blue, 700);
        (actualMode() == HomeMode::Mining ? minerPicture : nodePicture)->arrive(kind, previous.mining.progress);
        break;
    case HomeKind::Payment:
        wallet->pulse(mint, 620);
        balance->roll(priorBalance, 620);
        break;
    case HomeKind::VerifiedWork:
        mining->pulse(mint, 700);
        (actualMode() == HomeMode::Mining ? minerPicture : nodePicture)->arrive(kind, previous.mining.progress);
        break;
    case HomeKind::Announcement:
        if (state.notice && !state.notice->text.isEmpty()) banner->pulse(amber, 540);
        break;
    }
    if (kind == HomeKind::Block || kind == HomeKind::Payment || kind == HomeKind::VerifiedWork
        || kind == HomeKind::Gold || kind == HomeKind::Rosette)
        for (std::size_t i = 0; i < totals.size(); ++i) totals[i]->roll(priorTotals[i], 380);
}

void HomeView::Display::showNews()
{
    if (!newsDialog) {
        newsDialog = new QDialog(owner);
        newsDialog->setObjectName("homeNewsDialog");
        newsDialog->setWindowTitle(QStringLiteral("All news"));
        newsDialog->setStyleSheet(dataPanelStyle());
        newsDialog->resize(std::min(owner->width() - 34, 800), 590);
        auto* layout = column(newsDialog, 15, 13, 8);
        auto* head = row();
        head->addWidget(label(QStringLiteral("All news"), 19, mint, true), 1);
        countNews = label(unknown, 13, dim);
        head->addWidget(countNews);
        auto* close = button(QStringLiteral("Close"));
        head->addWidget(close);
        layout->addLayout(head);
        auto* list = new QListView;
        list->setObjectName("homeNewsList");
        list->setAccessibleName(QStringLiteral("Chain headlines"));
        list->setFont(type(13));
        list->setUniformItemSizes(true);
        list->setSpacing(4);
        list->setAlternatingRowColors(true);
        list->setStyleSheet(QStringLiteral("QListView { background:#071e26; alternate-background-color:#0a2b35; }"));
        list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
        list->setModel(&model);
        QObject::connect(close, &QPushButton::clicked, newsDialog, &QDialog::accept);
        QObject::connect(list, &QListView::activated, owner, [this](const QModelIndex& item) {
            open(HomeDestination::Headline, item.data(Qt::UserRole).toString());
        });
        layout->addWidget(list, 1);
        list->setFocus();
    }
    countNews->setText(state.chainNews ? QStringLiteral("%1 headlines").arg(count(state.chainNews->size())) : unknown);
    newsDialog->open();
}

HomeView::HomeView(Actions actions, QWidget* parent)
    : QWidget(parent)
{
    d_ = std::make_unique<Display>(this, std::move(actions));
}

HomeView::~HomeView() = default;
void HomeView::present(HomeState state, std::span<const HomeEvent> events) { d_->apply(std::move(state), events); }
void HomeView::setRefreshing(const QString& step)
{
    d_->reading = step;
    d_->loading->observe();
    d_->updateStamp();
}
void HomeView::setMode(HomeMode preference) { d_->setMode(preference, false); }
HomeMode HomeView::mode() const { return d_->preference; }
HomeMode HomeView::effectiveMode() const { return d_->actualMode(); }
void HomeView::showAllNews() { d_->showNews(); }
int HomeView::newsRows() const { return d_->model.rowCount(); }
void HomeView::setReducedMotion(bool value)
{
    d_->reduced = value;
    if (value) d_->finish();
}
int HomeView::activeAnimations() const
{
    return int(std::ranges::count_if(d_->effects, [](const auto* effect) { return effect->moving(); }));
}
quint64 HomeView::animationFrames() const { return d_->frames; }
void HomeView::holdAnimations(int milliseconds) { for (auto* effect : d_->effects) effect->hold(milliseconds); }
void HomeView::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    if (d_) d_->place(event->size().width());
}
void HomeView::changeEvent(QEvent* event)
{
    QWidget::changeEvent(event);
    if (d_ && event->type() == QEvent::WindowStateChange && isMinimized()) d_->finish();
}
void HomeView::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    if (onVisibility) onVisibility();
}
void HomeView::hideEvent(QHideEvent* event)
{
    QWidget::hideEvent(event);
    if (d_) d_->finish();
    if (onVisibility) onVisibility();
}

} // namespace pgn::ui
