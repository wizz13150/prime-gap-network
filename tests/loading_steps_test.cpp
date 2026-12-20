// Every read of tab 02 is told on its button, in order, and the button takes back its own text (Alex, 20 Dec 2026).
#include "ui/network_work_view.h"
#include "ui/panel_style.h"
#include <QApplication>
#include <QElapsedTimer>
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
    auto* button = [&] { for (auto* b : view.findChildren<QPushButton*>()) if (b->text() == "Refresh work") return b; return static_cast<QPushButton*>(nullptr); }();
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
    view.setRosetteCounts({});
    view.setGoldMerits({});
    spin(250);
    check(button->text() == QString::fromUtf8("Opening the graph…") && button->width() >= wide, "then the graph, without the button shrinking in between");
    graph.clear();
    spin(700);
    check(button->text() == "Refresh work" && !outline->isVisible() && button->minimumWidth() <= ownWidth, "at the end the button is Refresh work again");
    shot("4-done");
    graph = "Reading the graph\u2026";
    view.setRosetteStep(QString::fromUtf8("Reading rosettes · 496 of 496"));
    spin(300);
    check(button->text() == "Refresh work", "a later silent reading changes nothing");
    button->click();
    spin(150);
    check(button->text() == QString::fromUtf8("Reading tickets…") && outline->isVisible(), "a click is shown");
    std::exchange(pending, {})(page(true), {});
    spin(60);
    check(outline->isVisible(), "a fast answer is not a flash");
    spin(700);
    check(button->text() == "Refresh work" && !outline->isVisible(), "and ends");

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
    std::cout << checks << " checks, " << failures << " failure(s)" << std::endl;
    return failures ? 1 : 0;
}
