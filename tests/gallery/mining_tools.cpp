#include "gallery/scene.h"
#include "gallery/mining_card_fixture.h"
#include "gallery/mining_rail_fixture.h"
#include "gallery/mining_tables_fixture.h"
#include "gallery/tools_fixture.h"

#include <QDir>
#include <QFileInfo>
#include <QPushButton>
#include <QSettings>
#include <QVBoxLayout>
#include <memory>

namespace gallery {
namespace {

using namespace fixtures;
using namespace pgn::ui;

QString miningRoot()
{
    return QFileInfo(QSettings().fileName()).absoluteDir().filePath("mining-fixtures");
}

QVBoxLayout* column(Scene& scene)
{
    auto* box = new QVBoxLayout(&scene);
    box->setContentsMargins(0, 0, 0, 0);
    return box;
}

Scene* cardScene(int number)
{
    auto* scene = new Scene;
    scene->setMinimumSize(980, 150);
    auto* box = column(*scene);
    auto* booking = new pgn::booking::BookingModel(miningRoot(), scene);
    auto* canvas = miningCanvas(*scene, *box, *booking);
    const auto clock = std::make_shared<qint64>();
    const auto card = [canvas, clock](std::optional<double> scale) { cardMeasurement(canvas, *clock, scale); };
    if (number == 14) {
        card(1.);
        scene->play([scene, card] { scene->later(220, [card] { card(.55); }); }, 1250);
    } else {
        card({});
        scene->play([scene, canvas, card] {
            startupStep(canvas, 0, "CORE · GATEWAY");
            scene->later(550, [canvas] { startupStep(canvas, 1, "NETWORK"); });
            scene->later(1100, [canvas] { startupStep(canvas, 2, "TICKET"); });
            scene->later(1650, [canvas] { startupStep(canvas, 3, "GPU"); });
            scene->later(2200, [canvas, card] { card(1.); startupStep(canvas, 4, ""); });
        }, 3900);
    }
    return scene;
}

Scene* railScene(int number)
{
    auto* scene = new Scene;
    scene->setMinimumSize(1280, 640);
    auto* box = column(*scene);
    auto* booking = new pgn::booking::BookingModel(miningRoot(), scene);
    auto* canvas = miningCanvas(*scene, *box, *booking);
    qint64 clock = 0;
    cardMeasurement(canvas, clock, 1.);
    const auto fixture = miningRail(*scene, canvas, *box, miningRoot());
    auto best = railBest(), recent = best;
    best.prepend(railPair(1300, "28.60", 1));
    recent.prepend(best.first());
    fixture.present(railPacket(best, recent, 700));

    switch (number) {
    case 16: {
        const auto gold = railPair(1322, "28.455", 5);
        best.insert(1, gold);
        recent.prepend(gold);
        const auto update = railPacket(best, recent, 700);
        scene->play([scene, fixture, update] {
            scene->later(240, [fixture, update] { fixture.present(update); });
        }, GoldFound::All + 650);
        break;
    }
    case 17: {
        const auto verdict = [rail = fixture.rail](const char* first, const char* second) {
            rail->bindAuditLookup([first, second](const QJsonArray&, auto done) { done(railVerdicts(first, second), {}); });
        };
        verdict("committed", "committed");
        const auto progress = railPacket(best, recent, 1200);
        scene->play([scene, fixture, verdict, progress] {
            scene->later(450, [verdict] { verdict("passed", "committed"); });
            scene->later(1450, [verdict] { verdict("passed", "passed"); });
            scene->later(2400, [fixture, progress] { fixture.present(progress); });
        }, 3400);
        break;
    }
    case 19: {
        auto ready = railPacket(best, recent, 700);
        ready.insert("phase", "Report ready");
        const auto stage = std::make_shared<int>(0);
        fixture.rail->bindTicketLookup([stage](const QString& id, auto done) { done(railReport(id, *stage), {}); });
        scene->play([scene, fixture, ready, stage] {
            scene->later(240, [fixture, ready] { fixture.present(ready); });
            scene->later(1000, [stage] { *stage = 1; });
            scene->later(3300, [stage] { *stage = 2; });
        }, 8000);
        break;
    }
    }
    return scene;
}

QJsonObject resultsWithCounters(const QList<Pair>& best, const QList<Pair>& recent, const QString& ticket,
                               const QJsonObject& counts, int increase)
{
    auto packet = tablePacket(best, recent, ticket, "mining", increase);
    auto scopes = packet.value("scopes").toObject();
    auto scope = counts;
    const auto rows = scopes.value("ticket").toObject();
    auto statistics = rows.value("statistics").toObject();
    statistics.insert("rosette_counts", counts.value("statistics").toObject().value("rosette_counts"));
    scope.insert("statistics", statistics);
    scope.insert("best", rows.value("best"));
    scope.insert("recent", rows.value("recent"));
    scopes.insert("ticket", scope);
    packet.insert("scopes", scopes);
    return packet;
}

Scene* resultsScene(int number)
{
    auto* scene = new Scene;
    scene->setMinimumSize(1220, 605);
    auto* view = createMiningResultsView(miningRoot(), scene);
    column(*scene)->addWidget(view);
    const QString ticket(64, 'b');
    auto best = tableBest(), recent = best;
    if (number == 18) {
        presentMiningTicketData(view, tablePacket(best, recent, ticket));
        best.insert(4, {1477, "28.9", 7});
        recent.prepend({1477, "28.9", 7});
        const auto update = tablePacket(best, recent, ticket, "mining", 1);
        scene->play([scene, view, update] {
            scene->later(220, [view, update] { presentMiningTicketData(view, update); });
        }, 1800);
    } else {
        view->findChild<QPushButton*>("pgn-summary-ticket")->click();
        presentMiningTicketData(view, resultsWithCounters(best, recent, ticket, summaryScope(29, 1, 9, 1500), 0));
        const auto update = resultsWithCounters(best, recent, ticket, summaryScope(30, 2, 9, 1500), 40);
        scene->play([scene, view, update] {
            scene->later(240, [view, update] { presentMiningTicketData(view, update); });
        }, 2000);
    }
    return scene;
}

Scene* benchmarkScene()
{
    auto* scene = new Scene;
    auto* steps = new BenchmarkPassSteps(scene);
    steps->setMinimumWidth(860);
    column(*scene)->addWidget(steps);
    scene->play([scene, steps] {
        steps->begin(int(passRates.size()));
        for (int i = 0; i < int(passRates.size()); ++i)
            scene->later(450 + 870 * i, [steps, i] { addPass(*steps, passRates[i]); });
        scene->later(5680, [steps] { steps->finish(9.38e9, true, "0.4 %"); });
    }, 6800);
    return scene;
}

Scene* checksScene()
{
    auto* scene = new Scene;
    auto* view = createDiagnosticDoctorView(scene);
    view->setMinimumSize(1040, 650);
    column(*scene)->addWidget(view);
    const auto now = QDateTime::currentMSecsSinceEpoch();
    presentDiagnosticChecks(view, diagnosticChecks(false), "Full Node", now - 60000);
    setDiagnosticDoctorCallbacks(view, [scene, view, now] {
        view->setProperty("pgn_reading", true);
        scene->later(550, [view, now] {
            view->setProperty("pgn_reading", false);
            presentDiagnosticChecks(view, diagnosticChecks(true), "Full Node", now);
        });
    }, {});
    scene->play([view] { view->findChild<QPushButton*>("pgn-doctor-run")->click(); }, 2800);
    return scene;
}

Scene* recordingScene()
{
    auto* scene = new Scene;
    auto* box = column(*scene);
    auto* capture = diagnosticRecording(scene);
    auto* save = capture->findChild<QPushButton*>("pgn-diagnostics-save");
    QObject::disconnect(save, nullptr, capture, nullptr);
    save->hide();
    capture->findChild<QWidget*>("pgn-diagnostics-storage")->hide();
    box->addWidget(capture);
    auto* timeline = createDiagnosticTimelineView(scene);
    timeline->setMinimumSize(1000, 460);
    box->addWidget(timeline);
    const auto now = QDateTime::currentMSecsSinceEpoch();
    auto history = diagnosticHistory(now);
    presentEvents(timeline, history, now);
    history.append(diagnosticEvent(now - 4000, "chain_height", {{"height", 18477}}));
    scene->play([scene, capture, timeline, now, history] {
        if (auto* timer = capture->findChild<QTimer*>(QString(), Qt::FindDirectChildrenOnly))
            timer->setInterval(1000 * scene->speedFactor());
        capture->findChild<QPushButton*>("pgn-diagnostics-start")->click();
        scene->later(1600, [timeline, now, history] { presentEvents(timeline, history, now); });
        scene->later(3300, [capture] { capture->findChild<QPushButton*>("pgn-diagnostics-stop")->click(); });
    }, 4200);
    return scene;
}

Scene* recordScene()
{
    auto* scene = new Scene;
    scene->setMinimumSize(640, 44);
    auto* title = recordTitle(*scene);
    title->present(oneRecord, false);
    title->present(RecordTitle::Nothing, false);
    scene->play([scene, title] { scene->later(200, [title] { title->present(oneRecord, true); }); }, 2400);
    return scene;
}

}  // namespace

Scene* miningToolsScene(int number)
{
    switch (number) {
    case 14: case 15: return cardScene(number);
    case 16: case 17: case 19: return railScene(number);
    case 18: case 20: return resultsScene(number);
    case 28: return benchmarkScene();
    case 29: return checksScene();
    case 30: return recordingScene();
    case 48: return recordScene();
    default: return nullptr;
    }
}

}  // namespace gallery
