// Tab 02 (Alex, 24 Dec 2026): a ticket changes stage (21A), its rosettes are paid (22A), a new ticket comes (23A), tickets
// are confirmed (24A). Invented pages only: no node, no network. Usage: pgn-network-work-motion-test [folder for the pictures]
#include "motion_bench.h"
#include "ui/panel_style.h"
#include "gallery/chain_work_fixture.h"
#include <QSettings>
#include <QTemporaryDir>
#include <boost/multiprecision/cpp_int.hpp>
#include <QLineEdit>
#include <QMap>
#include <QPushButton>
#include <QScrollBar>
#include <QTableWidget>
#include <QTimer>
#include <memory>

using namespace bench;
using namespace pgn::ui;
using namespace gallery::work_fixture;
namespace {
struct Tab {
    Node& node;
    NetworkWorkView view;
    QTableWidget* table;
    TicketTableMotion* moves;
    explicit Tab(Node& from) : node(from), view(pageReader(&node), noDetail)
    {
        bindRewards(view, &node);
        view.resize(1366, 820);
        view.show();
        pass(60);
        table = view.findChild<QTableWidget*>("pgn-network-ticket-table");
        moves = static_cast<TicketTableMotion*>(table->findChild<QWidget*>("pgn-ticket-motion"));
        view.rewardsRead();
        pass(60);
    }
    void read()
    {
        refreshWorkPage(view);
        QApplication::processEvents();
    }
    QImage rows() { return table->grab().toImage(); }
    bool still() const { return !moves->moving() && !moves->opening()->moving() && moves->news().isEmpty(); }
};
// What Core counts between two places: the confirmed tickets of the window, holes included.
QJsonObject windowCount(const Node& node, const QString& start, const QString& end, int tickets)
{
    using Int = boost::multiprecision::cpp_int;
    const Int from(start.toStdString()), width("100000000000000");
    const auto text = [](const Int& value) { return QString::fromStdString(value.str()); };
    const auto amount = [&](int n) { return QJsonObject{{"tickets", n}, {"positions", text(width * n)}}; };
    QJsonObject stages;
    for (const auto* name : pgn::wallet::AtlasStates) stages.insert(name, amount(QString(name) == "audits_passed" ? tickets : 0));
    QJsonArray details;
    for (int i = 0; i < std::min(tickets, 100); ++i)
        details.append(QJsonObject{{"request", QString::number(i + 1, 16).rightJustified(64, '0')}, {"start", text(from + width * i)}, {"end", text(from + width * (i + 1))},
                                   {"ticket_number", QString::number(i + 1)}, {"stage", "audits_passed"}, {"miner_script", "0014" + QString(40, '7')}});
    return {{"schema", "PGN_TICKET_ATLAS_V1"}, {"genesis", QString(64, 'a')}, {"bestblockhash", node.tip}, {"height", 150}, {"current_assignments_complete", true},
            {"range_origin", start}, {"range_limit", "300000000000000000000"}, {"ticket_width", text(width)}, {"start", start}, {"end", end}, {"tracked_assignments", tickets},
            {"visible_assignments", tickets}, {"details_truncated", tickets > 100}, {"details", details}, {"totals", stages},
            {"bins", QJsonArray{QJsonObject{{"start", start}, {"end", end}, {"stages", stages}}}}};
}
// The tickets of a stretch one by one; `boxes` says which numbers are confirmed. The first number is the window's own.
QJsonObject ticketBoxes(const Node& node, const QString& start, const QString& end, const QMap<int, bool>& boxes)
{
    using Int = boost::multiprecision::cpp_int;
    auto value = windowCount(node, start, end, 0);
    const Int from(start.toStdString()), width("100000000000000"), origin("150000000000000000000");
    const auto text = [](const Int& number) { return QString::fromStdString(number.str()); };
    QJsonArray bins, details;
    int done = 0;
    const auto stagesOf = [&](int n) {
        QJsonObject stages;
        for (const auto* name : pgn::wallet::AtlasStates) { const int k = QString(name) == "audits_passed" ? n : 0; stages.insert(name, QJsonObject{{"tickets", k}, {"positions", text(width * k)}}); }
        return stages;
    };
    for (int i = 0; i < 26; ++i) {
        const Int a = from + width * i;
        const int number = Int((a - origin) / width).convert_to<int>() + 1;
        const bool passed = boxes.value(number);
        bins.append(QJsonObject{{"start", text(a)}, {"end", text(a + width)}, {"stages", stagesOf(passed)}});
        if (!passed) continue;
        ++done;
        details.append(QJsonObject{{"request", QString::number(number, 16).rightJustified(64, '0')}, {"start", text(a)}, {"end", text(a + width)},
                                   {"ticket_number", QString::number(number)}, {"stage", "audits_passed"}, {"miner_script", "0014" + QString(40, '7')}});
    }
    value["range_origin"] = text(origin); value["bins"] = bins; value["details"] = details; value["totals"] = stagesOf(done);
    value["tracked_assignments"] = done; value["visible_assignments"] = done; value["details_truncated"] = false;
    return value;
}
// Alex, 25 Dec 2026: the window counts every confirmed ticket in it, not only those in a row.
void windowOfTickets(const QString& pictures)
{
    QTemporaryDir home;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, home.path());
    Node node;
    node.tickets.append({47, Searching});
    int asked = 0, counted = 46;
    QMap<int, bool> boxes; // the tickets the node gives one by one, and those confirmed
    bool holds = false, broken = false, ahead = false;
    std::function<void()> late;
    const auto open = [&] {
        auto view = std::make_unique<NetworkWorkView>([&](int, NetworkWorkView::Result done) { done(node.page(), {}); }, [](const QString&, NetworkWorkView::Result done) { done({}, "none"); }, nullptr,
            [&](const QString& start, const QString& end, int bins, auto done) {
                if (bins == 26 && !boxes.isEmpty()) return done(ticketBoxes(node, start, end, boxes), {});
                if (bins != ScientificCoveragePresentation::RangeBoxes) return done({}, "no map here");
                ++asked;
                check(start == "150000000000000000000" && end == "151000000000000000000", "the whole window is asked, from 1.50e20 to 1.51e20");
                auto value = broken ? QJsonObject{} : windowCount(node, start, end, counted);
                if (ahead) value.insert("bestblockhash", QString(64, '9'));
                if (holds) late = [done, value] { done(value, {}); };
                else done(value, broken ? QString("Core did not answer") : QString());
            });
        view->resize(1366, 820);
        view->show();
        pass(60);
        return view;
    };
    const auto band = [](NetworkWorkView& view) { return view.findChild<QLabel*>("pgn-scientific-coverage"); };
    const auto drawn = [&](NetworkWorkView& view) { return band(view)->grab().toImage(); };
    const auto expected = [&](NetworkWorkView& view, int tickets) {
        CoverageBanner plain;
        plain.setObjectName(band(view)->objectName());
        plain.resize(band(view)->size());
        auto coverage = scientificCoveragePresentation(node.page());
        coverage.countRange(tickets);
        plain.present(coverage);
        return plain.grab().toImage();
    };
    const auto read = [](NetworkWorkView& view) {
        refreshWorkPage(view);
        QApplication::processEvents();
    };
    auto view = open();
    check(drawn(*view) == expected(*view, 46), "46 tickets of the window, 40 of them in a row: the band says 46");
    const int first = asked;
    read(*view); read(*view);
    check(asked == first, "the same block is counted once");
    // A block with four tickets, and a node that takes its time: the band waits, then all of it moves together.
    const auto before = drawn(*view);
    node.confirmed += 4; node.tip = QString(64, 'c'); counted = 50; holds = true;
    read(*view); pass(150);
    check(asked == first + 1 && drawn(*view) == before, "until the node has counted, the band keeps its last numbers");
    holds = false;
    Paints paints(band(*view));
    late(); pass(300);
    check(paints.count > 3, "the counters and the bar move together");
    pass(1300);
    check(drawn(*view) == expected(*view, 50), "then the band says 50");
    // The node fails: the other figures go on, the last count stays, and the next page asks again.
    node.confirmed += 1; node.tip = QString(64, 'd'); counted = 51; broken = true;
    read(*view); pass(1300);
    check(drawn(*view) == expected(*view, 50), "without an answer the last count stays");
    broken = false;
    read(*view); pass(1300);
    check(drawn(*view) == expected(*view, 51), "and the next page brings the count");
    // The missing piece: the node gives the tickets around the first missing one; the day it is confirmed they are shown.
    auto* banner = static_cast<CoverageBanner*>(band(*view));
    const int missing = banner->firstMissing().toInt();
    for (int number = missing - 9; number < missing + 17; ++number) boxes.insert(number, number < missing || number == missing + 1);
    node.confirmed += 0; node.tip = QString(64, 'f');
    read(*view); pass(200);
    check(!banner->telling(), "the first missing ticket still misses: no piece falls in");
    boxes[missing] = boxes[missing + 2] = true; for (int number = missing + 17; number < missing + 40; ++number) boxes.insert(number, false);
    node.confirmed += 3; node.tip = QString(64, '1'); counted = 54;
    read(*view); pass(300);
    check(banner->telling(), "the first missing ticket is confirmed: its piece falls in");
    pass(700); const auto falling = drawn(*view);
    if (!pictures.isEmpty()) falling.save(pictures + "/24A-piece-1.png");
    pass(1000); if (!pictures.isEmpty()) drawn(*view).save(pictures + "/24A-piece-2.png");
    pass(2000);
    check(!banner->telling() && drawn(*view) == expected(*view, 54), "then the band is the plain one again");
    // The boxes and the counters of two blocks: the bar slides, no box tells what the counters do not.
    boxes[missing + 3] = false; for (int number = missing + 2; number < missing + 40; ++number) boxes.insert(number, false);
    node.tip = QString(64, '2'); read(*view); pass(200);
    node.confirmed += 2; node.tip = QString(64, '3'); counted = 56;
    read(*view); pass(300);
    check(!banner->telling(), "boxes of another block tell no story");
    pass(1300);
    check(drawn(*view) == expected(*view, 56), "and the band says its new numbers");
    // Alex, 25 Dec 2026: the window box by box at every moment, not only while its first hole is filled. The front stands on
    // the first missing ticket, a box with a hole is never full, and an answer cut another way keeps the plain bar.
    {
        auto coverage = scientificCoveragePresentation(node.page());
        coverage.countRange(56);
        check(coverage.firstHole > 0 && coverage.firstHole < 1, "the first missing ticket stands in the window");
        const auto picture = [&](const ScientificCoveragePresentation& said) {
            CoverageBanner one; one.setObjectName(banner->objectName()); one.resize(banner->size()); one.present(said);
            return one.grab().toImage();
        };
        auto boxed = coverage;
        boxed.rangeBoxes = QVector<double>(ScientificCoveragePresentation::RangeBoxes, 0);
        for (int k = 0; k < 20; ++k) boxed.rangeBoxes[k] = k < 3 ? 1 : k % 4 ? .5 : 0;
        const auto image = picture(boxed);
        check(image != picture(coverage), "the boxes are drawn at rest");
        const auto amber = [](const QImage& shown) { int n = 0; for (int x = 0; x < shown.width() * 3 / 4; ++x) { const auto c = shown.pixelColor(x, 24); n += c.red() > 90 && c.red() > c.blue() + 30; } return n; };
        check(amber(image) > 0 && !amber(picture(coverage)), "the amber front stands on the first missing ticket");
        auto away = boxed; away.firstHole = -1;
        check(!amber(picture(away)), "no front when the first hole is in another window");
        auto full = boxed, almost = boxed; full.rangeBoxes[10] = 1; almost.rangeBoxes[10] = .999;
        check(picture(full) != picture(almost), "a box with one hole left is never full");
        CoverageBanner grows; grows.setObjectName(banner->objectName()); grows.resize(banner->size()); grows.show(); grows.present(boxed); pass(60);
        auto next = boxed; next.rangeBoxes[21] = .4; ++next.confirmedTickets; ++next.rangeTickets;
        grows.present(next); pass(1300);
        check(grows.grab().toImage() == picture(next), "a new ticket fills its box, and the last image is the plain one");
        if (!pictures.isEmpty()) image.save(pictures + "/window-boxes.png");
    }
    // A node that never answers holds nothing.
    node.confirmed += 1; node.tip = QString(64, '4'); counted = 57; holds = true;
    read(*view); pass(4600); read(*view); pass(1300);
    check(banner->firstMissing().toInt() > missing + 5, "a count that never comes holds the band no longer than a few seconds");
    node.confirmed += 1; node.tip = QString(64, '5');
    read(*view); pass(4600);
    check(drawn(*view) == expected(*view, -1), "two blocks without a count: no figure rather than one that no longer moves");
    // A node always one block ahead of the page: its count belongs to another block, the band stays without a figure.
    holds = false; ahead = true; node.confirmed += 1; node.tip = QString(64, '6'); counted = 59;
    read(*view); pass(1300);
    check(drawn(*view) == expected(*view, -1), "a count of a newer block does not come back between two empty ones");
    ahead = false; node.confirmed += 1; node.tip = QString(64, '7'); counted = 60;
    read(*view); pass(1300);
    check(drawn(*view) == expected(*view, 60), "an exact count brings the figure back");
    node.confirmed -= 6;
    boxes.clear();
    node.tip = QString(64, 'd'); node.confirmed -= 3; counted = 51;
    broken = false; view.reset(); view = open(); pass(100);
    view.reset();
    // Horizon opened again before its node answers.
    broken = true;
    view = open();
    check(drawn(*view) == expected(*view, 51), "opened again, the count of the same block is there at once");
    view.reset();
    node.tip = QString(64, 'e');
    view = open();
    check(drawn(*view) == expected(*view, -1) && drawn(*view) != expected(*view, 0), "a count of another block is never shown: no figure rather than a wrong one");
}
QImage plain(Node& node)
{
    Quiet::on = true;
    Tab fresh(node);
    const auto image = fresh.rows();
    Quiet::on = false;
    return image;
}
void rests(Tab& tab, const QString& what)
{
    pass(2800);
    check(tab.still(), what + ": it ends");
    Paints after(tab.table->viewport());
    pass(1000);
    check(!after.count && !after.whole, what + ": nothing is painted at rest (" + QString::number(after.count + after.whole) + ")");
    check(tab.rows() == plain(tab.node), what + ": the last image is the plain table");
}
}  // namespace

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    app.setStyle(new Quiet);
    app.setStyleSheet(dataPanelStyle() + "QWidget{background:#010b10;color:#c9eee7;}");
    auto node = startingWorkPage();
    Tab tab(node);
    auto* banner = tab.view.findChild<QLabel*>("pgn-scientific-coverage");
    check(tab.still(), "the first reading moves nothing");
    tab.read();
    check(tab.still(), "the same page again moves nothing");

    // 21A: three tickets go one stage further, all at once.
    {
        advanceWorkStages(node);
        shot(tab.table, true);
        Paints paints(tab.table->viewport());
        tab.read();
        check(tab.table->item(0, 4)->text() != tab.table->item(1, 4)->text(), "21A the new stage is written at once");
        check(tab.moves->moving() >= 5, "21A the pills and the audits that changed move (" + QString::number(tab.moves->moving()) + ")");
        check(!tab.moves->opening()->moving() && tab.moves->news().isEmpty(), "21A no line moves");
        for (const int wait : {90, 130, 160, 220}) { pass(wait); shot(tab.table, true); }
        pass(1500);
        std::cout << "21A one image " << paints.mean() << " ms, worst " << paints.worst / 1e6 << ", " << paints.count << " images, whole " << paints.whole << std::endl;
        check(paints.whole <= 4 + 3, "21A only the cells that change are painted again");
        sheet("21A");
        rests(tab, "21A");
    }
    // 22A: the rosettes found by ticket 44 are paid; those of ticket 43 still wait.
    {
        node.paid.insert("44", {1, 0, 2, 0});
        shot(tab.table, true);
        Paints paints(tab.table->viewport());
        node.waiting.remove("44");
        tab.view.rewardsRead();
        QApplication::processEvents();
        check(tab.moves->moving() == 1, "22A one cell moves (" + QString::number(tab.moves->moving()) + ")");
        for (const int wait : {160, 160, 200, 250}) { pass(wait); shot(tab.table, true); }
        pass(1200);
        std::cout << "22A one image " << paints.mean() << " ms, " << paints.count << " images" << std::endl;
        sheet("22A");
        rests(tab, "22A");
    }
    // 23A: a new ticket, whose number is not the highest; then two while another one changes.
    {
        node.tickets.prepend({61, Searching});
        shot(&tab.view, true);
        Paints paints(tab.table->viewport());
        tab.read();
        check(tab.table->item(0, 0)->text() == "Ticket 61", "23A the new line is there at once");
        check(tab.moves->opening()->moving() && tab.moves->news() == "1 new", "23A the line opens, 1 new");
        for (const int wait : {150, 200, 250, 300}) { pass(wait); shot(tab.table, true); }
        pass(1200);
        std::cout << "23A one image " << paints.mean() << " ms (" << paints.count << "), whole " << paints.wholeMean() << " ms (" << paints.whole << ")" << std::endl;
        sheet("23A");
        rests(tab, "23A");
        node.tickets.prepend({58, Searching}); node.tickets.prepend({52, Searching}); node.tickets[4].step = Passed;
        tab.read();
        check(tab.moves->news() == "2 new" && tab.moves->moving() >= 1, "23A two lines open and a ticket changes");
        for (const int wait : {200, 420, 150, 300}) { pass(wait); shot(tab.table, true); }
        sheet("23A-21A");
        rests(tab, "23A with 21A");
    }
    // The reader is lower in the list, or has chosen a ticket: only the count.
    {
        node.tickets.removeFirst();
        tab.read();
        check(tab.moves->news().isEmpty() && !tab.moves->opening()->moving(), "a ticket that leaves is no news");
        pass(100);
        tab.table->verticalScrollBar()->setValue(5);
        node.tickets.prepend({52, Searching});
        tab.read();
        check(tab.moves->news() == "1 new" && !tab.moves->opening()->moving(), "23A lower in the list nothing moves");
        pass(2500);
        tab.table->verticalScrollBar()->setValue(0);
        tab.view.findChild<QLineEdit*>("pgn-work-ticket-search")->setText("Ticket 4");
        pass(400);
        check(tab.still(), "another filter moves nothing");
        tab.view.findChild<QLineEdit*>("pgn-work-ticket-search")->clear();
        pass(400);
        check(tab.still(), "nor does the end of the filter");
    }
    // 24A: three more tickets confirmed.
    {
        shot(banner, true);
        Paints paints(banner);
        node.confirmed += 3;
        tab.read();
        pass(130); shot(banner, true); pass(170); shot(banner, true); pass(250); shot(banner, true); pass(1000);
        std::cout << "24A one image " << paints.mean() << " ms, worst " << paints.worst / 1e6 << ", " << paints.count << " images" << std::endl;
        check(paints.count > 10, "24A the counters and the bar move");
        shot(banner, true);
        sheet("24A");
        const auto last = banner->grab().toImage();
        paints.reset(); pass(1000);
        check(!paints.count && !paints.whole, "24A nothing is painted at rest");
        CoverageBanner fresh; fresh.setObjectName(banner->objectName()); fresh.resize(banner->size()); fresh.present(scientificCoveragePresentation(node.page()));
        check(fresh.grab().toImage() == last, "24A the last image is the plain band");
        paints.reset(); tab.read(); pass(200);
        check(!paints.count, "24A the same numbers move nothing");
    }
    // Hidden, or without animations: the last image at once.
    for (const bool hidden : {true, false}) {
        pass(300);
        if (hidden) tab.view.hide(); else Quiet::on = true;
        node.tickets[hidden ? 5 : 6].step = hidden ? Checking : Reported;
        node.tickets[hidden ? 0 : 1].step = Reported;
        node.confirmed += 2;
        tab.read();
        check(tab.still(), hidden ? "hidden: nothing moves" : "without animations: nothing moves");
        if (hidden) { tab.view.show(); pass(100); }
        Quiet::on = false;
    }
    windowOfTickets(argc > 1 ? QString(argv[1]) : QString());
    std::cout << (failed ? "FAILED" : "PASS network work motion") << std::endl;
    return failed ? 1 : 0;
}
