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
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QClipboard>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMouseEvent>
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
        auto* empty = view->findChild<QLabel*>("pgn-empty-hint");
        auto* filter = view->findChild<QComboBox*>("pgn-timeline-filter");
        need(table && empty && filter, "parts exist");
        for (const char* name : {"pgn-timeline-track-core", "pgn-timeline-track-mining", "pgn-timeline-track-nodes"})
            need(view->findChild<QWidget*>(name), name);

        const auto now = QDateTime::currentMSecsSinceEpoch();
        pgn::ui::presentDiagnosticTimeline(view.get(), {}, timelineTracks({}, now), now);
        need(empty->isVisible() && !table->rowCount(), "empty state");

        const QJsonArray history{at(now - 600000, "session_start"), at(now - 590000, "heartbeat"),
                                 at(now - 500000, "node", {{"host", "b.example"}, {"ok", false}, {"http_status", 503}}),
                                 at(now - 400000, "chain_height", {{"height", 18433}}),
                                 at(now - 300000, "mining_request_refused", {{"by", "device card"}, {"reason", "no receiving address"}, {"asked_from", "tray_menu"}, {"cards", QJsonArray{}}, {"last_exit", R"({"code":1,"crashed":false,"utc":"x"})"}}),
                                 at(now - 200000, "peer_seen", {{"peer", "203.0.113.99"}}),
                                 at(now - 10000, "heartbeat")};
        pgn::ui::presentDiagnosticTimeline(view.get(), timeline(history), timelineTracks(history, now), now);
        need(!empty->isVisible() && table->isVisible() && table->rowCount() == 5, "five events, no heartbeat");
        need(table->item(0, 2)->text().startsWith("Peer seen") && !table->item(0, 2)->text().contains("203.0.113.99"), "unknown kind, cleaned");
        need(table->item(1, 2)->text().startsWith("Mining ON was refused"), "newest first");
        need(table->item(1, 1)->text() == "Engine and mining", "group name");

        filter->setCurrentIndex(1);  // problems and points to watch
        need(visibleRows(table) == 2, "problems only: the refusal and the node");
        filter->setCurrentIndex(filter->findData(int(CheckGroup::Chain)));
        need(visibleRows(table) == 1 && !table->isRowHidden(2), "chain only");
        filter->setCurrentIndex(0);
        need(visibleRows(table) == 5, "all again");
        need(view->findChild<QLabel*>("pgn-timeline-count")->text() == "5 events", "count");

        // The facts are words; the exact record is in the tooltip and in the copy.
        need(table->item(1, 2)->text().endsWith("\nasked from: tray menu \u00b7 last exit (code: 1 \u00b7 crashed: no)") && !table->item(1, 2)->text().contains('{'), "readable facts, none said twice");
        // The exit of this node's gateway, exactly as Horizon records it: words, no code left (24 Dec 2026).
        {
            std::unique_ptr<QWidget> own(pgn::ui::createDiagnosticTimelineView());
            const QJsonObject exit{{"code", 1}, {"crashed", false}, {"quick_exits", 1}, {"retry_in_ms", 2500}, {"utc", "2026-12-23T23:41:56Z"}};
            const QJsonArray record{at(now - 20000, "own_gateway", {{"own_gateway", "waiting_for_core"}, {"own_gateway_exit", exit}, {"previous_lasted_s", 29}})};
            pgn::ui::presentDiagnosticTimeline(own.get(), timeline(record), timelineTracks(record, now), now);
            auto* rows = own->findChild<QTableWidget*>("pgn-timeline-list");
            need(rows && rows->rowCount() == 1, "the gateway event");
            const auto told = rows->item(0, 2)->text();
            need(!told.contains('{') && !told.contains('_') && !told.contains('"'), "no code in what the gateway event says");
            need(told == QString::fromUtf8("This node's gateway: waiting for core\nown gateway exit (code: 1 \u00b7 crashed: no \u00b7 quick exits: 1 \u00b7 retry in: 2.5 s) \u00b7 before that: 29 s"), "the exit is told in words");
            // A height already told is not told again, and a measure carries its unit (26 Dec 2026).
            const QJsonArray plain{at(now - 30000, "chain_height", {{"height", 1259}}),
                                   at(now - 20000, "gpu", {{"device", "RTX 4070"}, {"percent", 100}, {"power_watts", 185.1}, {"state", "busy"}, {"temperature_c", 63}})};
            pgn::ui::presentDiagnosticTimeline(own.get(), timeline(plain), timelineTracks(plain, now), now);
            need(rows->rowCount() == 2 && !rows->item(1, 2)->text().contains("height: 1259"), "a height is told once");
            need(rows->item(0, 2)->text().contains(QString::fromUtf8("power: 185 W")) && rows->item(0, 2)->text().contains(QString::fromUtf8("temperature: 63 \u00b0C")), "a measure carries its unit");
            // A long record is told in words too, and stays a whole record.
            const QJsonObject failed{{"failed_to_start", true}, {"reason", QString("The program did not start. ").repeated(20)}, {"quick_exits", 3}};
            const QJsonArray wordy{at(now - 20000, "own_gateway", {{"own_gateway", "failed"}, {"own_gateway_exit", failed}})};
            pgn::ui::presentDiagnosticTimeline(own.get(), timeline(wordy), timelineTracks(wordy, now), now);
            need(rows->rowCount() == 1 && !rows->item(0, 2)->text().contains('{') && rows->item(0, 2)->text().contains("failed to start: yes"), "a long record is words too");
            need(rows->item(0, 2)->toolTip().contains("\"failed_to_start\": true"), "its tooltip has one fact a line");
            // A huge record: a tooltip that fits a screen, which says that something is missing and how to read it.
            QJsonObject huge;
            for (int n = 0; n < 60; ++n) huge.insert(QStringLiteral("fact_%1").arg(n, 2, 10, QLatin1Char('0')), QString("A long explanation of one thing. ").repeated(6));
            const QJsonArray big{at(now - 20000, "own_gateway", huge)};
            pgn::ui::presentDiagnosticTimeline(own.get(), timeline(big), timelineTracks(big, now), now);
            const auto tip = rows->item(0, 2)->toolTip();
            qsizetype widest = 0;
            for (const auto& line : tip.split('\n')) widest = std::max(widest, line.size());
            need(tip.count('\n') <= 26 && widest <= 110, "a tooltip is never higher or wider than a screen");
            need(tip.contains("in the ZIP report") && tip.contains("Ctrl+C"), "it says what the record leaves out, and how to read whole the facts cut to its width");
            rows->selectRow(0);
            QKeyEvent take(QEvent::KeyPress, Qt::Key_C, Qt::ControlModifier);
            QApplication::sendEvent(rows, &take);
            need(QApplication::clipboard()->text().contains("fact_15") && QApplication::clipboard()->text().contains("in the ZIP report"), "the copy has all the facts, and tells those that were left out");
            // Seconds are told as a duration; a number is left out only when the sentence gives that very number.
            const QJsonArray slow{at(now - 20000, "interface_wait", {{"longest_ms", 2400}, {"times", 2}, {"after_open_s", 90}})};
            pgn::ui::presentDiagnosticTimeline(own.get(), timeline(slow), timelineTracks(slow, now), now);
            const auto waited = rows->item(0, 2)->text().section('\n', 1);
            need(waited == QString::fromUtf8("after open: 2 min \u00b7 times: 2"), "a wait of the window: its hour and its count, the longest is in the sentence");
            // A duration is left out only when the sentence gives that very one, and short ones keep their tenth.
            const auto late = [&](double slept, double by) {
                const QJsonArray woken{at(now - 20000, "resumed_from_sleep", {{"late_s", by}, {"slept_s", slept}})};
                pgn::ui::presentDiagnosticTimeline(own.get(), timeline(woken), timelineTracks(woken, now), now);
                return rows->item(0, 2)->text().section('\n', 1);
            };
            need(late(12, 2) == "late: 2 s", "2 s is not told by 12 s");
            need(late(7500, 300) == "late: 5 min", "5 min is not told by 2 h 5 min");
            need(late(12, 2.7) == "late: 2.7 s", "a short duration keeps its tenth");
            need(late(12, 12).isEmpty(), "the same duration is not said twice");
            // Many short facts: the lines beyond the height are counted.
            QJsonObject many;
            for (int n = 0; n < 60; ++n) many.insert(QStringLiteral("fact_%1").arg(n, 2, 10, QLatin1Char('0')), n);
            const QJsonArray high{at(now - 20000, "own_gateway", many)};
            pgn::ui::presentDiagnosticTimeline(own.get(), timeline(high), timelineTracks(high, now), now);
            const auto tall = rows->item(0, 2)->toolTip();
            need(tall.count('\n') == 26 && tall.contains("38 more lines") && tall.contains("Ctrl+C"), "a tooltip that stops says how many lines are left, and how to read them");
        }
        auto* search = view->findChild<QLineEdit*>("pgn-timeline-search");
        need(search, "search");
        search->setText("refused address");
        need(visibleRows(table) == 1 && !table->isRowHidden(1), "every word is looked for, in the sentence and its facts");
        search->setText("nothing like this");
        need(visibleRows(table) == 0 && empty->isVisible() && empty->text().contains("Clear the search"), "no result says what to do");
        search->clear();
        need(visibleRows(table) == 5 && !empty->isVisible(), "all back");

        // A click on a track: what happened at that moment; a second click, or the button, shows everything again.
        auto* mining = view->findChild<QWidget*>("pgn-timeline-track-mining");
        auto* moment = view->findChild<QPushButton*>("pgn-timeline-moment");
        need(moment && !moment->isVisible(), "no moment chosen");
        const auto press = [&](qint64 ms) {
            const QPointF at(mining->width() * (1. - double(now - ms) / (2 * 3600 * 1000)), 8);
            QMouseEvent event(QEvent::MouseButtonPress, at, mining->mapToGlobal(at), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(mining, &event);
        };
        press(now - 400000);
        need(moment->isVisible() && visibleRows(table) == 2 && !table->isRowHidden(2) && !table->isRowHidden(3), "only that moment, and why the nodes are red then");
        pgn::ui::presentDiagnosticTimeline(view.get(), timeline(history), timelineTracks(history, now + 1000), now + 1000);
        need(moment->isVisible() && visibleRows(table) == 2 && !table->isRowHidden(2) && !table->isRowHidden(3), "a new reading keeps the moment, and why the nodes are red then");
        moment->click();
        need(!moment->isVisible() && visibleRows(table) == 5, "every moment again");
        // No event of its own there, but the node was still red: the event that made it red is shown.
        press(now - 5000);
        need(visibleRows(table) == 1 && !table->isRowHidden(3), "a red slice shows why it is red");
        moment->click();
        press(now - 100 * 60000);
        need(visibleRows(table) == 0 && empty->text().contains("not observing at that moment"), "a quiet moment says so");
        press(now - 100 * 60000);
        need(visibleRows(table) == 5, "a second click lets go");
        table->selectRow(1);
        QKeyEvent copy(QEvent::KeyPress, Qt::Key_C, Qt::ControlModifier);
        QApplication::sendEvent(table, &copy);
        need(QApplication::clipboard()->text().contains("Mining ON was refused") && QApplication::clipboard()->text().contains("no receiving address"), "Ctrl+C takes the whole line");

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
