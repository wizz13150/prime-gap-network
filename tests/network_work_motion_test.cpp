// Tab 02 (Alex, 24 Dec 2026): a ticket changes stage (21A), its rosettes are paid (22A), a new ticket comes (23A), tickets
// are confirmed (24A). Invented pages only: no node, no network. Usage: pgn-network-work-motion-test [folder for the pictures]
#include "motion_bench.h"
#include "ui/panel_style.h"
#include "ui/network_work_view.h"
#include <QSettings>
#include <QTemporaryDir>
#include <boost/multiprecision/cpp_int.hpp>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollBar>
#include <QTableWidget>
#include <QTimer>
#include <memory>

using namespace bench;
using namespace pgn::ui;
namespace {
enum Step { Searching, Reported, Checking, OneDone, Passed };
struct Ticket { int number; Step step; };
struct Node {
    QList<Ticket> tickets;  // newest first
    int confirmed{40};
    QString tip = QString(64, 'b');
    QHash<QString, QList<int>> waiting;
    QHash<QString, QList<int>> paid;
    QJsonObject page() const
    {
        QJsonArray leases, reports, audits;
        for (int i = 0; i < tickets.size(); ++i) {
            const auto& one = tickets[i];
            const auto id = QString::number(one.number, 16).rightJustified(64, '0');
            const auto start = QString("1500%1000000000000000").arg(one.number, 2, 10, QChar('0'));
            QJsonObject lease{{"request", id}, {"ticket_number", QString::number(one.number)}, {"start", start}, {"end", start.left(6) + "2" + start.mid(7)},
                              {"state", one.step == Searching ? "assigned" : "reported"}, {"issued", one.number}, {"issued_time", 1796500000 + 60 * order(one.number)},
                              {"miner_script", "0014" + QString(40, '7')}, {"started", true}, {"start_status", "begun"}};
            if (one.step != Searching) {
                lease.insert("report_root", QString(64, 'c'));
                reports.append(QJsonObject{{"request_id", id}, {"report_root", QString(64, 'c')}, {"block", QString(64, 'd')}, {"height", 120}});
                const auto job = [](int slot, const char* state) { return QJsonObject{{"slot", slot}, {"attempt", 0}, {"state", state}}; };
                const QJsonArray jobs = one.step == Reported ? QJsonArray{} : one.step == Checking ? QJsonArray{job(0, "assigned"), job(1, "assigned")}
                    : one.step == OneDone ? QJsonArray{job(0, "committed"), job(1, "assigned")} : QJsonArray{job(0, "passed"), job(1, "passed")};
                audits.append(QJsonObject{{"request_id", id}, {"jobs", jobs}, {"audited", one.step == Passed}});
                if (one.step == Passed) { lease.insert("audited", true); lease.insert("settlement_height", 121); }
            }
            leases.append(lease);
        }
        const QString genesis(64, 'a'), best = tip;
        const auto end = [this](int more) { return "150" + QString::number(confirmed + more).rightJustified(4, '0') + "00000000000000"; };
        return {{"leases", leases}, {"reports", reports}, {"audits", audits}, {"genesis", genesis}, {"bestblockhash", best}, {"height", 150}, {"active_lease_count", tickets.size()},
                {"scientific_coverage", QJsonObject{{"genesis", genesis}, {"bestblockhash", best}, {"height", 150}, {"origin", "150000000000000000000"}, {"range_width", "100000000000000"},
                    {"contiguous_end", end(0)}, {"first_missing_index", QString::number(confirmed)}, {"first_missing_end", end(1)},
                    {"validated_ranges", confirmed + 6}, {"last_validated_end", end(9)}}}};
    }
    // Tickets are drawn at random: their hour does not follow their number.
    static int order(int number) { return number < 50 ? number : number == 61 ? 70 : number == 58 ? 80 : 90; }
};
struct Tab {
    Node& node;
    NetworkWorkView view;
    QTableWidget* table;
    TicketTableMotion* moves;
    explicit Tab(Node& from) : node(from), view([this](int, NetworkWorkView::Result done) { done(node.page(), {}); }, [](const QString&, NetworkWorkView::Result done) { done({}, "none"); })
    {
        view.readTicketRewards = [this](const QString& number) { NetworkWorkView::TicketRewards out; out.counts = node.paid.value(number, {0, 0, 0, 0}); return out; };
        view.readWaitingRosettes = [this](const QJsonArray&, std::function<void(QHash<QString, QList<int>>)> done) { QTimer::singleShot(0, &view, [this, done] { done(node.waiting); }); };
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
        for (auto* button : view.findChildren<QPushButton*>()) if (button->text() == "Refresh") button->click();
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
// Alex, 25 Dec 2026: the window counts every confirmed ticket in it, not only those in a row.
void windowOfTickets()
{
    QTemporaryDir home;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, home.path());
    Node node;
    node.tickets.append({47, Searching});
    int asked = 0, counted = 46;
    bool holds = false, broken = false;
    std::function<void()> late;
    const auto open = [&] {
        auto view = std::make_unique<NetworkWorkView>([&](int, NetworkWorkView::Result done) { done(node.page(), {}); }, [](const QString&, NetworkWorkView::Result done) { done({}, "none"); }, nullptr,
            [&](const QString& start, const QString& end, int bins, auto done) {
                if (bins != 1) return done({}, "no map here");
                ++asked;
                check(start == "150000000000000000000" && end == "151000000000000000000", "the whole window is asked, from 1.50e20 to 1.51e20");
                const auto value = broken ? QJsonObject{} : windowCount(node, start, end, counted);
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
        for (auto* button : view.findChildren<QPushButton*>()) if (button->text() == "Refresh") button->click();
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
    Node node;
    for (const auto step : {Searching, Searching, Reported, Checking, Checking, OneDone, Passed, Passed}) node.tickets.append({47 - int(node.tickets.size()), step});
    for (int n = 39; n > 5; --n) node.tickets.append({n, Passed});
    node.waiting = {{"44", {1, 0, 2, 0}}, {"43", {0, 1, 0, 3}}};
    Tab tab(node);
    auto* banner = tab.view.findChild<QLabel*>("pgn-scientific-coverage");
    check(tab.still(), "the first reading moves nothing");
    tab.read();
    check(tab.still(), "the same page again moves nothing");

    // 21A: three tickets go one stage further, all at once.
    {
        node.tickets[0].step = Reported; node.tickets[2].step = Checking; node.tickets[5].step = Passed;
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
    windowOfTickets();
    std::cout << (failed ? "FAILED" : "PASS network work motion") << std::endl;
    return failed ? 1 : 0;
}
