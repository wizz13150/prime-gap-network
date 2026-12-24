// The tabs walked by a person: real clicks and keys on what is visible, one picture for each step. Tab 01 (results), 02,
// 04, 05 and Social with the "Restart node" button. Everything is invented here: no node, no wallet, no card, no network.
// Usage: pgn-tabs-walk [folder for the pictures]
#include "diagnostics/timeline.h"
#include "social/social_leaderboard.h"
#include "ui/diagnostic_capture_view.h"
#include "ui/diagnostic_doctor_view.h"
#include "ui/diagnostic_timeline_view.h"
#include "ui/engine_tools_view.h"
#include "ui/mining_results_view.h"
#include "ui/network_work_view.h"
#include "ui/render/horizon_workspace_style.h"
#include "ui/restart_node_button.h"
#include "ui/social_view.h"
#include "wallet_human.h"
#include <QHelpEvent>
#include <QMainWindow>
#include <QSplitter>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QToolTip>
#include <QTreeWidget>
using namespace human;
using namespace pgn::ui;

namespace {
int failures = 0;
void check(bool good, const std::string& what)
{
    ++checks;
    if (good) return;
    ++failures;
    std::cout << "LACKS " << what << std::endl;
}
void part(const char* name, const std::function<void()>& play)
{
    const auto before = checks;
    try { play(); } catch (const std::exception& fault) { ++failures; std::cout << "LACKS " << name << ": " << fault.what() << std::endl; }
    for (int i = 0; i < 3 && QApplication::activeModalWidget(); ++i) { QApplication::activeModalWidget()->close(); settle(); }
    QToolTip::hideText();
    std::cout << "PART " << name << ": " << checks - before << " checks" << std::endl;
}
// The pointer rests on a place: the bubble a person would read.
QString bubble(QWidget* place, QPoint at)
{
    QToolTip::hideText();
    settle(20);
    QHelpEvent rest(QEvent::ToolTip, at, place->mapToGlobal(at));
    QApplication::sendEvent(place, &rest);
    settle(60);
    return QToolTip::isVisible() ? QToolTip::text() : QString();
}
QString hex(quint64 seed) { return QString::fromLatin1(QCryptographicHash::hash(QByteArray::number(seed), QCryptographicHash::Sha256).toHex()); }
const auto own = QString("tpgn1qpppppppppppppppppppppppppppppppp7vnf67");
QString miner(int n) { return "0014" + hex(900 + n).left(40); }

// 260 open tickets of 130 miners, then 140 finished ones: more than one page, as on a busy network.
struct Work {
    QJsonArray leases, reports, audits;
    qint64 now = QDateTime::currentSecsSinceEpoch();
    Work()
    {
        for (int n = 0; n < 400; ++n) {
            const int number = 4000 - n;
            const auto id = hex(number), root = hex(number + 100000);
            QJsonObject lease{{"request", id}, {"ticket_request", id}, {"audit_request", hex(number + 200000)}, {"ticket_number", QString::number(number)},
                              {"start", "14850" + QString::number(number) + "250000000000"}, {"end", "14850" + QString::number(number) + "500000000000"},
                              {"miner_script", miner(n % 130)}, {"reward_script", miner(n % 130)}, {"state", "assigned"}, {"issued_time", now - 60 - n * 7}, {"issued", 870}};
            if (n >= 260) {
                const int stage = n % 4;
                lease.insert("state", "reported");
                lease.insert("report_root", root);
                lease.insert("reported_time", now - 30);
                const auto state = stage == 0 ? "assigned" : stage == 1 ? "committed" : "passed";
                QJsonObject report{{"request_id", id}, {"report_root", root}, {"commitment_height", 874}, {"commitment_block", hex(874)}};
                if (stage >= 2) { report.insert("block", hex(875)); report.insert("height", 875); }
                reports.append(report);
                audits.append(QJsonObject{{"request_id", id}, {"audited", stage >= 2},
                                          {"jobs", QJsonArray{QJsonObject{{"slot", 0}, {"attempt", 0}, {"state", state}, {"actor", miner(3)}},
                                                              QJsonObject{{"slot", 1}, {"attempt", 0}, {"state", state}, {"actor", miner(4)}}}}});
            }
            leases.append(lease);
        }
    }
    QJsonObject page(int from, int count, const QString& only = {}) const
    {
        QJsonArray rows, told, checked;
        QSet<QString> ids;
        for (int n = from; n < leases.size() && rows.size() < count; ++n) {
            const auto lease = leases[n].toObject();
            if (!only.isEmpty() && lease.value("request").toString() != only) continue;
            rows.append(lease);
            ids << lease.value("request").toString();
        }
        for (const auto& r : reports) if (ids.contains(r.toObject().value("request_id").toString())) told.append(r);
        for (const auto& a : audits) if (ids.contains(a.toObject().value("request_id").toString())) checked.append(a);
        return {{"genesis", QString(64, 'a')}, {"bestblockhash", hex(876)}, {"height", 876}, {"active_lease_count", int(leases.size())},
                {"leases", rows}, {"reports", told}, {"audits", checked}};
    }
};
}

