// Diagnostic tab · the doctor view, offscreen (study of 9 Dec 2026, plan step 3): grey at start, the headline
// follows the checks, the order of causes, an action button only when registered, no path in any text.

#include "ui/diagnostic_doctor_model.h"
#include "ui/diagnostic_doctor_view.h"

#include <QApplication>
#include <QPixmap>
#include <QDateTime>
#include <QEventLoop>
#include <QTimer>
#include <QMap>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPushButton>
#include <QToolButton>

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
Check make(const char* id, CheckGroup group, CheckState state, const QString& evidence, const QString& action = {},
           const QString& dependsOn = {}, const QString& cause = {})
{
    Check c;
    c.id = id;
    c.group = group;
    c.state = state;
    c.title = QStringLiteral("Title of ") + id;
    c.evidence = evidence;
    c.action = action;
    c.dependsOn = dependsOn;
    c.cause = cause;
    c.measuredAt = 1;
    return c;
}
QString text(QWidget* view, const QString& name)
{
    auto* l = view->findChild<QLabel*>(name);
    return l ? l->text() : QStringLiteral("<missing ") + name + '>';
}
QList<Check> healthy()
{
    return {make("SYS-02", CheckGroup::System, CheckState::Ok, "Lowest free space: 80.0 GB."),
            make("NET-02", CheckGroup::Network, CheckState::Ok, "2 node(s) answer."),
            make("CHN-01", CheckGroup::Chain, CheckState::Ok, "PGN Core answers (ready)."),
            make("ENG-03", CheckGroup::Engine, CheckState::Ok, "Computing ticket 301, GPU at 99 %."),
            make("GPU-01", CheckGroup::Gpu, CheckState::Ok, "1 card(s): RTX 3080."),
            make("UPD-01", CheckGroup::Updater, CheckState::Ok, "ui 1.0.40.")};
}
// --png <file>: the Health page with a realistic run, to look at (no hardware, no network).
int picture(const char* file)
{
    std::unique_ptr<QWidget> view(pgn::ui::createDiagnosticDoctorView());
    const QList<Check> run{
        make("SYS-01", CheckGroup::System, CheckState::Ok, "2 s late compared with the nodes (median of 2); watch from 15 s, problem from 120 s."),
        make("SYS-02", CheckGroup::System, CheckState::Ok, "Lowest free space: 184.2 GB on 1 disk(s); watch under 5 GB, problem under 1 GB."),
        make("SYS-04", CheckGroup::System, CheckState::NotMeasured, "Not measured by this version of Horizon yet."),
        make("SYS-06", CheckGroup::System, CheckState::Ok, "Every event was saved."),
        make("NET-01", CheckGroup::Network, CheckState::Ok, "2 of 2 node name(s) found."),
        make("NET-02", CheckGroup::Network, CheckState::Ok, "2 node(s) answer with the expected key and certificate."),
        make("NET-03", CheckGroup::Network, CheckState::Ok, "3 connection(s) to other computers; problem at 0."),
        make("NET-04", CheckGroup::Network, CheckState::NotMeasured, "Not measured by this version of Horizon yet."),
        make("NET-05", CheckGroup::Network, CheckState::Ok, "2 nodes answer on the same chain."),
        make("CHN-01", CheckGroup::Chain, CheckState::Ok, "PGN Core answers (ready)."),
        make("CHN-02", CheckGroup::Chain, CheckState::Ok, "PGN Core follows the expected chain."),
        make("CHN-03", CheckGroup::Chain, CheckState::Ok, "PGN Core is up to date."),
        make("CHN-04", CheckGroup::Chain, CheckState::Ok, "Height 18432, unchanged for 2 min; watch from 45 min."),
        make("WAL-03", CheckGroup::Wallet, CheckState::Problem,
             "The mining identity is not available: no receiving address. Mining waits for it; nothing is lost.", "open_wallet"),
        make("ENG-01", CheckGroup::Engine, CheckState::Ok, "The engine was prepared (ready)."),
        make("ENG-02", CheckGroup::Engine, CheckState::Waiting, "Mining cannot start: waiting for the wallet.", {}, "WAL-03"),
        make("ENG-03", CheckGroup::Engine, CheckState::Waiting, "The engine is not running.", {}, "WAL-03"),
        make("TIX-01", CheckGroup::Tickets, CheckState::Ok, "2 node(s) say they can issue tickets (said by the nodes, not tested)."),
        make("TIX-03", CheckGroup::Tickets, CheckState::NotMeasured, "Not read yet: the miner's reports are read only on request."),
        make("GPU-01", CheckGroup::Gpu, CheckState::Ok, "1 card(s): NVIDIA GeForce RTX 3080."),
        make("GPU-04", CheckGroup::Gpu, CheckState::Watch, "hottest card 83 °C; 1 graphics driver incident(s) in two days, the last at 2026-12-08T21:14:03Z."),
        make("UPD-01", CheckGroup::Updater, CheckState::Ok, "ui 1.0.73, core 1.0.73, gpu 1.0.73, cpu 1.0.73."),
        make("UPD-04", CheckGroup::Updater, CheckState::Ok, "The nodes answer as this version expects.")};
    const QMap<QString, QString> titles{{"SYS-01", "Clock"}, {"SYS-02", "Disk space"}, {"SYS-04", "Memory"}, {"SYS-06", "History saved"}, {"NET-01", "Node names"}, {"NET-02", "Secure connection to the nodes"}, {"NET-03", "Connections to other computers"}, {"NET-04", "Seed node"}, {"NET-05", "Nodes agree"}, {"CHN-01", "PGN Core answers"}, {"CHN-02", "Right chain"}, {"CHN-03", "Up to date"}, {"CHN-04", "The chain moves"}, {"WAL-03", "Mining identity"}, {"ENG-01", "Engine prepared"}, {"ENG-02", "Mining can start"}, {"ENG-03", "Engine computing"}, {"TIX-01", "Tickets offered"}, {"TIX-03", "Reports waiting"}, {"GPU-01", "Graphics cards"}, {"GPU-04", "Card temperature and driver"}, {"UPD-01", "Versions"}, {"UPD-04", "Nodes speak this version"}};
    QList<Check> named;
    for (auto c : run) { c.title = titles.value(c.id, c.title); c.measuredAt = QDateTime::currentMSecsSinceEpoch(); named << c; }
    pgn::ui::setDiagnosticDoctorActions(view.get(), {{"open_wallet", [] {}}});
    pgn::ui::setDiagnosticDoctorCallbacks(view.get(), [] {}, [] {});
    pgn::ui::presentDiagnosticChecks(view.get(), named, "Full Node", QDateTime::currentMSecsSinceEpoch() - 12000);
    view->resize(1180, 1280);
    view->show();
    QApplication::processEvents();
    return view->grab().save(QString::fromLocal8Bit(file)) ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    if (argc == 3 && QByteArray(argv[1]) == "--png") return picture(argv[2]);
    try {
        std::unique_ptr<QWidget> view(pgn::ui::createDiagnosticDoctorView());
        auto* d = view.get();
        need(d->property("pgn_doctor_tone").toString() == "grey" && text(d, "pgn-doctor-title") == "Checking…", "grey at start");
        need(!d->findChild<QPushButton*>("pgn-doctor-primary")->isVisibleTo(d), "no primary button without a problem");
        need(!d->findChild<QPushButton*>("pgn-doctor-run")->isVisibleTo(d), "no run button without a callback");

        // Everything works.
        pgn::ui::presentDiagnosticChecks(d, healthy(), "Full Node", QDateTime::currentMSecsSinceEpoch() - 12000);
        need(d->property("pgn_doctor_tone").toString() == "green", "green");
        need(text(d, "pgn-doctor-title") == "All 6 measured checks passed", text(d, "pgn-doctor-title").toStdString());
        need(text(d, "pgn-doctor-sentence").startsWith("Computing ticket 301"), "what runs, in the green sentence");
        need(text(d, "pgn-doctor-meta").startsWith("6 OK · Full Node · checked 1"), text(d, "pgn-doctor-meta").toStdString());
        need(d->findChild<QWidget*>("pgn-doctor-check-ENG-03") != nullptr, "every check has its row");
        need(!d->findChild<QToolButton*>("pgn-doctor-group-head-system")->isChecked(), "a group where all is OK starts folded");

        // A point to watch: amber.
        auto list = healthy();
        list.insert(1, make("SYS-01", CheckGroup::System, CheckState::Watch, "20 s late compared with the nodes.", "open_date_time"));
        pgn::ui::presentDiagnosticChecks(d, list, "Full Node", 0);
        need(d->property("pgn_doctor_tone").toString() == "amber" && text(d, "pgn-doctor-title") == "Mining works · 1 point to watch", "amber");
        for (auto& each : list) if (each.id == "ENG-03") { each.state = CheckState::NotApplicable; each.evidence = "Mining is off."; }
        pgn::ui::presentDiagnosticChecks(d, list, "Full Node", 0);
        need(text(d, "pgn-doctor-title") == QString::fromUtf8("No problem found · 1 point to watch"), "nothing mines: mining is not said to work");
        list = healthy();
        list.insert(1, make("SYS-01", CheckGroup::System, CheckState::Watch, "20 s late compared with the nodes.", "open_date_time"));
        pgn::ui::presentDiagnosticChecks(d, list, "Full Node", 0);
        // Its group is open: the rows lie on the plate of the opened part, with no darker square of their own.
        d->resize(1180, 1280);
        const auto page = d->grab().toImage();
        auto* late = d->findChild<QWidget*>("pgn-doctor-check-SYS-01");
        need(late && late->width() > 80, "the open row is laid out");
        need(page.pixelColor(late->mapTo(d, QPoint(late->width() - 2, 1))) == QColor("#0a2630"), "a row keeps the background of the opened part");
        need(d->findChild<QToolButton*>("pgn-doctor-group-head-system")->isChecked(), "a group with a point to watch opens");

        // Problems: the first in the order of causes is the title; its action shows only once registered.
        list = healthy();
        list.insert(3, make("WAL-03", CheckGroup::Wallet, CheckState::Problem,
                            "The mining identity is not available: no receiving address. Mining waits for it.", "open_wallet"));
        list.append(make("TIX-01", CheckGroup::Tickets, CheckState::Problem, "No node can issue tickets at the moment (a.example).", {}, {}, "the network"));
        list[4] = make("ENG-03", CheckGroup::Engine, CheckState::Waiting, "The engine is not running.", {}, "WAL-03");
        pgn::ui::presentDiagnosticChecks(d, list, "Full Node", 0);
        need(d->property("pgn_doctor_tone").toString() == "red" && d->property("pgn_doctor_problems").toInt() == 2, "red");
        need(text(d, "pgn-doctor-title") == "The mining identity is not available: no receiving address.", text(d, "pgn-doctor-title").toStdString());
        need(text(d, "pgn-doctor-sentence") == "Mining waits for it.", text(d, "pgn-doctor-sentence").toStdString());
        need(text(d, "pgn-doctor-caption") == "2 PROBLEMS FOUND", text(d, "pgn-doctor-caption").toStdString());
        auto* primary = d->findChild<QPushButton*>("pgn-doctor-primary");
        need(!primary->isVisibleTo(d) && !d->findChild<QPushButton*>("pgn-doctor-action-WAL-03"), "no button for an unregistered action");
        int opened = 0;
        pgn::ui::setDiagnosticDoctorActions(d, {{"open_wallet", [&] { ++opened; }}});
        primary = d->findChild<QPushButton*>("pgn-doctor-primary");
        need(primary->isVisibleTo(d) && primary->text() == "Open the Wallet tab", "the primary button once registered");
        primary->click();
        d->findChild<QPushButton*>("pgn-doctor-action-WAL-03")->click();
        need(opened == 2, "each click calls the action once");
        need(text(d, "pgn-doctor-evidence-ENG-03").contains("Consequence of WAL-03"), "a waiting line says what it waits for");
        need(text(d, "pgn-doctor-strip-value-wallet") == "0 of 1 OK · 1 problem", text(d, "pgn-doctor-strip-value-wallet").toStdString());

        // A card of the strip opens its checks, by the mouse as by the keyboard.
        auto* walletHead = d->findChild<QToolButton*>("pgn-doctor-group-head-wallet");
        auto* card = d->findChild<QWidget*>("pgn-doctor-strip-wallet");
        need(walletHead && card && card->focusPolicy() == Qt::TabFocus, "the card is reachable with Tab");
        walletHead->setChecked(false);
        QKeyEvent space(QEvent::KeyPress, Qt::Key_Space, Qt::NoModifier);
        QApplication::sendEvent(card, &space);
        need(walletHead->isChecked(), "Space opens the group");
        walletHead->setChecked(false);
        const QPointF inside(5, 5);
        QMouseEvent release(QEvent::MouseButtonRelease, inside, card->mapToGlobal(inside), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(card, &release);
        need(walletHead->isChecked(), "a click opens the group");

        // The network's side is said.
        list.removeAt(3);
        pgn::ui::presentDiagnosticChecks(d, list, "Full Node", 0);
        need(text(d, "pgn-doctor-sentence").contains("nothing to change on this computer"), text(d, "pgn-doctor-sentence").toStdString());

        // No path in any text.
        list = healthy();
        list.append(make("ENG-02", CheckGroup::Engine, CheckState::Problem,
                         "Mining cannot start: missing C:\\Users\\someone\\AppData\\Local\\PGN\\worker.exe. Look at /home/someone/pgn/log.txt."));
        pgn::ui::presentDiagnosticChecks(d, list, "Full Node", 0);
        for (auto* l : d->findChildren<QLabel*>()) {
            need(!l->text().contains(":\\") && !l->text().contains("someone") && !l->text().contains("/home/"),
                 "a path in a label: " + l->text().toStdString());
        }
        need(text(d, "pgn-doctor-title").contains("a local folder"), text(d, "pgn-doctor-title").toStdString());

        // The reader's choice to fold a group is kept across runs.
        auto* head = d->findChild<QToolButton*>("pgn-doctor-group-head-engine");
        need(head->isChecked(), "a group with a problem opens");
        head->click();
        pgn::ui::presentDiagnosticChecks(d, list, "Full Node", 0);
        need(!d->findChild<QToolButton*>("pgn-doctor-group-head-engine")->isChecked(), "a folded group stays folded");

        // Callbacks show their buttons.
        int runs = 0;
        pgn::ui::setDiagnosticDoctorCallbacks(d, [&] { ++runs; }, {});
        auto* run = d->findChild<QPushButton*>("pgn-doctor-run");
        need(run->isVisibleTo(d) && !d->findChild<QPushButton*>("pgn-doctor-copy")->isVisibleTo(d), "run shown, copy hidden");
        run->click();
        need(runs == 1, "run again calls once");
        const auto name = run->text();
        d->show();
        d->setProperty("pgn_reading", true);
        wait(250);
        need(run->text() == QStringLiteral("Running checks\u2026") && run->findChild<QWidget*>("pgn-loading-outline")->isVisibleTo(run), "the button tells the checks");
        d->setProperty("pgn_reading", false);
        wait(700);
        need(run->text() == name && !run->findChild<QWidget*>("pgn-loading-outline")->isVisibleTo(run), "then takes back its text");
        d->hide();
        need(!d->findChild<QLabel*>("pgn-doctor-notice")->isVisibleTo(d), "no notice at first");
        pgn::ui::setDiagnosticDoctorNotice(d, "Copied: 812 characters");
        need(d->findChild<QLabel*>("pgn-doctor-notice")->isVisibleTo(d) && text(d, "pgn-doctor-notice") == "Copied: 812 characters", "notice");
        pgn::ui::setDiagnosticDoctorNotice(d, {});
        need(!d->findChild<QLabel*>("pgn-doctor-notice")->isVisibleTo(d), "an empty notice hides");

        // The real checks of an empty report: grey, never green.
        pgn::ui::presentDiagnosticChecks(d, runChecks({}, {}), {}, 0);
        need(d->property("pgn_doctor_tone").toString() == "grey", "an empty report is grey");
    } catch (const std::exception& error) {
        std::cerr << "FAIL diagnostic doctor view after " << checks << " checks: " << error.what() << "\n";
        return 1;
    }
    std::cout << "PASS diagnostic doctor view: " << checks << " checks\n";
    return 0;
}
