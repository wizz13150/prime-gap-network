// Every read of tab 02 is told on its button, in order, and the button takes back its own text (Alex, 20 Dec 2026).
#include "ui/network_work_view.h"
#include "ui/chain_catch_up.h"
#include "ui/node_presence.h"
#include "ui/empty_hint.h"
#include "ui/fact_line.h"
#include <QTableWidget>
#include "ui/panel_style.h"
#include <QApplication>
#include <QElapsedTimer>
#include <QImage>
#include <QPushButton>
#include <QTimer>
#include <iostream>
#include <memory>
using namespace pgn::ui;

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    app.setStyleSheet(dataPanelStyle());
    int checks = 0, failures = 0;
    const auto check = [&](bool yes, const char* why) { ++checks; if (!yes) { ++failures; std::cout << "FAIL " << why << std::endl; } };
    const auto spin = [&](int ms) { QElapsedTimer t; t.start(); while (t.elapsed() < ms) { app.processEvents(QEventLoop::AllEvents, 10); } };
    const QString folder = argc > 1 ? QString::fromLocal8Bit(argv[1]) : QString{};

    const auto page = [](bool hours) {
        QJsonArray leases;
        for (int i = 1; i <= 12; ++i) {
            QJsonObject lease{{"request", QString::number(i, 16).rightJustified(64, '0')}, {"ticket_number", QString::number(1800 + i)},
                {"start", "150462750000000000000"}, {"end", "150463000000000000000"}, {"state", "assigned"}, {"source", "gateway_pending"}};
            if (hours) lease.insert("issued_time", 1797780000 - i * 60);
            leases.append(lease);
        }
        return QJsonObject{{"leases", leases}, {"reports", QJsonArray{}}, {"audits", QJsonArray{}}, {"genesis", QString(64, 'a')},
                           {"bestblockhash", QString(64, 'b')}, {"height", 495}, {"active_lease_count", 12}};
    };
    NetworkWorkView::Result pending;
    int reads = 0;
    bool nodeReady = false;
    QString graph = "Opening the graph\u2026";
    NetworkWorkView view([&](int, NetworkWorkView::Result done) { ++reads; pending = std::move(done); }, [](const QString&, NetworkWorkView::Result) {});
    view.initialPageReady = [&](const QJsonObject&) { return nodeReady; };
    view.rosettesExpected = true;
    view.graphStep = [&] { return graph; };
    view.resize(1280, 760);
    auto* button = [&] { for (auto* b : view.findChildren<QPushButton*>()) if (b->text() == "Refresh") return b; return static_cast<QPushButton*>(nullptr); }();
    auto* outline = button ? button->findChild<QWidget*>("pgn-loading-outline") : nullptr;
    check(button && outline, "the button carries the loading outline");
    if (!button || !outline) return 1;
    const int ownWidth = button->sizeHint().width();
    const auto shot = [&](const char* name) { if (!folder.isEmpty()) view.grab(QRect(0, 0, 1280, 400)).save(folder + "/" + name + ".png"); };

    view.show();
    spin(250);
    check(button->text() == QString::fromUtf8("Waiting for the node…") && outline->isVisible(), "first the node is awaited");
    shot("1-node");
    nodeReady = true;
    spin(1300);
    check(reads == 1 && button->text() == QString::fromUtf8("Reading tickets…"), "then the tickets are read");
    shot("2-tickets");
    std::exchange(pending, {})(page(false), {});
    spin(250);
    check(button->text() == QString::fromUtf8("Reading issue hours…"), "rows without their hour are named");
    button->click();
    spin(150);
    check(button->text() == QString::fromUtf8("Reading tickets…"), "a click is answered at once");
    std::exchange(pending, {})(page(true), {});
    spin(250);
    check(button->text() == QString::fromUtf8("Reading rosettes…"), "then the rosettes are awaited");
    view.setRosetteStep(QString::fromUtf8("Reading rosettes · 120 of 495"));
    spin(250);
    check(button->text() == QString::fromUtf8("Reading rosettes · 120 of 495"), "with their real progress");
    const int wide = button->width();
    shot("3-rosettes");
    view.setRosetteStep({});
    view.rewardsRead();
    spin(250);
    check(button->text() == QString::fromUtf8("Opening the graph…") && button->width() >= wide, "then the graph, without the button shrinking in between");
    graph.clear();
    spin(700);
    check(button->text() == "Refresh" && !outline->isVisible() && button->minimumWidth() <= ownWidth, "at the end the button is Refresh again");
    shot("4-done");
    graph = "Reading the graph\u2026";
    view.setRosetteStep(QString::fromUtf8("Reading rosettes · 496 of 496"));
    spin(300);
    check(button->text() == "Refresh", "a later silent reading changes nothing");
    button->click();
    spin(150);
    check(button->text() == QString::fromUtf8("Reading tickets…") && outline->isVisible(), "a click is shown");
    std::exchange(pending, {})(page(true), {});
    spin(60);
    check(outline->isVisible(), "a fast answer is not a flash");
    spin(700);
    check(button->text() == "Refresh" && !outline->isVisible(), "and ends");

    // The page of the Core alone is read again soon, not at the ordinary refresh; a complete page is left in peace.
    {
        int asked = 0;
        bool alone = true;
        NetworkWorkView early([&](int, NetworkWorkView::Result done) { ++asked; done(page(!alone), {}); }, [](const QString&, NetworkWorkView::Result) {});
        early.setRefreshInterval(20000);
        early.provisionalPage = [&] { return alone; };
        early.resize(900, 600);
        early.show();
        spin(6500);
        check(asked >= 2 && asked <= 4, "the page of the Core alone is read again within a few seconds");
        alone = false;
        spin(4000);
        const int settled = asked;
        spin(4000);
        check(asked == settled, "a complete page waits for its ordinary refresh");
    }

    // A button with an icon only keeps it and its size.
    QPushButton icon;
    icon.setFixedSize(36, 36);
    QString step = "Reading ranking";
    auto* ring = new LoadingOutline(&icon, [&] { return step; });
    icon.show();
    const int least = icon.minimumWidth();
    spin(250);
    check(ring->isVisible() && icon.text().isEmpty() && icon.size() == QSize(36, 36), "an icon keeps its look inside the outline");
    icon.hide();
    icon.show();
    step.clear();
    spin(700);
    check(!ring->isVisible() && icon.minimumWidth() == least && icon.size() == QSize(36, 36), "and gets its exact size back");
    // Around the outline one sees the panel, never black corners (Alex, 23 Dec 2026).
    {
        QWidget panel;
        panel.setObjectName("panel");
        panel.setStyleSheet("QWidget{background:#010b10;}QWidget#panel{background:#335577;}"
                            "QPushButton{background:#0c2a2c;border:1px solid #397781;border-radius:4px;padding:5px 16px;}");
        panel.resize(240, 80);
        auto* own = new QPushButton("Refresh", &panel);
        own->setObjectName("own");
        own->setStyleSheet("QPushButton#own{background:#ff0000;border:1px solid #00ff00;}");
        own->setGeometry(40, 20, 150, 30);
        const auto sheet = own->styleSheet();
        QString reading = "Reading tickets";
        new LoadingOutline(own, [&] { return reading; });
        panel.show();
        spin(300);
        const auto image = panel.grab().toImage();
        const auto ratio = image.devicePixelRatio();
        bool clean = true;
        for (const auto& corner : {QPoint(40, 20), QPoint(189, 20), QPoint(40, 49), QPoint(189, 49)})
            clean = clean && image.pixelColor((QPointF(corner) * ratio).toPoint()) == QColor("#335577");
        check(clean, "the corners of a loading button show the panel behind it");
        reading.clear();
        spin(700);
        check(own->text() == "Refresh" && own->styleSheet() == sheet, "the button takes its own look back");
    }
    // A click is answered even when everything was read before the outline could be seen.
    {
        QPushButton quick("Reload");
        auto* told = new LoadingOutline(&quick, [] { return QString{}; });
        quick.show();
        spin(120);
        quick.click();
        spin(60);
        check(told->isVisible() && quick.text() == "Reload", "a click answered at once is still seen");
        spin(700);
        check(!told->isVisible() && quick.toolTip().isEmpty(), "and it ends");
    }
    // Nothing turns for ever: a reading that never answers gives the button back, and a click starts again.
    {
        LoadingOutline::StalledMs = 600;
        QPushButton stuck("Refresh");
        stuck.setToolTip("Read again");
        QString said = "Reading audits";
        auto* told = new LoadingOutline(&stuck, [&] { return said; });
        stuck.show();
        spin(400);
        said = "Reading audits, 2 of 3";
        spin(450);
        check(told->isVisible(), "a step that moves goes on");
        spin(700);
        check(!told->isVisible() && stuck.text() == "Refresh" && stuck.toolTip().startsWith("Read again\nNo answer"), "a step that stopped moving gives the button back and says why");
        spin(400);
        check(!told->isVisible(), "and does not start again by itself");
        stuck.click();
        spin(150);
        check(told->isVisible(), "until it is asked again");
        said.clear();
        spin(700);
        check(!told->isVisible() && stuck.toolTip().startsWith("Read again\nLast reading: "), "an answer ends it and its duration can be read");
        // Left for longer than the limit while a reading goes on: coming back starts the count again.
        said = "Reading audits";
        spin(300);
        stuck.hide();
        spin(900);
        stuck.show();
        spin(250);
        check(told->isVisible() && !stuck.toolTip().contains("No answer"), "time spent on another tab is not a silence");
        said.clear();
        spin(700);
        // A real reading that starts while a short click is still answered is timed, and stops like any other.
        stuck.click();
        spin(120);
        said = "Reading reports";
        spin(350);
        said.clear();
        spin(700);
        check(stuck.property("pgn_loading_last_ms").toInt() >= 200, "a reading begun during that short answer is timed");
        stuck.click();
        spin(120);
        said = "Reading reports";
        spin(1000);
        check(!told->isVisible() && stuck.toolTip().contains("No answer"), "and it ends when nothing comes");
        LoadingOutline::StalledMs = 120000;
    }
    // An empty list says what comes there, leaves with the first row, and never shows half a sentence.
    {
        QTableWidget list(0, 2);
        auto* hint = new EmptyHint(&list, "Each measurement stays here, to compare settings and computers.");
        list.resize(420, 260);
        list.show();
        spin(50);
        check(hint->isVisible() && hint->testAttribute(Qt::WA_TransparentForMouseEvents) && list.viewport()->rect().contains(hint->geometry()), "an empty list speaks, and keeps its clicks");
        list.setRowCount(1);
        check(!hint->isVisible(), "the sentence leaves with the first row");
        list.setRowCount(0);
        check(hint->isVisible(), "and comes back when the list is empty again");
        list.resize(90, 60);
        spin(50);
        check(!hint->isVisible(), "a list too small keeps its silence");
        list.resize(420, 260);
        spin(50);
        check(hint->isVisible(), "until there is room again");
        QTableWidget blank(20, 2);
        bool empty = true;
        auto* over = new EmptyHint(&blank, "The gaps found appear here.", [&] { return empty; });
        blank.resize(420, 260);
        blank.show();
        spin(50);
        check(over->isVisible(), "blank rows are an empty list too");
        empty = false;
        over->refresh();
        check(!over->isVisible(), "until they hold something");
    }
    // A line of facts loses whole facts where the place is short, never half of one.
    {
        const QString line = QString::fromUtf8("Block 874 \u00b7 23/12/2026 02:28:06 local \u00b7 Computed 30.0 tickets/h \u00b7 Settled, 4 h average 35.1 tickets/h \u00b7 Best merit 35.86");
        FactLine facts;
        facts.resize(2000, 24);
        facts.show();
        facts.setFacts(line, QColor("#ff6474"));
        spin(20);
        check(facts.shownFacts().size() == 5 && facts.toolTip().isEmpty() && facts.text().contains("#ff6474"), "with room, every fact shows");
        const QStringList all = line.split(QString::fromUtf8(" \u00b7 "));
        bool whole = true, rateBeforeHour = false, coloured = true;
        for (int width = 1200; width > 120; width -= 7) {
            facts.resize(width, 24);
            spin(1);
            for (const auto& fact : facts.shownFacts()) whole = whole && all.contains(fact);
            coloured = coloured && facts.text().contains("#ff6474") == (facts.shownFacts().last() == all.last());
            rateBeforeHour = rateBeforeHour || facts.shownFacts() == QStringList{all[0], all[2]};
        }
        check(whole, "no fact is ever cut in the middle");
        check(coloured, "the best merit keeps the colour of its dot when the hour leaves the line");
        check(rateBeforeHour, "the rate stays longer than the hour, which the axis shows too");
        check(facts.toolTip().contains("Best merit 35.86"), "the tooltip keeps the whole line");
        facts.resize(2000, 24);
        spin(20);
        check(facts.shownFacts() == all, "the facts come back with the room");
        facts.setFacts(QString::fromUtf8("Hover the chart or a block \u00b7 Wheel to zoom"));
        check(facts.shownFacts().size() == 2 && !facts.text().contains("<b>"), "a hint is not a block");
        facts.setFacts("<b>No block</b> in this interval");
        check(facts.text().contains("&lt;b&gt;"), "a name is never read as markup");
    }
    // The button that restarts the node: given back when the node answers, at once with the reason when it is refused,
    // never while it starts.
    {
        QWidget node;
        const auto state = [&](const char* key, const char* detail = "") {
            node.setProperty("pgn_core_link_detail", QString(detail));
            node.setProperty("pgn_core_link_state", QString(key));
        };
        struct Button {
            QPushButton owner;
            QStringList ends, words;
            bool failed = false;
        };
        const auto follow = [](Button& button, const QWidget* of, int limitMs) {
            giveBackWhenNodeAnswers(&button.owner, of, [&button](const QString& why, bool failed) { button.ends << why; button.failed = failed; },
                                    [&button](const QString& words) { button.words << words; }, limitMs, 10);
        };
        Button answered, silent, refused, stopped, resumed, orphan;
        state("starting");
        follow(answered, &node, 100);
        spin(300);
        check(answered.ends.isEmpty(), "a node that starts is waited for, beyond the limit of silence");
        state("warming_up");
        spin(300);
        check(answered.ends.isEmpty() && answered.words == QStringList{QString::fromUtf8("Node still starting…")}, "so is a node that loads its blocks, and the button says it once");
        state("ready");
        spin(60);
        check(answered.ends == QStringList{QString()} && !answered.failed, "the button comes back with the node, once, without a message");
        state("rpc_unavailable");
        follow(silent, &node, 200);
        spin(60);
        check(silent.ends.isEmpty() && silent.words == QStringList{QString::fromUtf8("Waiting for the node…")}, "a silent node has its time");
        spin(400);
        check(silent.ends.size() == 1 && silent.ends[0].contains("has not answered"), "then the button comes back and says why, once");
        state("starting");
        follow(refused, &node, 60000);
        spin(60);
        state("rejected", "The node program was not started");
        spin(60);
        check(refused.failed && refused.ends == QStringList{"The node program was not started"}, "a refusal ends the wait at once, with its reason");
        state("stopped", "The disk is full.");
        follow(stopped, &node, 60000);
        spin(100);
        check(stopped.ends == QStringList{"The disk is full."}, "so does a node that stopped");
        giveBackWhenNodeAnswers(&resumed.owner, &node, [&](const QString& why, bool) { resumed.ends << why; }, {}, 60000, 400);
        spin(550);
        state("starting");
        spin(900);
        check(resumed.ends.isEmpty(), "a node that Horizon starts again by itself is not told as stopped");
        // A node that says "starting" for ever never keeps the button for ever.
        Button endless;
        giveBackWhenNodeAnswers(&endless.owner, &node, [&](const QString& why, bool failed) { endless.ends << why; endless.failed = failed; }, {}, 60000, 10, 400);
        spin(150);
        check(endless.ends.isEmpty(), "a slow start has its time");
        spin(450);
        check(endless.ends.size() == 1 && !endless.failed && endless.ends[0].contains("has been starting for"), "then the button comes back and says for how long");
        auto* gone = new QWidget;
        gone->setProperty("pgn_core_link_state", "starting");
        follow(orphan, gone, 60000);
        delete gone;
        spin(60);
        check(orphan.ends == QStringList{QString()}, "a closed wallet keeps no button");
    }
    // The node of this computer: the chat and the tickets say the same thing of it.
    {
        using Is = NodePresence::Is;
        using Link = pgn::wallet::CoreLinkState;
        NodePresence node;
        check(node.observe(Link::Starting, false, 0) == Is::Starting && node.observe(Link::RpcUnavailable, false, 119000) == Is::Starting, "a node may take two minutes to answer");
        check(node.observe(Link::RpcUnavailable, false, 121000) == Is::Silent, "after them it is silent");
        check(node.observe(Link::WarmingUp, false, 122000) == Is::Starting && node.observe(Link::Starting, false, 200000) == Is::Starting, "a node that loads its blocks answers: the wait starts again");
        check(node.observe(Link::Ready, false, 201000) == Is::Answering && node.observe(Link::RpcUnavailable, true, 202000) == Is::Silent, "a node that answered before is silent at once");
        check(node.observe(Link::Stopped, true, 203000) == Is::Absent && node.observe(Link::Rejected, false, 204000) == Is::Absent, "a stopped node is absent");
        check(NodePresence::trouble(Is::Starting, "x").isEmpty() && NodePresence::trouble(Is::Absent, {}) == "The node is not running", "nothing is said while it starts");
        // A read that failed never shows its own words, and one that Horizon ended is no fault.
        const QString ended = "Core RPC read failed (5): Operation canceled";
        check(!NodePresence::plain("Audit: " + ended).contains("RPC") && NodePresence::plain("Audit: " + ended).startsWith("Audit: "), "the words of the program stay out of the screen");
        check(NodePresence::expected(ended) && !NodePresence::expected("Core RPC read failed (4): Operation timed out") && NodePresence::plain("No such block") == "No such block", "an ended read is no fault, a late one is");
        NodePresence::reading = 946;
        check(NodePresence::plain(ended) == QStringLiteral("Your node is still reading the chain \u00b7 block 946") && NodePresence::expected("Core RPC read failed (4): Operation timed out"), "while the chain is read, the height is said");
        NodePresence::reading = -1;
    }
    // The run of 24 Dec 2026: the node said it was up to date at block 961, and 33 more came in 36 seconds.
    {
        ChainCatchUp chain;
        const qint64 hour = 1798127162;
        bool early = false;
        check(!chain.observe(900, hour - 90000, 0, hour), "the first height says nothing");
        for (qint64 height = 901, at = 1000; height <= 994; ++height, at += 1090) early = early || (!chain.observe(height, hour - 40 * (994 - height), at, hour) && height > 902);
        check(!early && chain.reading(), "from the third block to the last, the chain is being read");
        const qint64 last = 1000 + 93 * 1090;
        check(chain.observe(994, hour, last + 15000, hour) && !chain.observe(994, hour, last + 15001, hour), "fifteen seconds after a fresh last block, it is up to date");
        for (int found = 1; found <= 20; ++found) check(!chain.observe(994 + found, hour, last + 15001 + found * 40000, hour), "blocks found one by one never look like a reading");
        ChainCatchUp old;
        old.observe(10, hour - 9000, 0, hour);
        check(old.observe(40, hour - 8000, 1000, hour) && old.observe(40, hour - 8000, 60000, hour) && !old.observe(40, hour - 8000, 61001, hour), "an old last block is waited for a minute");
    }
    // Without a node the tickets say so once, in words, and nothing turns.
    {
        QString trouble = "The node is not running";
        int asked = 0;
        NetworkWorkView alone([&](int, NetworkWorkView::Result done) { ++asked; done(QJsonObject{}, "no connection"); }, [](const QString&, NetworkWorkView::Result) {});
        alone.initialPageReady = [](const QJsonObject&) { return false; };
        alone.nodeTrouble = [&] { return trouble; };
        alone.resize(900, 600);
        alone.show();
        spin(1500);
        auto* refresh = [&] { for (auto* b : alone.findChildren<QPushButton*>()) if (b->findChild<QWidget*>("pgn-loading-outline")) return b; return static_cast<QPushButton*>(nullptr); }();
        const auto says = [&](const QString& words) { for (auto* label : alone.findChildren<QLabel*>()) if (label->text().contains(words)) return true; return false; };
        check(refresh && refresh->text() == "Refresh" && !refresh->findChild<QWidget*>("pgn-loading-outline")->isVisible(), "no animation for an absent node");
        check(says("The node is not running"), "the page says that the node is not running");
        trouble.clear();
        spin(1300);
        check(refresh->text() == QString::fromUtf8("Waiting for the node…"), "a node that starts is awaited");
        alone.initialPageReady = {};
        spin(3000);
        check(asked >= 2 && refresh->text() == "Refresh" && says("cannot be read yet"), "a reading that fails is told once and tried again in silence");
    }
    std::cout << checks << " checks, " << failures << " failure(s)" << std::endl;
    return failures ? 1 : 0;
}
