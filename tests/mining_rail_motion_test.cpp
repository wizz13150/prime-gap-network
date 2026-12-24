// 16A, 17A and 19A on the real rail and the real tables. Invented packets: nothing mines, nothing is read from a network.
#include "motion_bench.h"
#include "ui/mining_results_view.h"
#include "ui/mining_ticket_progress.h"
#include <QJsonArray>
#include <QJsonObject>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QVBoxLayout>

using namespace bench;
using namespace pgn::ui;
namespace {
const QString ticket(64, 'a'), request(64, 'f');
QJsonObject reference(int slot, const QString& id)
{ return {{"request", QString(64, slot ? '2' : '1')}, {"audit_id", id}, {"slot", slot}, {"attempt", 0}, {"commitment", QString(64, '7')}}; }
QJsonObject pair(int gap, const char* merit, int at)
{
    const auto lower = QString("1606964616570799%1").arg(10001 + 2 * at);
    return {{"gap", gap}, {"merit", merit}, {"lower_prime", lower}, {"upper_prime", lower}};
}
}  // namespace

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    app.setStyle(new Quiet);
    QStandardPaths::setTestModeEnabled(true);
    QTemporaryDir home;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, home.path());
    QWidget page;
    page.setStyleSheet("QWidget{background:#02131a;color:#e7fff7} QTableWidget{alternate-background-color:#04191f}");
    auto* box = new QVBoxLayout(&page);
    auto* canvas = new QWidget(&page);
    canvas->setFixedHeight(120);
    auto* rail = new MiningTicketProgress(&page);
    auto* results = createMiningResultsView(home.path(), &page);
    box->addWidget(canvas); box->addWidget(rail); box->addWidget(results, 1);
    rail->bindSourceCanvas(canvas);
    rail->bindResultsView(results);
    page.resize(1280, 760);
    canvas->setProperty("pgn_card_layout", QJsonArray{QJsonObject{{"id", "GPU-fixture"}, {"visible", true}, {"rect", QJsonArray{500, 5, 260, 100}}}});

    QJsonArray best, recent;
    for (int i = 0; i < 40; ++i) best.append(pair(1290 - 6 * i, i < 3 ? "28.1" : i < 8 ? "27.2" : "25.9", 100 + i));
    recent = best;
    int positions = 700;
    QString passed;
    const auto frame = [&] {
        const QJsonObject statistics{{"count_total", 40}, {"merit_band_counts", QJsonObject{{"26", 5}}}};
        const QJsonObject scope{{"statistics", statistics}, {"best", best}, {"recent", recent}};
        const QJsonObject cycle{{"schema", "PGN_MINING_CYCLE_VIEW_V1"}, {"request_id", request}, {"ticket_number", "4127"}, {"search_positions", "1800"}, {"active_index", 2},
            {"audits", QJsonArray{QJsonObject{{"state", "committed"}, {"positions", "500"}, {"audit_ref", reference(0, QString(64, '3'))}},
                                  QJsonObject{{"state", "committed"}, {"positions", "500"}, {"audit_ref", reference(1, QString(64, '4'))}}}}};
        return QJsonObject{{"schema", "PGN_HORIZON_MINING_VIEW_V1"}, {"ticket_id", ticket}, {"request_id", request}, {"title", "Ticket 4127"}, {"bits", 68}, {"minimum_gap", 954},
            {"genesis", QString(64, '9')}, {"start", "160696461657079910000"}, {"end", "160696461657079990000"}, {"target_merit", 28.3}, {"phase", "Searching"}, {"work_role", "search"},
            {"source_device", "GPU-fixture"}, {"positions_total", "1800"}, {"positions", QString::number(positions)}, {"speed_rate", 1e12}, {"eta_rate", 10.},
            {"scopes", QJsonObject{{"ticket", scope}}}, {"audit_service", QJsonObject{{"cycle", cycle}}}};
    };
    const auto send = [&](const QJsonObject& packet) { presentMiningTicketData(results, packet); rail->present(packet); };
    std::function<void(QJsonObject, QString)> answer;
    QJsonArray asked;
    rail->bindAuditLookup([&](const QJsonArray& requests, auto done) { asked = requests; answer = done; });
    int stage = 0;
    rail->bindTicketLookup([&](const QString& id, auto done) {
        QJsonObject state;
        if (stage >= 1) state.insert("reports", QJsonArray{QJsonObject{{"request_id", id}, {"block", QString(64, 'd')}, {"report_root", QString(64, 'e')}}});
        if (stage >= 2) state.insert("audits", QJsonArray{QJsonObject{{"request_id", id}, {"audited", true}, {"details_root", QString(64, '9')}}});
        done(state, {});
    });
    page.show();
    pass(60);
    best.insert(0, pair(1300, "28.60", 1)); recent.prepend(best.first());
    send(frame());
    pass(300);
    const auto sheetOf = [&] { return static_cast<GoldFound*>(page.findChild<QWidget*>("pgn-gold-found")); };
    check(!sheetOf(), "a Gold of the first reading was announced");

    // 17A. The verdicts: the first answer is what was already there, the next one is news.
    const auto verdicts = [&](const char* first, const char* second) {
        QJsonArray rows;
        for (int slot = 0; slot < 2; ++slot)
            rows.append(QJsonObject{{"request_id", QString(64, slot ? '2' : '1')}, {"jobs", QJsonArray{QJsonObject{{"slot", slot}, {"attempt", 0}, {"commitment", QString(64, '7')}, {"state", slot ? second : first}}}}});
        return QJsonObject{{"audits", rows}};
    };
    const auto strip = [&](bool keep = true) { const auto all = shot(rail); if (keep) shots.append(all.copy(0, 62, all.width(), 50)); return all; };
    for (int i = 0; i < 40 && !answer; ++i) pass(50);
    check(bool(answer), "the rail asked for no verdict");
    if (!answer) return 1;
    std::exchange(answer, {})(verdicts("committed", "committed"), {});
    pass(300); strip();
    for (int i = 0; i < 160 && !answer; ++i) pass(50);
    if (answer) std::exchange(answer, {})(verdicts("passed", "committed"), {});
    pass(120); strip();
    pass(160); strip();
    pass(800); strip();
    const auto cursor = [&] { return rail->property("pgn_ticket_track").toJsonObject().value("cursor_x").toDouble(); };
    const double before = cursor();
    positions = 1200; send(frame());
    pass(40);
    check(cursor() > before + 50, "the measurement itself was delayed");
    strip(); pass(120); strip(); pass(400); strip();
    sheet("17A");

    // 16A. A Gold found by this computer.
    best.insert(0, pair(1322, "28.455", 5)); best.removeAt(1); best.insert(0, pair(1300, "28.60", 1));
    recent.prepend(pair(1322, "28.455", 5));
    send(frame());
    auto* gold = sheetOf();
    check(gold && gold->clock().moving(), "a Gold was not announced");
    if (!gold) return 1;
    check(gold->words() == "Gold found · merit 28.455", "wrong words: " + gold->words());
    send(frame());
    check(gold->words().startsWith("Gold found"), "the same Gold was counted twice");
    for (const int at : {500, 1300, 2300, 3100, 3700}) { gold->clock().hold(at); pass(40); shot(&page, true); }
    gold->clock().finish();
    pass(40);
    sheet("16A");
    // Two at once: one gesture.
    best.insert(0, pair(1340, "28.80", 6)); best.insert(0, pair(1350, "29.05", 7));
    recent.prepend(pair(1340, "28.80", 6)); recent.prepend(pair(1350, "29.05", 7));
    Paints paints(gold), scene(page.findChild<QWidget*>("pgn-card-gap-flow")), tracks(rail);
    send(frame());
    check(gold->words() == "2 Golds found · best merit 29.050", "wrong words: " + gold->words());
    pass(4700);
    std::cout << "16A one image " << paints.mean() << " ms (worst " << paints.worst / 1e6 << "), " << paints.count + paints.whole << " images" << std::endl;
    std::cout << "    the flow of the rail " << (scene.total + scene.wide) / 1e6 / std::max(1, scene.count + scene.whole) << " ms, the rail "
              << (tracks.total + tracks.wide) / 1e6 / std::max(1, tracks.count + tracks.whole) << " ms" << std::endl;
    check(!gold->isVisible(), "the sheet of the Gold stayed");
    Quiet::on = true;
    best.insert(0, pair(1360, "29.2", 8)); recent.prepend(best.first());
    send(frame());
    check(!gold->clock().moving(), "a Gold moved although animations are off");
    Quiet::on = false;

    // 19A. The report: ready, in a block, audited.
    const auto end = [&] { const auto all = shot(&page); shots.append(all.copy(all.width() - 460, rail->y() - 6, 460, 100)); };
    end();
    auto ready = frame();
    ready.insert("phase", "Report ready");
    send(ready);
    pass(700); end();
    stage = 1;
    pass(2100); end();
    stage = 2;
    for (int i = 0; i < 80 && !rail->property("pgn_ticket_landing_audited").toBool(); ++i) pass(50);
    pass(230); end(); pass(500); end(); pass(1500); end(); pass(1300); end();
    sheet("19A");
    pass(9000);  // the last finds leave the rail
    Paints rest(rail), over(page.findChild<QWidget*>("pgn-card-gap-flow"));
    pass(1000);
    std::cout << "at rest: rail " << rest.count + rest.whole << ", flow " << over.count + over.whole << " paintings in a second" << std::endl;
    std::cout << (failed ? "FAILED" : "PASS") << " mining rail motion" << std::endl;
    return failed ? 1 : 0;
}
