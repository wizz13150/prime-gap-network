#include "ui/network_work_view.h"
#include "ui/render/horizon_workspace_style.h"

#include <QPixmap>
#include <QSettings>
#include <QTemporaryDir>
#include <QToolButton>

#include <iostream>
#include <stdexcept>

using pgn::ui::NetworkWorkView;
using pgn::ui::TablePager;

namespace {

int checks = 0;

void need(bool condition, const char* why)
{
    ++checks;
    if (!condition) throw std::runtime_error(why);
}

// Serves a ledger of `total` tickets, newest first, one hundred rows per page.
struct Ledger
{
    int total = 0;
    QString tip = QString(64, 'b');
    QString error;
    bool holdDetails = false;
    QList<std::function<void()>> held;

    static QString id(int row) { return QString::number(row + 1, 16).rightJustified(64, '0'); }

    QJsonObject lease(int row) const
    {
        const auto start = QString("1500%1").arg(row, 14, 10, QChar('0'));
        return {{"request", id(row)}, {"ticket_number", QString::number(total - row)}, {"start", start},
                {"end", start + "9"}, {"state", "reported"}, {"issued", 100000 - row},
                {"settlement_height", 100000 - row}, {"report_root", QString(64, 'c')}};
    }

    QJsonObject snapshot(const QList<int>& rows) const
    {
        QJsonArray leases, reports, audits;
        for (const int row : rows) {
            leases.append(lease(row));
            reports.append(QJsonObject{{"request_id", id(row)}, {"report_root", QString(64, 'c')},
                                       {"block", QString(64, 'd')}, {"height", 120}});
            audits.append(QJsonObject{{"request_id", id(row)}, {"audited", true}, {"jobs", QJsonArray{}}});
        }
        return {{"leases", leases}, {"reports", reports}, {"audits", audits}, {"genesis", QString(64, 'a')},
                {"bestblockhash", tip}, {"height", 150}, {"active_lease_count", total}};
    }

    void page(int offset, NetworkWorkView::Result done) const
    {
        if (!error.isEmpty()) { done({}, error); return; }
        QList<int> rows;
        for (int row = offset; row < std::min(total, offset + 100); ++row) rows.append(row);
        done(snapshot(rows), {});
    }

    void detail(const QString& request, NetworkWorkView::Result done)
    {
        const int row = request.toInt(nullptr, 16) - 1;
        auto answer = [this, row, done = std::move(done)] { done(snapshot({row}), {}); };
        if (holdDetails) held.append(std::move(answer));
        else answer();
    }
};

struct Screen
{
    Ledger ledger;
    NetworkWorkView view;

    explicit Screen(int total, int width = 1366)
        : ledger{total},
          view([this](int offset, NetworkWorkView::Result done) { ledger.page(offset, std::move(done)); },
               [this](const QString& id, NetworkWorkView::Result done) { ledger.detail(id, std::move(done)); }, nullptr,
               [](const QString&, const QString&, int, auto done) { done({}, "The map is outside this test"); })
    {
        view.setStyleSheet("QWidget{background:#010b10;color:#c9eee7;}" + HorizonWorkspaceControlStyle());
        view.setAttribute(Qt::WA_DontShowOnScreen);
        view.resize(width, 760);
        view.show();
        settle();
    }

    static void settle() { for (int i = 0; i < 5; ++i) QApplication::processEvents(); }

    TablePager* pager() { return static_cast<TablePager*>(view.findChild<QWidget*>("pgn-work-pager")); }
    QTableWidget* table() { return view.findChild<QTableWidget*>("pgn-network-ticket-table"); }
    QLineEdit* field() { return view.findChild<QLineEdit*>("pgn-work-page-input"); }
    QString total() { return view.findChild<QLabel*>("pgn-work-page-total")->text(); }
    QToolButton* arrow(const char* name) { return view.findChild<QToolButton*>(QString("pgn-work-page-") + name); }
    QString firstTicket() { return table()->rowCount() ? table()->item(0, 0)->data(Qt::UserRole).toString() : QString{}; }

    // The page really displayed by the table, or -1.
    int shown() { return firstTicket().isEmpty() ? -1 : (firstTicket().toInt(nullptr, 16) - 1) / 100 + 1; }
    bool at(int page) { return shown() == page && pager()->page() == page - 1 && field()->text() == QString::number(page); }