int main(int argc, char** argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QTemporaryDir home;
    qputenv("PGN_HORIZON_HOME", home.path().toUtf8());
    QApplication app(argc, argv);
    QCoreApplication::setOrganizationName("PGN tabs walk");
    QCoreApplication::setApplicationName("PGN tabs walk");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, home.path());
    QFont::insertSubstitution("monospace", "Consolas");  // the offscreen screen has no "monospace": its replacement cannot be read
    app.setFont(QFont("Segoe UI", 9));
    app.setStyleSheet("QMainWindow,QWidget{background:#010b10;color:#c9eee7;}" + HorizonWorkspaceControlStyle());
    if (argc > 1) { folder = QString::fromLocal8Bit(argv[1]); QDir().mkpath(folder); }
    QMainWindow window;
    auto* tabs = new QTabWidget;
    window.setCentralWidget(tabs);
    window.resize(1600, 900);

    Work work;
    bool answers = true;
    QString trouble;
    auto* tickets = new NetworkWorkView(
        [&](int from, NetworkWorkView::Result done) { answers ? done(work.page(from, 100), {}) : done({}, "Core RPC timed out"); },
        [&](const QString& id, NetworkWorkView::Result done) { answers ? done(work.page(0, 1, id), {}) : done({}, "Core RPC timed out"); });
    tickets->setMiningIdentity(QString(64, 'a'), own);
    tickets->nodeTrouble = [&] { return trouble; };
    auto* results = createMiningResultsView(home.path(), nullptr, true, true, {});
    auto* benchmark = createBenchmarkView(home.path());
    auto* diagnosis = new QTabWidget;
    auto* health = createDiagnosticDoctorView();
    auto* timeline = createDiagnosticTimelineView();
    auto* capture = createDiagnosticCaptureView({}, [] { return QJsonObject{}; });
    diagnosis->addTab(health, "Health");
    diagnosis->addTab(timeline, "Timeline");
    diagnosis->addTab(capture, "Advanced tools");
    auto* social = new SocialView(home.path() + "/drafts");
    tabs->addTab(results, "PGN Mining");
    tabs->addTab(tickets, "PGN tickets");
    tabs->addTab(benchmark, "Benchmark");
    tabs->addTab(diagnosis, "Diagnostics");
    tabs->addTab(social, "Social");
    window.show();
    window.activateWindow();
    settle(200);

    part("01 results, first start", [&] {
        tab(window, "PGN Mining");
        picture(window, "01-first-start");
    });

    part("02 a ticket from the table", [&] {
        tab(window, "PGN tickets");
        settle(400);
        auto* table = see<QTableWidget>(window, "pgn-network-ticket-table");
        auto* fields = see<QTreeWidget>(window, "pgn-network-ticket-evidence");
        check(table->rowCount() == 100, "a full page of tickets");
        picture(window, "02-tickets");
        int turquoise = -1, grey = -1;
        for (int row = 0; row < table->rowCount(); ++row) {
            if (turquoise < 0 && table->item(row, 4)->text() == "Searching") turquoise = row;
            if (grey < 0 && table->item(row, 4)->text() == "Reserved") grey = row;
        }
        check(grey >= 0, "a ticket that waits its turn is grey");
        if (grey >= 0) {
            check(bubble(table->viewport(), table->visualItemRect(table->item(grey, 4)).center()).contains("older ticket"), "the grey one says why");
        }
        // The last page holds the oldest open tickets and the finished ones.
        auto* pager = tickets->findChild<QWidget*>("pgn-work-pager");
        need(pager, "pager");
        static_cast<TablePager*>(pager)->onPage(1);
        settle(300);
        for (int row = 0; row < table->rowCount(); ++row) if (turquoise < 0 && table->item(row, 4)->text() == "Searching") turquoise = row;
        check(turquoise >= 0, "the oldest open ticket of a miner is turquoise");
        if (turquoise >= 0) {
            table->scrollToItem(table->item(turquoise, 4));
            settle();
            check(bubble(table->viewport(), table->visualItemRect(table->item(turquoise, 4)).center()) == "Its miner's oldest open ticket: most likely being computed.", "the deduction is told as one");
            picture(window, "02-deduced-bubble");
            QToolTip::hideText();
        }
        static_cast<TablePager*>(pager)->onPage(3);
        settle(300);
        int settled = -1;
        for (int row = 0; row < table->rowCount() && settled < 0; ++row) if (table->item(row, 4)->text() == "Passed") settled = row;
        need(settled >= 0, "a finished ticket");
        table->scrollToItem(table->item(settled, 0));
        settle();
        clickAt(table->viewport(), table->visualItemRect(table->item(settled, 0)).center());
        settle(200);
        picture(window, "02-evidence-as-opened");
        auto* sides = qobject_cast<QSplitter*>(fields->parentWidget());
        need(sides, "the evidence is beside the table");
        const auto whole = [&](const char* when) {
            const auto metrics = fields->fontMetrics();
            int proofs = 0;
            for (QTreeWidgetItemIterator at(fields); *at; ++at) {
                const auto place = fields->visualItemRect(*at);
                if (!isProofValue((*at)->text(1)) || place.isEmpty()) continue;
                ++proofs;
                const auto lines = metrics.boundingRect(QRect(0, 0, fields->columnWidth(1) - 8, 100000), Qt::TextWordWrap, EvidenceValueDelegate::breakable((*at)->text(1))).height();
                check(place.height() >= lines, std::string(when) + ": " + (*at)->text(0).toStdString() + " is cut");
            }
            check(proofs >= 5, std::string(when) + ": the proofs are there");
            check(!fields->horizontalScrollBar()->maximum(), std::string(when) + ": nothing goes beyond the right edge");
            for (int n = 0; n < fields->topLevelItemCount(); ++n) {
                auto* item = fields->topLevelItem(n);
                const auto lines = QFontMetrics(item->font(0)).boundingRect(QRect(0, 0, fields->columnWidth(0) - fields->indentation() - 8, 100000), Qt::TextWordWrap, item->text(0)).height();
                check(fields->visualItemRect(item).height() >= lines, std::string(when) + ": the name " + item->text(0).toStdString() + " is cut");
            }
        };
        for (const auto& [name, left, right] : {std::tuple("wide", 700, 860), std::tuple("narrow", 1400, 100)}) {
            sides->setSizes({left, right});
            settle(200);
            whole(name);
            picture(window, QString("02-evidence-") + name);
            fields->verticalScrollBar()->setValue(fields->verticalScrollBar()->maximum() / 2);
            picture(window, QString("02-evidence-") + name + "-below");
            fields->verticalScrollBar()->setValue(0);
        }
        sides->setSizes({850, 420});
        for (QTreeWidgetItemIterator at(fields); *at; ++at) if ((*at)->text(0) == "Audit confirming block") {
            fields->scrollToItem(*at);
            settle();
            clickAt(fields->viewport(), fields->visualItemRect(*at).center() + QPoint(180, 0));
            fields->setCurrentItem(*at, 1);
            fields->setFocus();  // what a real click does: these clicks do not pass the focus from the inner area to its table
            press(Qt::Key_C, Qt::ControlModifier);
            check(QApplication::clipboard()->text() == hex(875), "Ctrl+C takes the exact block");
        }
        table->setFocus();
        press(Qt::Key_Escape);
        settle(100);
        check(!fields->topLevelItemCount(), "Esc closes the evidence");
    });

    part("02 a wrong number, a small window, no node", [&] {
        auto* search = [&] { for (auto* e : tickets->findChildren<QLineEdit*>()) if (e->isVisible() && e->placeholderText().contains("icket")) return e; return static_cast<QLineEdit*>(nullptr); }();
        need(search, "the search field");
        click(search);
        type("99999");
        settle(400);
        picture(window, "02-wrong-number");
        search->clear();
        settle(300);
        window.resize(1100, 700);
        settle(300);
        picture(window, "02-small-window");
        answers = false;
        trouble = "The node does not answer, trying again";
        for (auto* b : tickets->findChildren<QPushButton*>()) if (b->isVisible() && b->text() == "Refresh") { click(b); break; }
        settle(1800);
        picture(window, "02-no-node");
        const auto refresh = [&] { for (auto* b : tickets->findChildren<QPushButton*>("pgn-work-refresh")) if (b->isVisible()) return click(b); };
        const auto* summary = see<QLabel>(window, "pgn-work-summary");
        check(summary->text().contains("does not answer"), "Refresh without a node says that the node does not answer");
        trouble.clear();
        refresh();
        settle(1800);
        check(summary->text().contains("Last tickets known"), "a reading that failed says that the tickets on the screen are the last known");
        answers = true;
        refresh();
        settle(1800);
        check(summary->text().contains("400 tickets"), "the count is back with the node, even when no ticket changed");
        window.resize(1600, 900);
        settle(300);
    });

    part("04 benchmark without a card", [&] {
        tab(window, "Benchmark");
        settle(200);
        picture(window, "04-benchmark");
        for (auto* bar : benchmark->findChildren<QTabBar*>()) for (int i = 1; i < bar->count(); ++i) {
            if (!bar->isVisible()) continue;
            clickAt(bar, bar->tabRect(i).center());
            settle(150);
            picture(window, "04-benchmark-" + QString::number(i));
        }
    });

    part("05 health, timeline, tools", [&] {
        using namespace pgn::diagnostics;
        tab(window, "Diagnostics");
        settle(150);
        picture(window, "05-health-before-a-reading");
        tab(window, "Timeline");
        const auto now = QDateTime::currentMSecsSinceEpoch();
        const auto at = [](qint64 ms, const char* kind, QJsonObject d = {}) {
            return QJsonObject{{"t", QDateTime::fromMSecsSinceEpoch(ms).toUTC().toString(Qt::ISODateWithMs)}, {"n", ms}, {"kind", kind}, {"d", d}};
        };
        QJsonObject huge{{"own_gateway", "failed"}};
        for (int n = 0; n < 60; ++n) huge.insert(QString("fact_%1").arg(n, 2, 10, QLatin1Char('0')), QString("A long explanation of one thing. ").repeated(6));
        const QJsonArray history{at(now - 5400000, "session_start"), at(now - 3000000, "node", {{"host", "b.example"}, {"ok", false}, {"http_status", 503}}),
                                 at(now - 1800000, "interface_wait", {{"longest_ms", 2400}, {"times", 2}, {"after_open_s", 60}}),
                                 at(now - 900000, "own_gateway", {{"own_gateway", "waiting_for_core"}, {"own_gateway_exit", QJsonObject{{"code", 1}, {"crashed", false}, {"quick_exits", 1}, {"retry_in_ms", 2500}}}, {"previous_lasted_s", 29}}),
                                 at(now - 60000, "own_gateway", huge), at(now - 10000, "heartbeat")};
        presentDiagnosticTimeline(timeline, pgn::diagnostics::timeline(history), timelineTracks(history, now), now);
        settle(150);
        auto* list = see<QTableWidget>(window, "pgn-timeline-list");
        picture(window, "05-timeline");
        const auto tip = bubble(list->viewport(), list->visualItemRect(list->item(0, 2)).center());
        check(tip.count('\n') <= 26 && tip.contains("Ctrl+C"), "a huge record has a bubble of a reasonable height, which says how to read the rest");
        picture(window, "05-timeline-huge-bubble");
        const auto small = bubble(list->viewport(), list->visualItemRect(list->item(1, 2)).center());
        check(small.contains("\"code\": 1") && !small.contains("Ctrl+C"), "a short record is whole in its bubble");
        picture(window, "05-timeline-short-bubble");
        QToolTip::hideText();
        clickAt(list->viewport(), list->visualItemRect(list->item(0, 2)).center());
        list->setFocus();  // as above
        press(Qt::Key_C, Qt::ControlModifier);
        check(QApplication::clipboard()->text().contains("in the ZIP report"), "the copy tells what it leaves out");
        click(window, "pgn-timeline-search");
        type("gateway");
        settle(100);
        picture(window, "05-timeline-search");
        see<QLineEdit>(window, "pgn-timeline-search")->clear();
        auto* nodes = see(window, "pgn-timeline-track-nodes");
        clickAt(nodes, QPoint(int(nodes->width() * (1. - 3000000. / 7200000 + .5 / 48)), 8));
        settle(100);
        picture(window, "05-timeline-moment");
        int seen = 0;
        for (int row = 0; row < list->rowCount(); ++row) seen += !list->isRowHidden(row);
        check(seen == 1, "a click on the red mark keeps what happened then");
        tab(window, "Advanced tools");
        settle(150);
        picture(window, "05-tools");
    });

    part("Social without a node", [&] {
        tab(window, "Social");
        for (const auto& [state, name] : {std::pair(SocialView::NodeState::Starting, "starting"), std::pair(SocialView::NodeState::Silent, "silent"), std::pair(SocialView::NodeState::Absent, "absent")}) {
            social->setNodeState(state, state == SocialView::NodeState::Absent ? "The disk is full." : "");
            settle(200);
            picture(window, QString("social-chat-") + name);
        }
        social->selectSection(pgn::social::Section::Miners);
        settle(200);
        picture(window, "social-leaderboard");
    });

    part("Restart node: refused, stopped, silent, slow, back", [&] {
        QWidget node;
        const auto state = [&](const char* key, const char* detail = "") {
            node.setProperty("pgn_core_link_detail", QString(detail));
            node.setProperty("pgn_core_link_state", QString(key));
        };
        QWidget menu(&window);  // in the window: a separate one would be hidden by it in the pictures
        menu.setGeometry(200, 300, 300, 60);
        auto* button = new QPushButton("Restart node", &menu);
        button->setGeometry(20, 14, 260, 32);
        menu.show();
        menu.raise();
        const auto start = [&](int silence, int longest) {
            button->setEnabled(false);
            button->setText(QString::fromUtf8("Restarting node…"));
            followRestartedNode(button, &window, &node, {}, silence, 20, longest);
        };
        // A box blocks this program as it blocks a person: read and closed from a timer.
        QString box;
        const auto readBox = [&](const QString& name) {
            box.clear();
            auto* reader = new QTimer(&window);
            QObject::connect(reader, &QTimer::timeout, &window, [&, reader, name] {
                auto* open = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
                if (!open) return;
                reader->stop();
                reader->deleteLater();
                box = open->text();
                picture(window, name);
                open->accept();
            });
            reader->start(30);
        };
        state("starting");
        start(60000, 60000);
        settle(100);
        check(!button->isEnabled() && button->text().contains("still starting"), "the button says that the node still starts");
        picture(window, "restart-starting");
        readBox("restart-refused");
        state("rejected", "The node program changed since Horizon opened, so it was not started. Close Horizon and open it again.");
        settle(300);
        check(button->isEnabled() && box.contains("Close Horizon and open it again"), "a refusal is told at once and gives the button back");
        readBox("restart-stopped");
        state("stopped", "The disk is full. The node starts again by itself once 1 GB is free; your wallet is safe.");
        start(60000, 60000);
        settle(300);
        check(button->isEnabled() && box.contains("disk is full"), "so does a stop");
        readBox("restart-silent");
        state("rpc_unavailable");
        start(200, 60000);
        settle(100);
        check(!button->isEnabled() && button->text().contains("Waiting"), "a silent node is waited for");
        settle(500);
        check(button->isEnabled() && box.contains("has not answered"), "then the silence is told");
        box.clear();
        state("warming_up");
        start(60000, 400);
        settle(700);
        check(button->isEnabled() && button->text() == "Restart node" && button->toolTip().contains("has been starting for"), "a node that starts for ever gives the button back");
        check(!QApplication::activeModalWidget(), "and nothing jumps in front of the person");
        check(bubble(button, button->rect().center()).contains("goes on by itself"), "the bubble says for how long");
        picture(window, "restart-slow-bubble");
        QToolTip::hideText();
        start(60000, 60000);
        state("ready");
        settle(200);
        check(button->isEnabled() && button->toolTip().isEmpty() && !QApplication::activeModalWidget(), "a node that is back is not commented");
    });

    std::cout << (failures ? "FAIL " : "PASS ") << checks << " checks, " << failures << " missing, " << clicks << " clicks, " << keys << " keys, " << pictures << " pictures" << std::endl;
    return failures ? 1 : 0;
}
