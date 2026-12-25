#include "ui/home_view.h"
#include "wallet/currency_units.h"
#include "motion_bench.h"

#include <QAbstractButton>
#include <QLabel>
#include <QListView>
#include <QLibrary>
#include <QTextStream>
#include <QTimeZone>
#include <algorithm>
#include <array>
#include <memory>

#if defined(Q_OS_WIN)
#include <QtCore/qt_windows.h>
#include <psapi.h>
#elif defined(Q_OS_LINUX)
#include <QFile>
#include <unistd.h>
#endif

namespace {

using namespace pgn::ui;
using bench::check;

constexpr qint64 Coin = pgn::wallet::AtomicUnitsPerCoin;
const QString unknown = QStringLiteral("—");

QDateTime observation()
{
    return QDateTime::fromString(QStringLiteral("2026-12-25T22:12:00Z"), Qt::ISODate);
}

HomeFact fact(HomeKind kind, QString id, int minutesBefore)
{
    HomeFact result;
    result.kind = kind;
    result.id = std::move(id);
    result.time = observation().addSecs(-60 * minutesBefore);
    return result;
}

HomeState example()
{
    HomeState state;
    state.readAt = observation();
    state.period = HomePeriod::Today;
    HomeNotice notice;
    notice.text = QStringLiteral("The search is back at 1.48 × 10²⁰. Update to keep mining.");
    notice.source = QStringLiteral("PGN team");
    notice.time = observation().addSecs(-660);
    state.notice = notice;

    state.totals.ranges = 286;
    state.totals.personalRanges = 121;
    state.totals.personalShare = 121. / 286.;
    state.totals.bestGap = 1392;
    state.totals.bestMerit = 29.97;
    state.totals.personalGap = 1260;
    state.totals.personalMerit = 27.13;
    state.totals.issued = 35640 * Coin;
    state.totals.earned = 702 * Coin;
    state.totals.miners = 6;
    state.totals.minersChange = 1;

    state.mining.active = true;
    state.mining.device = QStringLiteral("RTX 3090");
    state.mining.ticket = QStringLiteral("5253");
    state.mining.stage = QStringLiteral("Searching");
    state.mining.firstAudit = QStringLiteral("Sent");
    state.mining.secondAudit = QStringLiteral("Sent");
    state.mining.progress = .68;
    state.mining.bestGap = 1176;
    state.mining.etaSeconds = 100;
    state.mining.gold = false;

    state.node.blocksVerified = 18;
    state.node.proofsChecked = 72;
    state.node.lightServed = 3;
    state.node.peers = 8;
    state.node.extraCorpus = QStringLiteral("Not available");
    state.node.chain = QStringLiteral("Gold testnet");
    state.node.height = 1141;
    state.node.blockTime = state.readAt.addSecs(-540);
    state.node.blockAgeSeconds = 540;
    state.node.sync = QStringLiteral("Up to date");
    state.node.updates = QStringLiteral("Partially verified");
    state.node.load = QStringLiteral("Calm");
    state.node.difficulty = 27.5;

    state.wallet.balance = 11482 * Coin + 60 * Coin / 100;
    state.wallet.todayChange = 650 * Coin;
    state.wallet.immature = 1026 * Coin;
    state.wallet.address = QStringLiteral("tpgn1qtestfixtureexampleaddressnotvalid77k6ty");
    state.wallet.unit = QStringLiteral("tPGN");
    auto silver = fact(HomeKind::Rosette, QStringLiteral("ticket-5187"), 10);
    silver.block = 1141;
    silver.ticket = QStringLiteral("5187");
    silver.tier = HomeTier::Silver;
    silver.actor = QStringLiteral("Wizz");
    silver.gap = 1260;
    silver.merit = 27.13;
    silver.personal = true;
    silver.amount = 16 * Coin;
    auto gold = fact(HomeKind::Gold, QStringLiteral("block-1140"), 114);
    gold.block = 1140;
    gold.ticket = QStringLiteral("5204");
    gold.tier = HomeTier::Gold;
    gold.actor = QStringLiteral("gapfan");
    gold.gap = 1392;
    gold.merit = 29.97;
    gold.amount = 171 * Coin;
    auto audit = fact(HomeKind::Audit, QStringLiteral("ticket-5175"), 151);
    audit.ticket = QStringLiteral("5175");
    audit.amount = 80 * Coin / 100;
    auto record = fact(HomeKind::Gold, QStringLiteral("block-1065"), 1340);
    record.block = 1065;
    record.ticket = QStringLiteral("4921");
    record.actor = QStringLiteral("Robert");
    record.tier = HomeTier::Gold;
    record.gap = 1458;
    record.merit = 31.38;
    record.meritRecord = true;
    auto first = fact(HomeKind::Gold, QStringLiteral("block-1132"), 216);
    first.block = 1132;
    first.ticket = QStringLiteral("5141");
    first.tier = HomeTier::Gold;
    first.actor = QStringLiteral("Nova");
    first.gap = 1232;
    first.merit = 28.36;
    first.firstGold = true;
    state.wallet.payments = std::make_shared<const std::vector<HomeFact>>(std::vector{silver, gold, audit});
    auto payout = silver;
    payout.kind = HomeKind::Payment;
    payout.id = QStringLiteral("payment-5187");
    payout.gap.reset();
    payout.merit.reset();
    state.chainNews = std::make_shared<const std::vector<HomeFact>>(std::vector{payout, silver, gold, audit, first, record});
    state.chainNewsCoversToday = true;

    constexpr std::array hourly{9, 11, 10, 12, 14, 13, 9, 8, 12, 15, 16, 13, 11, 12, 17, 14, 12, 10, 13, 15, 11, 9, 8};
    constexpr std::array history{10780.6, 10832.6, 10802.6, 10890.6, 10890.6, 10810.6, 10810.6, 10890.6,
        10930.6, 10930.6, 10974.6, 10974.6, 11022.6, 11042.6, 11042.6, 11130.6, 11170.6,
        11170.6, 11240.6, 11294.6, 11294.8, 11295.6, 11466.6, 11466.6, 11482.6};
    auto tickets = std::make_shared<std::vector<HomePoint>>();
    auto balance = std::make_shared<std::vector<HomePoint>>();
    const auto midnight = QDateTime(state.readAt.date(), QTime(0, 0), state.readAt.timeZone());
    for (std::size_t i = 0; i < hourly.size(); ++i)
        tickets->push_back({midnight.addSecs(qint64(i) * 3600), double(hourly[i])});
    tickets->push_back({midnight.addSecs(23 * 3600), std::nullopt});
    for (std::size_t i = 0; i < history.size(); ++i)
        balance->push_back({state.readAt.addSecs((qint64(i) - qint64(history.size()) + 1) * 3600), history[i]});
    state.settledTickets = std::move(tickets);
    state.wallet.history = std::move(balance);
    return state;
}

std::optional<quint64> residentBytes()
{
#if defined(Q_OS_WIN)
    using QueryMemory = BOOL(WINAPI*)(HANDLE, PPROCESS_MEMORY_COUNTERS, DWORD);
    const auto query = reinterpret_cast<QueryMemory>(QLibrary::resolve(QStringLiteral("kernel32"), "K32GetProcessMemoryInfo"));
    PROCESS_MEMORY_COUNTERS counters{};
    counters.cb = sizeof(counters);
    if (query && query(GetCurrentProcess(), &counters, counters.cb))
        return quint64(counters.WorkingSetSize);
#elif defined(Q_OS_LINUX)
    QFile file(QStringLiteral("/proc/self/statm"));
    if (file.open(QIODevice::ReadOnly)) {
        const auto fields = file.readLine().simplified().split(' ');
        bool ok = false;
        const auto resident = fields.value(1).toULongLong(&ok);
        const auto pageSize = sysconf(_SC_PAGESIZE);
        if (ok && pageSize > 0) return resident * quint64(pageSize);
    }
#endif
    return {};
}

QString mib(std::optional<quint64> bytes)
{
    return bytes ? QString::number(*bytes / 1048576., 'f', 2) : unknown;
}

double median(std::vector<qint64> values)
{
    std::sort(values.begin(), values.end());
    const auto upper = values.size() / 2;
    return (values[upper] + values[(values.size() - 1) / 2]) / 2e6;
}

bool activate(HomeView& view, const QString& name)
{
    auto* button = view.findChild<QAbstractButton*>(name);
    check(button && button->isVisible() && button->isEnabled(), QStringLiteral("usable %1").arg(name));
    if (!button || !button->isVisible() || !button->isEnabled()) return false;
    button->click();
    QApplication::processEvents();
    return true;
}

QString text(const HomeView& view, const QString& name)
{
    const auto* label = view.findChild<QWidget*>(name);
    check(label != nullptr, QStringLiteral("missing %1").arg(name));
    if (!label) return {};
    const auto value = label->property("text").toString();
    return value.isEmpty() ? label->accessibleName() : value;
}

bool showsLabel(const QWidget& widget, const QString& text)
{
    const auto labels = widget.findChildren<QLabel*>();
    return std::ranges::any_of(labels, [&](const auto* label) {
        return label->isVisible() && label->text().contains(text);
    });
}

void savePicture(const QDir& output, QWidget& widget, const QString& name)
{
    QApplication::processEvents();
    const auto pixmap = widget.grab();
    check(!pixmap.isNull() && pixmap.save(output.filePath(name + QStringLiteral(".png"))),
          QStringLiteral("write snapshot %1").arg(name));
}

void stopMotion(HomeView& view)
{
    view.setReducedMotion(true);
    view.setReducedMotion(false);
    QApplication::processEvents();
    check(view.activeAnimations() == 0, QStringLiteral("all active motions end immediately"));
}

} // namespace

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    app.setStyle(new bench::Quiet);
    QTextStream log(stdout);
    if (app.arguments().size() != 2 || !QDir().mkpath(app.arguments().at(1))) {
        log << "Usage: pgn-home-view-test <PNG output directory>\n";
        return 2;
    }
    const QDir output(app.arguments().at(1));
    int refreshes = 0;
    std::optional<HomePeriod> pickedPeriod;
    std::optional<HomeMode> pickedMode;
    std::optional<std::pair<HomeDestination, QString>> lastOpen;
    HomeView::Actions actions;
    actions.refresh = [&] { ++refreshes; };
    actions.period = [&](HomePeriod value) { pickedPeriod = value; };
    actions.mode = [&](HomeMode value) { pickedMode = value; };
    actions.open = [&](HomeDestination target, const QString& id) { lastOpen = std::pair{target, id}; };

    const auto initial = example();
    const auto appResident = residentBytes();
    QElapsedTimer clock;
    clock.start();
    HomeView view(actions);
    view.resize(1370, 915);
    const std::array firstArrival{HomeEvent{0, HomeKind::Block}};
    view.present(initial, firstArrival);
    view.show();
    QApplication::processEvents();
    const bool firstPaint = !view.grab().isNull();
    const auto openNs = clock.nsecsElapsed();
    const auto homeResident = residentBytes();
    check(firstPaint && text(view, QStringLiteral("homeRanges")).contains(QStringLiteral("286")),
          QStringLiteral("the initial paint contains the known range count"));
    check(view.mode() == HomeMode::Auto && view.effectiveMode() == HomeMode::Mining && view.activeAnimations() == 0,
          QStringLiteral("the initial reading chooses Mining without animating"));
    view.present(initial, firstArrival);
    check(view.activeAnimations() == 0, QStringLiteral("the first serial does not replay after initial presentation"));

    auto stopped = initial;
    stopped.mining.active = false;
    view.present(stopped);
    check(view.effectiveMode() == HomeMode::FullNode, QStringLiteral("Auto follows a stopped miner"));
    for (const auto& [width, height] : std::array{std::pair{1370, 915}, std::pair{1100, 680}, std::pair{800, 1150}}) {
        view.resize(width, height);
        QApplication::processEvents();
        check(view.width() == width, QStringLiteral("the page fits at %1 px").arg(width));
        view.present(stopped);
        savePicture(output, view, QStringLiteral("home-%1-full-node").arg(width));
        view.present(initial);
        savePicture(output, view, QStringLiteral("home-%1-mining").arg(width));
    }
    view.resize(1370, 915);
    activate(view, QStringLiteral("homeModeFullNode"));
    check(pickedMode == HomeMode::FullNode && view.mode() == HomeMode::FullNode,
          QStringLiteral("manual Full node emits the preference"));
    view.present(stopped);
    view.present(initial);
    check(view.effectiveMode() == HomeMode::FullNode, QStringLiteral("manual Full node survives a restart"));
    activate(view, QStringLiteral("homeModeAuto"));
    check(pickedMode == HomeMode::Auto && view.effectiveMode() == HomeMode::Mining,
          QStringLiteral("Auto immediately follows the current observation"));
    activate(view, QStringLiteral("homeModeMining"));
    view.present(stopped);
    check(view.mode() == HomeMode::Mining && view.effectiveMode() == HomeMode::Mining,
          QStringLiteral("manual Mining survives a stop"));
    activate(view, QStringLiteral("homeModeAuto"));
    check(view.effectiveMode() == HomeMode::FullNode, QStringLiteral("Auto restores Full node when stopped"));
    view.present(initial);

    activate(view, QStringLiteral("homePeriodYesterday"));
    check(pickedPeriod == HomePeriod::Yesterday
              && text(view, QStringLiteral("homeRanges")).contains(QStringLiteral("286")),
          QStringLiteral("the period control requests data and keeps the previous reading until it arrives"));
    auto yesterday = initial;
    yesterday.period = HomePeriod::Yesterday;
    yesterday.totals.ranges = 271;
    auto priorTickets = std::make_shared<std::vector<HomePoint>>(*initial.settledTickets);
    for (auto& point : *priorTickets) point.time = point.time.addDays(-1);
    yesterday.settledTickets = std::move(priorTickets);
    view.present(yesterday);
    check(text(view, QStringLiteral("homeRanges")).contains(QStringLiteral("271")),
          QStringLiteral("the period uses the caller's reading"));
    savePicture(output, view, QStringLiteral("home-yesterday"));
    activate(view, QStringLiteral("homePeriodAllTime"));
    check(pickedPeriod == HomePeriod::AllTime, QStringLiteral("All time requests its corresponding period"));
    auto allTime = initial;
    allTime.period = HomePeriod::AllTime;
    allTime.totals.ranges = 5236;
    view.present(allTime);
    savePicture(output, view, QStringLiteral("home-all-time"));
    activate(view, QStringLiteral("homePeriodToday"));
    check(pickedPeriod == HomePeriod::Today, QStringLiteral("Today requests its corresponding period"));
    view.present(initial);

    const auto knownReading = text(view, QStringLiteral("homeReading"));
    check(knownReading.contains(QStringLiteral("2026-12-25 22:12 UTC")),
          QStringLiteral("the initial reading exposes the caller's date and time"));
    activate(view, QStringLiteral("homeRefresh"));
    check(refreshes == 1, QStringLiteral("Refresh requests a real reread from the caller"));
    view.setRefreshing(QStringLiteral("Reading chain…"));
    check(text(view, QStringLiteral("homeRanges")).contains(QStringLiteral("286"))
              && text(view, QStringLiteral("homeReading")) == knownReading,
          QStringLiteral("refresh keeps the previous range count and its date"));
    savePicture(output, view, QStringLiteral("home-refresh"));
    view.setRefreshing({});
    bench::pass(460);

    HomeState empty;
    view.present(empty);
    check(text(view, QStringLiteral("homeRanges")).contains(unknown)
              && view.effectiveMode() == HomeMode::FullNode && view.newsRows() == 0,
          QStringLiteral("unknown data is an em dash and produces no chain headlines"));
    savePicture(output, view, QStringLiteral("home-unknown"));
    empty.totals.ranges = 0;
    view.present(empty);
    check(text(view, QStringLiteral("homeRanges")).contains(u'0'), QStringLiteral("a known zero remains zero"));
    view.present(initial);

    HomeSummary summary;
    summary.resize(352, 116);
    summary.present(stopped, HomeMode::FullNode);
    summary.show();
    check(showsLabel(summary, QStringLiteral("Full node")) && showsLabel(summary, QStringLiteral("8 peers"))
              && showsLabel(summary, QStringLiteral("Gold testnet")),
          QStringLiteral("standalone Full node summary exposes mode, peers and chain"));
    savePicture(output, summary, QStringLiteral("home-summary-full-node"));
    summary.present(initial, HomeMode::Mining);
    check(showsLabel(summary, QStringLiteral("Mining")) && showsLabel(summary, QStringLiteral("Ticket 5253"))
              && showsLabel(summary, QStringLiteral("68%")),
          QStringLiteral("standalone Mining summary exposes ticket and progress"));
    savePicture(output, summary, QStringLiteral("home-summary-mining"));
    summary.hide();

    auto longNotice = initial;
    longNotice.notice->text = QStringLiteral("A new chain reading is available.\nThe verification report contains the affected ranges.\nSee the announcement for all details.");
    longNotice.notice->link = QStringLiteral("https://example.test/announcement");
    longNotice.notice->linkLabel = QStringLiteral("Read announcement");
    view.present(longNotice);
    check(text(view, QStringLiteral("homeNoticeText")) == longNotice.notice->text,
          QStringLiteral("the notice keeps all three caller-supplied lines"));
    if (activate(view, QStringLiteral("homeNoticeLink"))) {
        check(lastOpen == std::optional(std::pair{HomeDestination::Notice, *longNotice.notice->link}),
              QStringLiteral("the notice opens the supplied link directly"));
    }
    savePicture(output, view, QStringLiteral("home-three-line-linked-notice"));
    view.resize(800, 1150);
    savePicture(output, view, QStringLiteral("home-800-three-line-notice"));
    view.resize(1370, 915);
    longNotice.notice.reset();
    view.present(longNotice);
    auto* banner = view.findChild<QWidget*>(QStringLiteral("homeBanner"));
    check(banner && !banner->isVisible(), QStringLiteral("the banner is absent without a caller announcement"));
    savePicture(output, view, QStringLiteral("home-no-notice"));

    HomeState partial;
    partial.readAt = observation();
    partial.node.chain = QStringLiteral("Gold testnet");
    partial.node.height = 874;
    partial.node.peers = 8;
    partial.node.lightServed = 9;
    partial.totals.miners = 5;
    view.present(partial);
    auto* unmeasured = view.findChild<QWidget*>(QStringLiteral("homeBlocksVerified"));
    auto* currentPeers = view.findChild<QWidget*>(QStringLiteral("homePeers"));
    check(unmeasured && !unmeasured->isVisible() && currentPeers && currentPeers->isVisible(),
          QStringLiteral("a partial snapshot hides the unavailable node count"));
    savePicture(output, view, QStringLiteral("home-partial-1370"));
    view.resize(1100, 680);
    savePicture(output, view, QStringLiteral("home-partial-1100"));
    view.resize(1370, 915);

    auto changing = initial;
    std::vector<qint64> updateTimes;
    for (int i = 0; i < 20; ++i) {
        changing.totals.ranges = quint64(286 + i);
        changing.readAt = observation().addSecs(i);
        auto tickets = std::make_shared<std::vector<HomePoint>>(*initial.settledTickets);
        (*tickets)[22].value = double(8 + i);
        changing.settledTickets = std::move(tickets);
        clock.restart();
        view.present(changing);
        QApplication::processEvents();
        const auto frame = view.grab();
        updateTimes.push_back(clock.nsecsElapsed());
        check(!frame.isNull(), QStringLiteral("an updated page can be captured"));
    }
    check(view.activeAnimations() == 0, QStringLiteral("changed snapshot without serial events does not animate"));
    changing = initial;
    view.present(changing);

    const bool systemCalm = pgn::ui::calmMotion();
    std::vector<qint64> frameTimes;
    quint64 serial = 0;
    auto event = [&](HomeKind kind, const QString& name) {
        const std::array received{HomeEvent{++serial, kind}};
        const auto before = view.animationFrames();
        view.present(changing, received);
        if (!systemCalm) {
            check(view.activeAnimations() > 0, QStringLiteral("the serial animates %1").arg(name));
            for (const int time : {70, 120, 170}) {
                view.holdAnimations(time);
                clock.restart();
                const auto frame = view.grab();
                frameTimes.push_back(clock.nsecsElapsed());
                check(!frame.isNull(), QStringLiteral("capture active frame for %1").arg(name));
                if (time == 120)
                    check(frame.save(output.filePath(QStringLiteral("motion-%1.png").arg(name))),
                          QStringLiteral("write animation snapshot %1").arg(name));
            }
            check(view.animationFrames() > before, QStringLiteral("an active motion repaints for %1").arg(name));
        } else {
            check(view.activeAnimations() == 0 && view.animationFrames() == before,
                  QStringLiteral("platform reduced-motion suppresses %1").arg(name));
        }
        stopMotion(view);
        savePicture(output, view, QStringLiteral("settled-%1").arg(name));
        const auto after = view.animationFrames();
        view.present(changing, received);
        QApplication::processEvents();
        check(view.activeAnimations() == 0 && view.animationFrames() == after,
              QStringLiteral("duplicate serial is ignored for %1").arg(name));
    };

    changing.node.height = 1142;
    changing.node.blockAgeSeconds = 0;
    changing.totals.ranges = 287;
    auto block = fact(HomeKind::Block, QStringLiteral("block-1142"), 0);
    block.block = 1142;
    auto news = std::make_shared<std::vector<HomeFact>>(*changing.chainNews);
    news->insert(news->begin(), block);
    changing.chainNews = news;
    event(HomeKind::Block, QStringLiteral("block"));
    changing.mining.gold = true;
    changing.mining.bestGap = 1536;
    event(HomeKind::Gold, QStringLiteral("gold"));
    changing.mining.rosette = HomeTier::Silver;
    event(HomeKind::Rosette, QStringLiteral("rosette"));
    changing.mining.firstAudit = QStringLiteral("Passed");
    event(HomeKind::Audit, QStringLiteral("audit"));
    changing.wallet.balance = *changing.wallet.balance + 24 * Coin;
    auto balances = std::make_shared<std::vector<HomePoint>>(*changing.wallet.history);
    balances->back().value = double(*changing.wallet.balance) / double(Coin);
    changing.wallet.history = std::move(balances);
    auto credit = fact(HomeKind::Payment, QStringLiteral("received-1142"), 0);
    credit.amount = 24 * Coin;
    auto payments = std::make_shared<std::vector<HomeFact>>(*changing.wallet.payments);
    payments->insert(payments->begin(), credit);
    changing.wallet.payments = payments;
    event(HomeKind::Payment, QStringLiteral("payment"));
    changing.mining.progress = 1.;
    changing.mining.stage = QStringLiteral("Verified");
    changing.mining.etaSeconds = 0;
    event(HomeKind::VerifiedWork, QStringLiteral("verified-work"));
    changing.notice = initial.notice;
    changing.notice->text = QStringLiteral("Block 1,142 has been verified. Mining remains available.");
    event(HomeKind::Announcement, QStringLiteral("announcement"));

    view.setReducedMotion(true);
    const auto beforeReduced = view.animationFrames();
    std::array observed{HomeEvent{++serial, HomeKind::Block}};
    changing.node.height = 1143;
    view.present(changing, observed);
    savePicture(output, view, QStringLiteral("home-reduced-motion"));
    check(view.animationFrames() == beforeReduced && view.activeAnimations() == 0,
          QStringLiteral("reduced motion presents the final state with zero animation frames"));
    view.setReducedMotion(false);
    view.hide();
    QApplication::processEvents();
    const auto beforeHide = view.animationFrames();
    observed.front().serial = ++serial;
    changing.node.height = 1144;
    view.present(changing, observed);
    QApplication::processEvents();
    view.show();
    savePicture(output, view, QStringLiteral("home-reopened"));
    check(view.animationFrames() == beforeHide && view.activeAnimations() == 0,
          QStringLiteral("hidden observation is shown without replay on re-opening"));

    auto manyFacts = std::make_shared<std::vector<HomeFact>>();
    manyFacts->reserve(10000);
    for (int i = 0; i < 10000; ++i) {
        auto item = fact(HomeKind::Block, QStringLiteral("news-%1").arg(i), i);
        item.block = quint64(10000 - i);
        manyFacts->push_back(std::move(item));
    }
    changing.chainNews = manyFacts;
    clock.restart();
    view.present(changing);
    activate(view, QStringLiteral("homeAllNews"));
    QApplication::processEvents();
    const auto newsNs = clock.nsecsElapsed();
    auto* list = view.findChild<QListView*>(QStringLiteral("homeNewsList"));
    if (!list) {
        for (auto* widget : QApplication::topLevelWidgets()) {
            list = widget->findChild<QListView*>(QStringLiteral("homeNewsList"));
            if (list) break;
        }
    }
    check(view.newsRows() == 10000 && list && list->isVisible() && list->model() && list->model()->rowCount() == 10000,
          QStringLiteral("All news opens with a 10,000-row model"));
    std::optional<quint64> newsResident;
    if (list && list->model() && list->model()->rowCount() == 10000) {
        const auto last = list->model()->index(9999, 0);
        check(!last.data(Qt::DisplayRole).toString().isEmpty(), QStringLiteral("chain fact 10,000 has a generated title"));
        savePicture(output, *list->window(), QStringLiteral("home-all-news-10000"));
        list->setCurrentIndex(last);
        list->scrollTo(last, QAbstractItemView::PositionAtBottom);
        savePicture(output, *list->window(), QStringLiteral("home-all-news-last-row"));
        check(list->currentIndex() == last && list->viewport()->rect().intersects(list->visualRect(last)),
              QStringLiteral("the last chain fact can be reached and is visible"));
        newsResident = residentBytes();
        list->window()->close();
    }

    log << "Home opening " << openNs / 1e6 << " ms; update + grab median " << median(updateTimes)
        << " ms (" << updateTimes.size() << " updates); animated grab median ";
    if (frameTimes.empty()) log << "— (system reduced motion)";
    else log << median(frameTimes) << " ms (" << frameTimes.size() << " samples)";
    log << "; publish/open All news " << newsNs / 1e6 << " ms.\n";
    log << "Working set (MiB): Qt baseline " << mib(appResident) << ", Home " << mib(homeResident)
        << ", All news " << mib(newsResident) << ".\n";
    log << (bench::failed ? "FAIL" : "PASS") << " home view\n";
    return bench::failed ? 1 : 0;
}