    QToolButton* number(int page)
    {
        for (auto* button : view.findChildren<QToolButton*>("pgn-work-page-number"))
            if (button->isVisibleTo(&view) && button->text() == QString::number(page)) return button;
        return nullptr;
    }

    void click(QAbstractButton* button) { button->click(); settle(); }

    void refresh()
    {
        for (auto* button : view.findChildren<QPushButton*>())
            if (button->objectName() == "pgn-work-refresh") click(button);
    }

    void key(int code, const QString& text = {})
    {
        for (const auto type : {QEvent::KeyPress, QEvent::KeyRelease}) {
            QKeyEvent event(type, code, Qt::NoModifier, text);
            QApplication::sendEvent(field(), &event);
        }
    }

    void type(const QString& text)
    {
        field()->selectAll();
        key(Qt::Key_Delete);
        for (const auto letter : text) key(letter.unicode(), QString(letter));
    }

    void typePage(const QString& text) { type(text); key(Qt::Key_Return, "\r"); settle(); }

    // What a click on a point of the map does.
    void point(int row)
    {
        static_cast<pgn::ui::TicketAtlasView*>(view.findChild<QWidget*>("pgn-ticket-atlas"))
            ->embeddedCommand({{"action", "inspect"}, {"request", Ledger::id(row)}, {"ticket_number", QString::number(ledger.total - row)}});
        settle();
    }

    int selected()
    {
        const auto rows = table()->selectionModel()->selectedRows();
        return rows.isEmpty() ? -1 : table()->item(rows.first().row(), 0)->data(Qt::UserRole).toString().toInt(nullptr, 16) - 1;
    }

