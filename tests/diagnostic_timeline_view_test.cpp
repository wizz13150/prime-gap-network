// Diagnostic tab · the timeline page, offscreen (study of 9 Dec 2026, plan step 4): the tracks, the list, the
// filter, the empty state, the refresh callback.

#include "diagnostics/timeline.h"
#include "ui/diagnostic_timeline_view.h"

#include <QApplication>
#include <QComboBox>
#include <QDateTime>
#include <QEventLoop>
#include <QTimer>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QPushButton>
#include <QTableWidget>

#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>

using namespace pgn::diagnostics;

namespace {
void wait(int ms)
{
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}
int checks = 0;
void need(bool ok, const std::string& why)
{
    ++checks;
    if (!ok) throw std::runtime_error(why);
}
QJsonObject at(qint64 ms, const char* kind, const QJsonObject& d = {})
{
    return {{"t", QDateTime::fromMSecsSinceEpoch(ms).toUTC().toString(Qt::ISODateWithMs)}, {"kind", kind}, {"d", d}};
}
int visibleRows(QTableWidget* table)
{
    int n = 0;
    for (int row = 0; row < table->rowCount(); ++row) n += !table->isRowHidden(row);
    return n;
}
} // namespace

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    try {
        std::unique_ptr<QWidget> view(pgn::ui::createDiagnosticTimelineView());
        view->resize(1000, 700);
        view->show();
        auto* table = view->findChild<QTableWidget*>("pgn-timeline-list");
        auto* empty = view->findChild<QLabel*>("pgn-timeline-empty");
        auto* filter = view->findChild<QComboBox*>("pgn-timeline-filter");
        need(table && empty && filter, "parts exist");
        for (const char* name : {"pgn-timeline-track-core", "pgn-timeline-track-mining", "pgn-timeline-track-nodes"})
            need(view->findChild<QWidget*>(name), name);

        const auto now = QDateTime::currentMSecsSinceEpoch();
        pgn::ui::presentDiagnosticTimeline(view.get(), {}, timelineTracks({}, now), now);
        need(empty->isVisible() && !table->isVisible(), "empty state");

        const QJsonArray history{at(now - 600000, "session_start"), at(now - 590000, "heartbeat"),
                                 at(now - 500000, "node", {{"host", "b.example"}, {"ok", false}, {"http_status", 503}}),
                                 at(now - 400000, "chain_height", {{"height", 18433}}),
                                 at(now - 300000, "mining_request_refused", {{"by", "device card"}, {"reason", "no receiving address"}}),
                                 at(now - 200000, "peer_seen", {{"peer", "203.0.113.99"}}),
                                 at(now - 10000, "heartbeat")};
        pgn::ui::presentDiagnosticTimeline(view.get(), timeline(history), timelineTracks(history, now), now);
        need(!empty->isVisible() && table->isVisible() && table->rowCount() == 5, "five events, no heartbeat");
        need(table->item(0, 2)->text().startsWith("peer_seen") && !table->item(0, 2)->text().contains("203.0.113.99"), "unknown kind, cleaned");
        need(table->item(1, 2)->text().startsWith("Mining ON was refused"), "newest first");
        need(table->item(1, 1)->text() == "Engine and mining", "group name");

        filter->setCurrentIndex(1);  // problems and points to watch
        need(visibleRows(table) == 2, "problems only: the refusal and the node");
        filter->setCurrentIndex(filter->findData(int(CheckGroup::Chain)));
        need(visibleRows(table) == 1 && !table->isRowHidden(2), "chain only");
        filter->setCurrentIndex(0);
        need(visibleRows(table) == 5, "all again");
        need(view->findChild<QLabel*>("pgn-timeline-count")->text() == "5 of 5 event(s)", "count");

        const auto nodes = view->findChild<QWidget*>("pgn-timeline-track-nodes")->property("pgn_timeline_slices").value<QList<int>>();
        need(nodes.size() == 48 && nodes.last() == 2, "the failing node is red up to now");
        need(nodes.first() == -1, "two hours ago Horizon was not observing");

        int refreshes = 0;
        pgn::ui::setDiagnosticTimelineRefresh(view.get(), [&] { ++refreshes; });
        view->findChild<QPushButton*>("pgn-timeline-refresh")->click();
        need(refreshes == 1, "refresh");
        auto* button = view->findChild<QPushButton*>("pgn-timeline-refresh");
        const auto name = button->text();
        view->setProperty("pgn_reading", true);
        wait(250);
        need(button->text() == QStringLiteral("Reading events\u2026") && button->findChild<QWidget*>("pgn-loading-outline")->isVisible(), "the button tells the reading");
        view->setProperty("pgn_reading", false);
        wait(700);
        need(button->text() == name && !button->findChild<QWidget*>("pgn-loading-outline")->isVisible(), "then takes back its text");
    } catch (const std::exception& error) {
        std::cerr << "FAIL diagnostic timeline view: " << error.what() << " (after " << checks << " checks)\n";
        return 1;
    }
    std::cout << "PASS diagnostic timeline view: " << checks << " checks\n";
    return 0;
}
