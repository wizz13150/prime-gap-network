// The movements of the Benchmark and of the Diagnostics: passes, checks, samples, new events, and looking closer.
#include "screen_bench.h"
#include "ui/benchmark_pass_steps.h"
#include "ui/diagnostic_capture_view.h"
#include "ui/diagnostic_doctor_view.h"
#include "ui/diagnostic_timeline_view.h"
#include "ui/loading_outline.h"
#include "ui/screen_motion.h"

#include <QDateTime>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <memory>

using namespace bench;
using namespace pgn::diagnostics;
namespace {
void cost(const char* name, const Paints& paints) { std::cout << name << ": " << paints.count << " paintings, " << paints.mean() << " ms, worst " << paints.worst / 1e6 << " ms\n"; }
void rest(const char* name, Paints& paints, QWidget* w)
{
    const auto last = shot(w);
    paints.reset();
    pass(1000);
    check(!paints.count, QString("%1: nothing is painted at rest (%2)").arg(name).arg(paints.count));
    check(shot(w) == last, QString("%1: the last image stays").arg(name));
}

// ---- 28A · the passes of a measurement
void passes()
{
    pgn::ui::BenchmarkPassSteps steps;
    steps.setStyleSheet("background:#061b22;");
    steps.resize(860, steps.height());
    steps.show();
    pass(60);
    const auto empty = shot(&steps);
    steps.begin(6);
    check(!steps.moving(), "28A: a measurement that starts moves nothing by itself");
    pass(40);
    check(shot(&steps) != empty, "28A: the pass that runs is lit");
    steps.add(9.1e9, "9.10 billion/s");
    for (double r : {9.42e9, 9.31e9, 9.38e9}) { steps.add(r, QString::number(r / 1e9, 'f', 2) + " billion/s"); check(steps.moving(), "28A: a pass that ends moves"); }
    steps.hold(180);
    pass(30);
    shot(&steps, "28A-pass-180");
    Paints paints(&steps);
    steps.add(9.35e9, "9.35 billion/s");
    pass(1000);
    check(!steps.moving() && paints.count > 5, "28A: it ends");
    steps.add(9.40e9, "9.40 billion/s");
    pass(1000);
    cost("28A", paints);
    steps.finish(9.38e9, true, "0.4 %");
    steps.hold(330);
    pass(30);
    shot(&steps, "28A-result-330");
    steps.finish(9.38e9, true, "0.4 %");
    pass(1000);
    shot(&steps, "28A-end");
    rest("28A", paints, &steps);
    // The same measurement without any animation gives the same last image.
    const auto end = shot(&steps);
    pgn::ui::BenchmarkPassSteps still;
    still.setStyleSheet(steps.styleSheet());
    still.resize(steps.size());
    Quiet::on = true;
    still.show();
    still.begin(6);
    for (double r : {9.1e9, 9.42e9, 9.31e9, 9.38e9, 9.35e9, 9.40e9}) still.add(r, QString::number(r / 1e9, 'f', 2) + " billion/s");
    still.finish(9.38e9, true, "0.4 %");
    check(!still.moving() && shot(&still) == end, "28A: calm, the last image at once");
    Quiet::on = false;
    steps.stop();
    check(steps.done() == 6, "28A: what was measured stays");
}

Check make(const QString& id, CheckGroup group, CheckState state, const QString& text)
{
    Check c;
    c.id = id; c.group = group; c.state = state; c.title = id; c.evidence = text; c.measuredAt = QDateTime::currentMSecsSinceEpoch();
    return c;
}
QList<Check> run(bool problem)
{
    QList<Check> all;
    const QList<CheckGroup> groups{CheckGroup::System, CheckGroup::Network, CheckGroup::Chain, CheckGroup::Wallet, CheckGroup::Engine, CheckGroup::Tickets, CheckGroup::Gpu, CheckGroup::Updater};
    for (int g = 0; g < groups.size(); ++g) for (int i = 0; i < 3; ++i)
        all << make(QString("T%1-0%2").arg(g).arg(i), groups[g], problem && g == 5 && !i ? CheckState::Problem : CheckState::Ok, problem && g == 5 && !i ? "No ticket is offered." : "Fine.");
    return all;
}

// ---- 29A · a check run
void doctor()
{
    std::unique_ptr<QWidget> view(pgn::ui::createDiagnosticDoctorView());
    view->resize(1180, 900);
    pgn::ui::setDiagnosticDoctorCallbacks(view.get(), [] {}, [] {});
    view->show();
    pass(60);
    auto* ring = view->findChild<QWidget*>("pgn-doctor-ring");
    check(ring, "29A: the ring exists");
    if (!ring) return;
    Paints paints(ring);
    const auto now = QDateTime::currentMSecsSinceEpoch();
    pgn::ui::presentDiagnosticChecks(view.get(), run(false), "Full Node", now - 60000);
    pass(40); paints.reset(); pass(300);
    check(!paints.count, "29A: the first result does not move");
    pgn::ui::presentDiagnosticChecks(view.get(), run(false), "Full Node", now - 30000);
    pass(40); paints.reset(); pass(300);
    check(!paints.count, "29A: the same result, read again by itself, does not move");
    auto* again = view->findChild<QPushButton*>("pgn-doctor-run");
    again->click();
    view->setProperty("pgn_reading", true);
    pass(60);
    shot(view.get(), "29A-running");
    view->setProperty("pgn_reading", false);
    pgn::ui::presentDiagnosticChecks(view.get(), run(true), "Full Node", now);
    check(view->findChild<QLabel*>("pgn-doctor-caption")->text().contains("PROBLEM"), "29A: the words are exact at once: " + view->findChild<QLabel*>("pgn-doctor-caption")->text());
    pass(650);
    shot(view.get(), "29A-filling-650");
    pass(740);
    shot(view.get(), "29A-problem-late");
    pass(700);
    check(paints.count > 20, "29A: a run that was asked fills the ring");
    cost("29A ring", paints);
    shot(view.get(), "29A-end");
    rest("29A", paints, ring);
    const auto end = shot(ring);
    Quiet::on = true;
    pgn::ui::presentDiagnosticChecks(view.get(), run(false), "Full Node", now + 1000);
    pgn::ui::presentDiagnosticChecks(view.get(), run(true), "Full Node", now + 2000);
    check(shot(ring) == end, "29A: calm, the last image at once");
    Quiet::on = false;
}

QJsonObject at(qint64 ms, const QString& kind, const QJsonObject& more = {})
{
    return {{"t", QDateTime::fromMSecsSinceEpoch(ms).toUTC().toString(Qt::ISODateWithMs)}, {"kind", kind}, {"d", more}};
}
// ---- 30A · the recording and the events
void recording()
{
    std::unique_ptr<QWidget> view(pgn::ui::createDiagnosticCaptureView({}, [n = 0]() mutable { ++n; return QJsonObject{{"schema", "T"}, {"text", QString(80 + 60 * (n % 4), 'x')}}; }));
    view->resize(1000, 560);
    view->show();
    pass(60);
    auto* track = dynamic_cast<pgn::ui::screens::SampleTrack*>(view->findChild<QWidget*>("pgn-diagnostics-track"));
    check(track && !track->count(), "30A: an empty track before the recording");
    for (auto* b : view->findChildren<QPushButton*>()) if (b->text() == "Start recording") b->click();
    pass(3300);
    check(track->count() == 4, QString("30A: one line for each sample (%1)").arg(track->count()));
    shot(view.get(), "30A-recording");
    for (auto* b : view->findChildren<QPushButton*>()) if (b->text() == "Stop") b->click();

    pgn::ui::screens::SampleTrack alone(nullptr);
    alone.resize(900, 36);
    alone.show();
    for (int i = 0; i < 40; ++i) alone.add(300 + 90 * (i * 7 % 11));
    pass(600);
    Paints paints(&alone);
    alone.add(900);
    pass(20);
    check(paints.last.boundingRect().width() < 20, QString("30A: only the new line is painted (%1 px)").arg(paints.last.boundingRect().width()));
    pass(600);
    cost("30A sample", paints);
    alone.add(640); alone.hold(90); pass(20);
    shot(&alone, "30A-sample-90");
    pass(600);
    rest("30A sample", paints, &alone);
    for (int i = 0; i < 150; ++i) alone.add(500);
    pass(600);
    shot(&alone, "30A-long");
    Quiet::on = true;
    alone.add(500);
    check(!alone.moving(), "30A: calm, no movement");
    Quiet::on = false;
}

void events()
{
    std::unique_ptr<QWidget> view(pgn::ui::createDiagnosticTimelineView());
    view->resize(1000, 700);
    view->show();
    const auto now = QDateTime::currentMSecsSinceEpoch();
    QJsonArray history{at(now - 6900000, "session_start")};
    for (int i = 0; i < 30; ++i) history.append(at(now - 6800000 + i * 210000, i % 5 ? "chain_height" : "node", i % 5 ? QJsonObject{{"height", 18400 + i}} : QJsonObject{{"host", "b.example"}, {"ok", i % 10 != 0}, {"http_status", 503}}));
    const auto show = [&] { pgn::ui::presentDiagnosticTimeline(view.get(), timeline(history), timelineTracks(history, now), now); };
    show();
    auto* table = view->findChild<QTableWidget*>("pgn-timeline-list");
    auto* mining = view->findChild<QWidget*>("pgn-timeline-track-core");
    pass(60);
    pgn::ui::screens::RowArrival* arrival{};
    for (auto* w : table->viewport()->findChildren<QWidget*>()) if (auto* a = dynamic_cast<pgn::ui::screens::RowArrival*>(w)) arrival = a;
    check(arrival && !arrival->moving(), "30A: the first reading does not move");
    if (!arrival) return;
    show();
    check(!arrival->moving(), "30A: the same events do not move");
    history.append(at(now - 4000, "chain_height", {{"height", 18477}}));
    show();
    check(arrival->sliding() && table->item(0, 2)->text().contains("18") , "30A: a new event opens its row at the top");
    arrival->hold(170);
    pass(30);
    shot(view.get(), "30A-event-170");
    history.append(at(now - 3000, "chain_height", {{"height", 18477}, {"again", true}}));
    show();
    Paints paints(arrival), track(mining);
    pass(2200);
    cost("30A event", paints);
    cost("30A mark", track);
    check(!arrival->moving() && !arrival->isVisible(), "30A: it ends and goes away");
    rest("30A event", paints, view.get());
    check(view->findChild<QLabel*>("pgn-timeline-count")->text().endsWith(" events"), "the plural is a real one");

    // Closer: the wheel over a track, then one click back.
    auto* whole = view->findChild<QPushButton*>("pgn-timeline-whole");
    const auto wide = shot(view.get());
    check(whole && !whole->isEnabled(), "at two hours there is nothing to go back to");
    const auto place = mining->geometry();
    for (int i = 0; i < 6; ++i) {
        QWheelEvent wheel(QPointF(mining->width() * .7, 8), mining->mapToGlobal(QPointF(mining->width() * .7, 8)), {}, {0, 120}, Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(mining, &wheel);
    }
    pass(300);
    check(whole->isEnabled() && mining->geometry() == place, "closer, and nothing moved on the page");
    shot(view.get(), "30A-closer");
    whole->click();
    pass(300);
    check(!whole->isEnabled() && shot(view.get()) == wide, "one click gives the two hours back");
    Quiet::on = true;
    history.append(at(now - 2000, "chain_height", {{"height", 18478}}));
    show();
    check(!arrival->moving(), "30A: calm, no movement");
    Quiet::on = false;
    // One event is one event.
    std::unique_ptr<QWidget> one(pgn::ui::createDiagnosticTimelineView());
    const QJsonArray single{at(now - 5000, "session_start")};
    pgn::ui::presentDiagnosticTimeline(one.get(), timeline(single), timelineTracks(single, now), now);
    check(one->findChild<QLabel*>("pgn-timeline-count")->text() == "1 event", "one event is singular");
}

// ---- The thirty seconds of a measurement, and a trial of the memory search
void seconds()
{
    pgn::ui::screens::SecondsTrack track(30, nullptr);
    track.resize(900, track.height());
    track.show();
    track.begin();
    pass(60);
    Paints paints(&track);
    track.reached(.9);
    check(!track.done(), "a second that is not over is not filled");
    track.reached(1.1);
    check(track.done() == 1 && track.moving(), "a second that ends fills its box");
    pass(20);
    check(paints.last.boundingRect().width() < 80, "only its box is painted");
    pass(500);
    cost("30 seconds", paints);
    track.reached(12.4);
    check(track.done() == 12 && !track.moving(), "several seconds at once are drawn at once");
    pass(40);
    shot(&track, "28A-seconds");
    rest("30 seconds", paints, &track);
    track.stop();
    check(!track.done(), "a measurement that stopped is not shown as a result");
}

// ---- How long the last reading took, on the button, when it fits
void took()
{
    QWidget page;
    auto* column = new QVBoxLayout(&page);
    auto* roomy = new QPushButton("Refresh");
    column->addWidget(roomy);
    auto* row = new QHBoxLayout;
    auto* tight = new QPushButton("Refresh");
    row->addWidget(tight);
    row->addStretch(1);
    column->addLayout(row);
    page.resize(420, 120);
    page.show();
    bool busy = false;
    auto* outline = new pgn::ui::LoadingOutline(roomy, [&] { return busy ? QString("Reading") : QString(); });
    new pgn::ui::LoadingOutline(tight, [&] { return busy ? QString("Reading") : QString(); });
    pass(200);
    const auto roomyAt = roomy->geometry(), tightAt = tight->geometry();
    for (int turn = 0; turn < 2; ++turn) {
        busy = true; pass(700); busy = false; pass(300);
        check(roomy->text().startsWith(QString::fromUtf8("Refresh · 0.")) && roomy->text().count("Refresh") == 1, "the button says how long it took: " + roomy->text());
        check(tight->text() == "Refresh", "without the room, its own words only: " + tight->text());
        check(roomy->geometry() == roomyAt && tight->geometry() == tightAt, "no button changes its width");
    }
    Quiet::on = true;
    busy = true;
    pass(300);
    Paints paints(outline);
    pass(500);
    check(roomy->text() == "Reading" && outline->isVisible() && !paints.count, "calm, the step is written and nothing turns");
    Quiet::on = false;
}
}  // namespace

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    QApplication::setStyle(new Quiet);
    passes();
    doctor();
    recording();
    events();
    seconds();
    took();
    std::cout << (failed ? "FAIL" : "PASS") << std::endl;
    return failed ? 1 : 0;
}