    void clickSelectedRow()
    {
        const auto rows = table()->selectionModel()->selectedRows();
        need(!rows.isEmpty(), "a row is selected before it is cleared");
        auto* target = table()->viewport();
        const auto position = table()->visualItemRect(table()->item(rows.first().row(), 0)).center();
        QMouseEvent press(QEvent::MouseButtonPress, position, target->mapToGlobal(position), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(target, &press);
        settle();
    }
};

void coldStart()
{
    Ledger ledger{1000000};
    QList<int> offsets;
    NetworkWorkView::Result deliver;
    NetworkWorkView view([&](int offset, NetworkWorkView::Result done) {
        offsets.append(offset);
        deliver = std::move(done);
    }, [&](const QString& id, NetworkWorkView::Result done) { ledger.detail(id, std::move(done)); });
    int latest = 0;
    view.latestPageReader = [&](int offset, NetworkWorkView::Result done) {
        ++latest;
        offsets.append(offset);
        deliver = std::move(done);
    };
    bool ready = false;
    view.initialPageReady = [&](const QJsonObject& page) {
        return ready && (page.isEmpty() || page.value("bestblockhash") == ledger.tip);
    };
    view.setAttribute(Qt::WA_DontShowOnScreen);
    view.show();
    Screen::settle();
    auto* table = view.findChild<QTableWidget*>("pgn-network-ticket-table");
    need(offsets.isEmpty() && !table->rowCount(), "no intermediate pages while synchronizing");
    const auto refresh = [&] {
        for (auto* button : view.findChildren<QPushButton*>())
            if (button->objectName() == "pgn-work-refresh") button->click();
        Screen::settle();
    };
    ready = true;
    refresh();
    need(offsets == QList<int>{0}, "first request is the newest page");
    auto stale = ledger.snapshot({17});
    ledger.tip = QString(64, 'e');
    deliver(stale, {});
    need(!table->rowCount(), "stale first page not painted");
    refresh();
    ledger.page(0, deliver);
    Screen::settle();
    need(latest == 2 && offsets == QList<int>{0, 0} && table->rowCount() == 100 &&
         table->item(0, 0)->data(Qt::UserRole).toString() == Ledger::id(0),
         "latest ticket first without walking the other 9999 pages");
    refresh();
    ledger.page(0, [&](QJsonObject state, QString) {
        state.remove("active_lease_count");
        state.insert("ticket_count_minimum", 1234);
        deliver(state, {});
    });
    Screen::settle();
    need(view.findChild<QLabel*>("pgn-work-page-total")->text() == "At least 13 pages",
         "no exact page count inferred from partial pending windows");
}

void latestWindow()
{
    Screen screen(1150);
    int latest = 0, counts = 0, gold = 0;
    screen.view.onNetworkTicketCounts = [&](qint64, qint64) { ++counts; };
    screen.view.onNetworkGoldState = [&](const QJsonObject&) { ++gold; };
    screen.view.latestPageReader = [&](int offset, NetworkWorkView::Result deliver) {
        ++latest;
        need(offset == 0, "only the first public page uses the latest window");
        screen.ledger.page(offset, [&](QJsonObject state, QString error) {
            if (error.isEmpty()) {
                state.remove("active_lease_count");
                state.insert("ticket_count_minimum", 230);
            }
            deliver(state, error);
        });
    };
    screen.refresh();
    need(latest == 1 && screen.at(1) && screen.table()->rowCount() == 100,
         "display the newest window without requiring its full union");
    need(screen.total() == "At least 3 pages" && !counts && !gold,
         "a partial view never replaces exact network counters");
    screen.ledger.error = "Outage";
    screen.refresh();
    need(screen.at(1) && screen.total() == "At least 3 pages" && !counts && !gold,
         "a failed refresh keeps the last valid window");
    screen.ledger.error.clear();
    screen.point(655);
    need(screen.at(7) && screen.selected() == 655 && screen.pager()->pages() == 12,
         "an atlas selection beyond the lower bound still opens its actual page");
    need(latest == 2 && counts == 1 && gold == 1, "navigation returns to exact network counts");
}

void places()
{
    for (const int count : {5, 7, 9}) {
        for (const int pages : {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 40, 120, 10000}) {
            for (int page = 0; page < pages; page += pages > 200 && page > 20 && page < pages - 20 ? 97 : 1) {
                const auto shown = pgn::ui::pagerPlaces(page, pages, count);
                need(shown.size() == std::min(pages, count), "the number of places never changes while paging");
                need(shown.first() == 0 && shown.last() == pages - 1, "the first and last pages are always shown");
                need(shown.count(page) == 1, "the current page is shown once");
                int before = -1;
                for (const int value : shown) {
                    if (value < 0) continue;
                    need(value > before && value < pages, "pages are shown in order");
                    before = value;
                }
                if (count > 5)
                    for (const int near : {page - 1, page + 1})
                        need(near < 0 || near >= pages || shown.contains(near), "both neighbours of the current page are shown");
            }
        }
    }
}

void clicks()
{
    Screen s(1150);
    need(s.at(1) && s.pager()->pages() == 12 && s.total() == "12 pages", "the total comes from the whole network list");
    need(!s.arrow("first")->isEnabled() && !s.arrow("previous")->isEnabled() && s.arrow("next")->isEnabled() &&
         s.arrow("last")->isEnabled(), "only useful arrows are enabled on the first page");
    const auto where = s.arrow("next")->mapTo(&s.view, QPoint());
    for (int page = 2; page <= 12; ++page) {
        s.click(s.arrow("next"));
        need(s.at(page), "the right arrow opens the next page");
        need(s.arrow("next")->mapTo(&s.view, QPoint()) == where, "the right arrow stays under the pointer");
    }
    need(s.table()->rowCount() == 50 && !s.arrow("next")->isEnabled() && !s.arrow("last")->isEnabled(), "nothing follows the last page");
    s.click(s.arrow("first"));
    need(s.at(1), "one click returns to the first page");
    s.click(s.arrow("last"));
    need(s.at(12), "one click opens the last page");
    s.click(s.arrow("previous"));
    need(s.at(11), "the left arrow opens the previous page");
    s.click(s.number(1));
    need(s.at(1), "page numbers are clickable");
    s.click(s.number(5));
    need(s.at(5) && s.number(4) && s.number(6) && s.number(12) && !s.number(5), "the current page is the field between its neighbours");
    for (auto* button : s.view.findChildren<QAbstractButton*>())
        need(!button->text().contains("page", Qt::CaseInsensitive), "arrows carry no text");
    for (const char* name : {"first", "previous", "next", "last"})
        need(!s.arrow(name)->toolTip().isEmpty() && s.arrow(name)->accessibleName() == s.arrow(name)->toolTip(), "arrows are named");
    s.table()->verticalScrollBar()->setValue(40);
    s.click(s.arrow("next"));
    need(s.table()->verticalScrollBar()->value() == 0, "a new page starts at its first row");
}

void typing()
{
    Screen s(1150);
    s.typePage("7");
    need(s.at(7), "a typed page opens");
    s.typePage("99999");
    need(s.at(12), "a number past the end opens the last page");
    s.typePage("0");
    need(s.at(1), "zero opens the first page");
    s.typePage("x");
    need(s.at(1), "letters are refused");
    s.typePage("");
    need(s.at(1), "an empty field changes nothing");
    s.typePage("999999999999999");
    need(s.at(12), "an absurd number is bounded");
    s.type("3");
    s.key(Qt::Key_Escape);
    Screen::settle();
    need(s.at(12), "Escape gives up");

    s.view.activateWindow();
    s.field()->setFocus(Qt::MouseFocusReason);
    Screen::settle();
    if (s.field()->hasFocus()) {
        s.type("4");
        s.ledger.tip = QString(64, 'e');
        s.refresh();
        need(s.field()->text() == "4" && s.shown() == 12, "a refresh keeps the number being typed");
        s.key(Qt::Key_Return, "\r");
        Screen::settle();
        need(s.at(4), "the kept number still opens its page");
    } else {
        std::cout << "Focus unavailable: typing during a refresh was not checked\n";
    }
}

void jumps()
{
    Screen s(1150);
    s.click(s.arrow("next"));
    s.point(655);
    need(s.at(7) && s.selected() == 655, "a point opens the page of its ticket");
    s.refresh();
    need(s.at(7) && s.selected() == 655, "a refresh stays on that page");
    s.clickSelectedRow();
    need(s.at(2) && s.selected() == -1, "clearing the point returns to the page that was open");

    s.point(655);
    need(s.at(7), "the same point opens its page again");
    s.point(655);
    need(s.at(2) && s.selected() == -1, "a second click on the point also returns to the page that was open");

    s.point(655);
    s.point(1140);
    need(s.at(12), "a second point opens another page");
    QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QApplication::sendEvent(s.table(), &escape);
    Screen::settle();
    need(s.at(2), "two points in a row still return to the starting page");

    s.point(655);
    s.point(660);
    need(s.at(7) && s.selected() == 660, "a second point on the same page");
    s.clickSelectedRow();
    need(s.at(2), "clearing it returns to the starting page");

    s.point(655);
    s.click(s.arrow("next"));
    s.click(s.arrow("previous"));
    need(s.at(7) && s.selected() == 655, "the user moved between pages");
    s.clickSelectedRow();
    need(s.at(7), "a page chosen by the user is never left");

    s.click(s.arrow("first"));
    s.point(655);
    s.table()->selectRow(3);
    Screen::settle();
    need(s.selected() == 603, "the user selects another row of that page");
    s.clickSelectedRow();
    need(s.at(7), "a row chosen in the table keeps its page");

    s.point(655);
    s.click(s.arrow("first"));
    need(s.at(1), "one click returns to the first page after a point");
    s.ledger.tip = QString(64, 'e');
    s.refresh();
    need(s.at(1), "a refresh does not return to the point");

    // The ticket of a point arrives after the user has already moved elsewhere.
    Screen late(1150);
    late.ledger.holdDetails = true;
    late.point(655);
    late.click(late.arrow("last"));
    for (const auto& answer : std::exchange(late.ledger.held, {})) answer();
    Screen::settle();
    need(late.at(12), "a late answer never moves the table away");
    late.ledger.tip = QString(64, 'e');
    late.refresh();
    for (const auto& answer : std::exchange(late.ledger.held, {})) answer();
    Screen::settle();
    need(late.at(12), "neither does the following refresh");
}

void refreshes()
{
    Screen s(1150);
    s.typePage("4");
    for (int i = 0; i < 3; ++i) {
        s.ledger.total += 60;
        s.ledger.tip = QString(64, QChar('1' + i));
        s.refresh();
        need(s.at(4), "new tickets never move the user to another page");
    }
    need(s.pager()->pages() == 14, "the number of pages follows the network");
    s.ledger.error = "Injected outage";
    s.refresh();
    need(s.at(4), "an outage keeps the page");
    s.ledger.error.clear();
    s.typePage("14");
    need(s.at(14), "the last page is open");
    s.ledger.total = 640;
    s.refresh();
    need(s.at(7) && s.pager()->pages() == 7 && s.total() == "7 pages", "a page that no longer exists becomes the last one");
    s.ledger.total = 0;
    s.refresh();
    need(s.pager()->page() == 0 && s.pager()->pages() == 1 && s.table()->rowCount() == 0, "an empty list has one empty page");

    Screen one(42);
    need(one.at(1) && one.total() == "1 page", "a short list has one page");
    for (const char* name : {"first", "previous", "next", "last"}) need(!one.arrow(name)->isEnabled(), "one page leads nowhere");
    one.typePage("5");
    need(one.at(1), "one page stays open");

    Screen exact(1200);
    need(exact.pager()->pages() == 12, "a full last page adds no empty page");

    Screen many(1000000);
    need(many.pager()->pages() == 10000, "ten thousand pages");
    many.typePage("9876");
    need(many.at(9876) && many.number(9875) && many.number(9877) && many.number(10000), "any page is one entry away");
}

template<typename View>
void identity(View& view,const QString& genesis,const QString& address)
{
    // Keep this test buildable against the previous UI for the negative control.
    if constexpr(requires { view.setMiningIdentity(genesis,address); })view.setMiningIdentity(genesis,address);
}

void ownHistory()
{
    const QString genesis="61589578f155ffb8dd337592e76a11519a726e7154845296afd6a4e18180b37c";
    const QString address="tpgn1qpppppppppppppppppppppppppppppppp7vnf67";
    const QString owner="00140842108421084210842108421084210842108421";
    const QString other="0014"+QString(40,'c');
    Ledger ledger{501};
    QList<int> calls;
    bool fork=false;
    QString initialRevision, laterRevision;
    auto read=[&](int offset,NetworkWorkView::Result done){
        calls.append(offset);
        ledger.page(offset,[&](QJsonObject state,QString error){
            state.insert("genesis",genesis);
            const auto revision=offset==0?initialRevision:laterRevision;
            if(!revision.isEmpty())state.insert("ticket_page_revision",revision);
            if(fork&&offset==200)state.insert("bestblockhash",QString(64,'f'));
            auto leases=state.value("leases").toArray(),reports=state.value("reports").toArray();
            auto audits=state.value("audits").toArray();
            for(int i=0;i<leases.size();++i){
                auto lease=leases.at(i).toObject();
                auto report=reports.at(i).toObject();
                auto audit=audits.at(i).toObject();
                const int rank=offset+i;
                const auto actor=(rank==109||rank==238||rank==482)?owner:other;
                lease.insert("miner_script",actor);
                report.insert("miner_script",actor);
                audit.insert("certified_owner",actor);
                if(rank==109||rank==238){
                    // Same request and number, another miner's report and audit appear first.
                    auto rival=report;
                    rival.insert("miner_script",other);
                    rival.insert("block",QString(64,'e'));
                    reports[0]=rival;
                    auto wrong=audit;
                    wrong.insert("certified_owner",other);
                    wrong.insert("audited",false);
                    audits[0]=wrong;
                }
                leases[i]=lease;reports[i]=report;audits[i]=audit;
            }
            state.insert("leases",leases);state.insert("reports",reports);state.insert("audits",audits);
            done(state,error);
        });
    };
    NetworkWorkView view(read,[](const QString&,auto done){done({},"No other evidence");});
    view.setAttribute(Qt::WA_DontShowOnScreen);
    view.resize(1366,760);view.show();Screen::settle();
    identity(view,genesis,address);
    auto* filter=view.findChild<QPushButton*>("pgn-work-scope-mine");
    auto* table=view.findChild<QTableWidget*>("pgn-network-ticket-table");
    need(filter&&filter->text()=="My tickets","an owner can find settled tickets beyond the first network page");
    calls.clear();filter->click();Screen::settle();
    need(calls==QList<int>{0,100,200,300},"four bounded serial page reads");
    need(table->rowCount()==2&&table->item(0,0)->data(Qt::UserRole)==Ledger::id(109)&&
         table->item(1,0)->data(Qt::UserRole)==Ledger::id(238),"my settled rows across pages");
    need(!view.findChild<QLabel*>("pgn-weekly-audit-pay"),"no weekly audit cutoff line (Alex, 18 Dec)");
    table->selectRow(0);Screen::settle();
    const auto evidence=view.property("pgn_selected_ticket_evidence").toJsonObject();
    need(evidence.value("reports").toArray().size()==1&&
         evidence.value("reports").toArray().first().toObject().value("miner_script")==owner&&
         evidence.value("audits").toArray().size()==1&&
         evidence.value("audits").toArray().first().toObject().value("certified_owner")==owner,
         "another holder of this request cannot provide my evidence");
    auto* next=view.findChild<QToolButton*>("pgn-work-page-next");
    next->click();Screen::settle();
    need(table->rowCount()==1&&table->item(0,0)->data(Qt::UserRole)==Ledger::id(482),"my next page");
    // A report changes position without changing the block, total or issuer.
    // Abort the window immediately and keep the last complete screen.
    initialRevision=QString(64,'a');laterRevision=QString(64,'b');
    calls.clear();view.findChild<QToolButton*>("pgn-work-page-first")->click();Screen::settle();
    need(calls==QList<int>{0,100},"changed revision stops on the first conflicting page");
    need(table->rowCount()==1&&table->item(0,0)->data(Qt::UserRole)==Ledger::id(482),"mixed ticket revisions refused");
    const auto refresh=[&]{
        calls.clear();
        for(auto* button:view.findChildren<QPushButton*>())if(button->objectName()=="pgn-work-refresh")button->click();
        Screen::settle();
    };
    laterRevision.clear();refresh();
    need(calls==QList<int>{0,100}&&table->rowCount()==1,"missing revision after a versioned page stops the window");
    laterRevision=initialRevision;refresh();
    need(calls==QList<int>{0,100,200,300}&&table->rowCount()==2,"explicit refresh recovers a stable revision");
    next->click();Screen::settle();
    need(table->rowCount()==1&&table->item(0,0)->data(Qt::UserRole)==Ledger::id(482),"last window after revision change");
    fork=true;
    view.findChild<QToolButton*>("pgn-work-page-first")->click();Screen::settle();
    need(table->rowCount()==1&&table->item(0,0)->data(Qt::UserRole)==Ledger::id(482),"mixed heads refused");
    identity(view,genesis,"invalid");Screen::settle();
    need(table->rowCount()==0,"no fallback to another owner when my identity is unavailable");
    fork=false;view.findChild<QPushButton*>("pgn-work-scope-all")->click();Screen::settle();
    need(table->rowCount()==100,"network order and page size unchanged");
}

void sizes()
{
    for (const int total : {42, 450, 1150, 11950, 1000000}) {
        for (const int width : {640, 760, 900, 1050, 1366, 1920}) {
            Screen s(total, width);
            QList<QWidget*> line;
            need(!s.view.findChild<QWidget*>("pgn-work-page-total")->isVisibleTo(&s.view), "no count of pages left of the pager (Alex, 22 Dec 2026)");
            for (auto* child : s.pager()->findChildren<QWidget*>())
                if (child->isVisibleTo(&s.view)) line.append(child);
            for (auto* button : s.view.findChildren<QPushButton*>())
                if (QStringList{"Open block", "Copy evidence", "Audit explorer"}.contains(button->text())) line.append(button);
            need(line.size() >= 8, "the whole bar is measured");  // the pager (5 at least) and the 3 actions
            QList<QRect> boxes;
            for (auto* widget : line) {
                const QRect box(widget->mapTo(&s.view, QPoint()), widget->size());
                need(box.left() >= 0 && box.right() < s.view.width() && box.bottom() < s.view.height(), "every control is inside the window");
                need(box.height() <= 22, "the bar is thin (22 px since Alex, 22 Dec 2026)");
                for (const auto& other : boxes) need(!box.intersects(other), "controls never overlap");
                boxes.append(box);
            }
            if (width >= 1366) {
                // Alex 22 Dec 2026: under the table, not in the window; the evidence beside the table takes the rest.
                const int middle = s.pager()->mapTo(&s.view, s.pager()->rect().center()).x();
                const int table = s.table()->mapTo(&s.view, s.table()->rect().center()).x();
                need(std::abs(middle - table) <= 12, "the pager is centred under the table");
                need(std::abs(middle - s.view.width() / 2) > 40, "the table is not the whole window here");
            }
        }
    }
}

// Alex 22 Dec 2026: a small field in place of each "…". A page opens on Enter only, never at each key.
void gapFields()
{
    Screen s(2900);
    const auto visibleJumps = [&s] {
        QList<QLineEdit*> shown;
        for (auto* field : s.view.findChildren<QLineEdit*>("pgn-work-page-jump"))
            if (field->isVisibleTo(&s.view)) shown.append(field);
        return shown;
    };
    for (auto* label : s.pager()->findChildren<QLabel*>())
        need(!label->isVisibleTo(&s.view), "no dots between the page numbers");
    need(s.at(1) && visibleJumps().size() == 1, "page 1 of 29: one field between 7 and 29");
    auto* jump = visibleJumps().first();
    need(jump->x() > s.number(7)->x() && jump->x() < s.number(29)->x(), "the field sits where the dots were");
    const auto press = [&](int code, const QString& text = {}) {
        for (const auto type : {QEvent::KeyPress, QEvent::KeyRelease}) {
            QKeyEvent event(type, code, Qt::NoModifier, text);
            QApplication::sendEvent(jump, &event);
        }
        Screen::settle();
    };
    jump->setFocus();
    press('1', "1");
    press('7', "7");
    need(s.at(1) && jump->text() == "17", "typing alone opens no page");
    press(Qt::Key_Return, "\r");
    need(s.at(17), "Enter opens the page typed");
    need(visibleJumps().size() == 2, "in the middle, a field on each side");
    jump = visibleJumps().first();
    jump->setFocus();
    press('5', "5");
    press(Qt::Key_Escape);
    need(s.at(17) && jump->text().isEmpty(), "Escape forgets the number");
    jump->setFocus();
    press('9', "9");
    press('9', "9");
    press(Qt::Key_Return, "\r");
    need(s.at(29), "past the last page, the last page");
    for (auto* field : visibleJumps()) need(field->text().isEmpty(), "the fields are empty again");
}

// Alex 22 Dec 2026: the search, the scope and the legend fold away behind a chevron; one thin line is left with the count
// of tickets and Refresh. The fold is remembered.
void folds()
{
    const auto search = [](Screen& s) { return s.view.findChild<QWidget*>("pgn-work-ticket-search"); };
    {
        Screen s(2900);
        auto* fold = s.view.findChild<QToolButton*>("pgn-work-filters-fold");
        auto* bar = s.view.findChild<QWidget*>("pgn-work-table-bar");
        auto* refresh = s.view.findChild<QWidget*>("pgn-work-refresh");
        need(fold && bar && refresh && !fold->isChecked() && search(s)->isVisible(), "the filters start unfolded");
        need(refresh->height() <= 22, "Refresh is only as high as its icon and text");
        const int open = bar->height(), top = s.table()->mapTo(&s.view, QPoint()).y();
        s.click(fold);
        need(!search(s)->isVisible() && !s.view.findChild<QWidget*>("pgn-work-scope")->isVisible() &&
             !s.view.findChild<QWidget*>("pgn-network-state-legend")->isVisible(), "folded, the search, the scope and the legend are gone");
        auto* slot = s.view.findChild<QStackedWidget*>("pgn-network-status-slot");
        const auto* count = static_cast<QLabel*>(slot->currentWidget());
        need(refresh->isVisible() && slot->isVisible() && count->text() == "2900 tickets on the network", "folded, the count and Refresh stay");
        need(slot->x() < fold->x() + fold->width() + 20, "the count follows the chevron");
        need(bar->height() <= 32 && bar->height() < open - 30, "folded, the bar is one thin line");
        need(s.table()->mapTo(&s.view, QPoint()).y() <= top - (open - bar->height()), "the table takes the room");
        need(QSettings().value("network-work/filters-folded").toBool(), "the fold is remembered");
    }
    {
        Screen s(2900);
        auto* fold = s.view.findChild<QToolButton*>("pgn-work-filters-fold");
        need(fold->isChecked() && !search(s)->isVisible(), "the next start keeps the filters folded");
        s.click(fold);
        need(search(s)->isVisible() && !QSettings().value("network-work/filters-folded").toBool(), "unfolded again, and remembered");
    }
}

void pictures(const QString& folder)
{
    for (const int pages : {1, 5, 120}) {
        Screen s(pages * 100 - 50);
        s.typePage(QString::number(pages > 5 ? 58 : 2));
        s.view.grab().save(QString("%1/pages-%2.png").arg(folder).arg(pages));
    }
}

} // namespace

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    // The fold of the filters is remembered: here in a folder of this run, never in the user's settings.
    QTemporaryDir home;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, home.path());
    try {
        if (argc > 1) {
            pictures(QString::fromLocal8Bit(argv[1]));
            return 0;
        }
        coldStart();
        latestWindow();
        places();
        clicks();
        typing();
        jumps();
        gapFields();
        folds();
        refreshes();
        ownHistory();
        sizes();
        std::cout << checks << " pager checks passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAILED after " << checks << " checks: " << error.what() << "\n";
        return 1;
    }
}
