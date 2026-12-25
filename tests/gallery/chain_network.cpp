#include "gallery/scene.h"
#include "gallery/chain_chart_fixture.h"
#include "gallery/chain_explorer_fixture.h"
#include "gallery/chain_footer_fixture.h"
#include "gallery/chain_peer_fixture.h"
#include "gallery/chain_work_fixture.h"

#include <QHBoxLayout>
#include <QVBoxLayout>
#include <memory>

namespace gallery {
namespace {
using namespace pgn::ui;

Scene* surface(QWidget* widget, QSize size)
{
    auto* scene = new Scene;
    auto* layout = new QVBoxLayout(scene);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(widget);
    scene->setFixedSize(size);
    return scene;
}

Scene* chainFooter(bool catchingUp)
{
    auto* footer = new ChainFooter;
    footer->setObjectName("gallery-chain-footer");
    footer->setStyleSheet("QWidget#gallery-chain-footer{background:#071820;}");
    auto* scene = surface(footer, {1100, 34});
    const auto tip = QDateTime::currentSecsSinceEpoch() - 190;
    if (catchingUp) {
        footer->read("1212 / 1976", "SYNCING", true, tip);
        scene->play([scene, footer, tip] {
            footer->read("1389 / 1976", "SYNCING", true, tip);
            scene->later(800, [footer, tip] { footer->read("1650 / 1976", "SYNCING", true, tip); });
            scene->later(1600, [footer, tip] { footer->read("1976", "UP TO DATE", false, tip); });
        }, 4100);
    } else {
        footer->read("976", "UP TO DATE", false, tip);
        scene->play([scene, footer, tip] {
            footer->read("976 / 977", "SYNCING", true, tip);
            scene->later(850, [footer, tip] { footer->read("977", "UP TO DATE", false, tip + 180); });
        }, 3300);
    }
    return scene;
}

Scene* explorerArrival()
{
    auto* page = new QWidget;
    const explorer_fixture::ArrivalFixture arrival(*page);
    arrival.list->setStyleSheet(
        "QTableWidget{background:#061b22;alternate-background-color:#082329;color:#e8fffb;}"
        "QHeaderView::section{background:#0a2a30;color:#8fc9c4;padding:5px 8px;}");
    arrival.list->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    arrival.fill(976);
    arrival.next->present("Block 977", "3 searching · 2 in audit · 6 ready");
    auto* scene = surface(page, {560, 330});
    scene->play([arrival] { arrival.come(977, 1); }, ExplorerTable::LightMs + 300);
    return scene;
}

Scene* blockLife(bool live)
{
    auto* view = new BlockLifeView;
    explorer_fixture::dress(*view);
    auto* scene = surface(view, live ? QSize(1100, 330) : QSize(1000, 340));
    if (live) {
        view->observe(explorer_fixture::built());
        scene->play([view] { view->observe(explorer_fixture::liveChanges()); }, 1550);
    } else {
        view->tip = 977;
        view->present(explorer_fixture::sealed(), false);
        view->holdAt(0);
        scene->play([view] { view->replay(); }, BlockLifeView::Whole + 300);
    }
    return scene;
}

Scene* peerMap(int number)
{
    using namespace peer_fixture;
    auto rows = startingRows();
    auto* map = new PeerMapWidget;
    map->setFocusPolicy(Qt::NoFocus);
    auto* scene = surface(map, {700, 400});
    map->setPeers(facts(rows), T0, true);
    switch (number) {
    case 5:
        packetBurst(rows);
        scene->play([map, rows] { map->setPeers(facts(rows), T0 + 5, true); }, 2100);
        break;
    case 6: {
        rows.append(peer(15, true, true, .065, 2, 900, 0, 976));
        auto after = rows;
        after.removeAt(1);
        scene->play([scene, map, rows, after] {
            map->setPeers(facts(rows), T0 + 5, true);
            scene->later(3700, [map, after] { map->setPeers(facts(after), T0 + 10, true); });
        }, 6500);
        break;
    }
    case 7: {
        editPeer(rows, 3, [](auto& p) { p["synced_blocks"] = 977; p["last_block"] = T0 + 3; more(p, true, "block", 458000); });
        editPeer(rows, 4, [](auto& p) { p["synced_blocks"] = 977; more(p, false, "cmpctblock", 45000); });
        auto after = rows;
        editPeer(after, 5, [](auto& p) { p["synced_blocks"] = 977; });
        scene->play([scene, map, rows, after] {
            map->setPeers(facts(rows), T0 + 5, true);
            scene->later(2250, [map, after] { map->setPeers(facts(after), T0 + 10, true); });
        }, 3550);
        break;
    }
    }
    return scene;
}

Scene* ticketTable(int number)
{
    using namespace work_fixture;
    auto node = std::make_shared<Node>(startingWorkPage());
    auto* view = new NetworkWorkView(pageReader(node), noDetail);
    bindRewards(*view, node);
    auto* scene = surface(view, {1040, 680});
    QTimer::singleShot(0, view, [view] { view->rewardsRead(); });
    scene->play([scene, view, node, number] {
        scene->later(250, [view, node, number] {
            if (number == 22) {
                node->paid.insert("44", {1, 0, 2, 0});
                node->waiting.remove("44");
                view->rewardsRead();
                return;
            }
            if (number == 21)
                advanceWorkStages(*node);
            else
                node->tickets.prepend({61, Searching});
            refreshWorkPage(*view);
        });
    }, 2900);
    return scene;
}

Scene* coverage()
{
    auto node = work_fixture::startingWorkPage();
    auto* banner = new CoverageBanner;
    banner->setObjectName("pgn-scientific-coverage");
    auto before = scientificCoveragePresentation(node.page());
    before.countRange(46);
    banner->present(before);
    node.confirmed += 3;
    auto after = scientificCoveragePresentation(node.page());
    after.countRange(49);
    auto* scene = surface(banner, {1060, CoverageBanner::BandHeight});
    // Tickets 32 to 57: 41 and 44 are missing, then 41 is confirmed, with 50 and 52.
    CoverageBanner::Piece piece{32, {}, {}};
    for (int number = 32; number < 58; ++number) {
        const bool was = number < 41 || number == 42 || number == 43 || (number > 44 && number < 49);
        piece.was.append(was);
        piece.now.append(was || number == 41 || number == 50 || number == 52);
    }
    scene->play([banner, after, piece] { banner->tell(piece); banner->present(after); }, CoverageBanner::PieceMs + 400);
    return scene;
}

Scene* networkChart()
{
    auto* chart = new NetworkSeriesChart;
    chart->setUtc(true);
    auto* scene = surface(chart, {1200, 340});
    ChartReadings readings;
    readings.read(*chart);
    ++readings.blocks;
    scene->play([chart, readings] { readings.read(*chart); }, 1900);
    return scene;
}

ExplorerLine* addFact(QHBoxLayout& row, const QString& heading, const QString& value, const QString& note)
{
    auto* card = new ExplorerFact;
    auto* layout = new QVBoxLayout(card);
    layout->setContentsMargins(14, 8, 14, 9);
    layout->setSpacing(1);
    auto* title = new ExplorerLine(heading);
    title->setStyleSheet(WalletCaptionStyle());
    auto* amount = new ExplorerLine(value, true);
    amount->setStyleSheet(explorer_fixture::FactValueStyle);
    auto* detail = new ExplorerLine(note);
    detail->setStyleSheet("font:12px 'Segoe UI';color:#9fc4c4;");
    layout->addWidget(title);
    layout->addWidget(amount);
    layout->addWidget(detail);
    row.addWidget(card, 1);
    return amount;
}

Scene* explorerFacts()
{
    using explorer_fixture::changeFact;
    auto* strip = new QWidget;
    strip->setStyleSheet("QFrame#pgn-explorer-fact{background:#061b22;border:1px solid #17434d;border-radius:8px;}");
    auto* row = new QHBoxLayout(strip);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(10);
    auto* height = addFact(*row, "LATEST BLOCK", "976", "3 min");
    auto* golds = addFact(*row, "GOLD BLOCKS", "976", "one every 10 min");
    auto* issued = addFact(*row, "COINS ISSUED", "100 000 tPGN", "newest: 171.00 tPGN");
    auto* rosettePot = addFact(*row, "ROSETTE POT", "212.40 tPGN", "waiting for the next Gold");
    auto* auditPot = addFact(*row, "AUDIT POT", "84.15 tPGN", "paid every week");
    const auto pour = [](ExplorerLine* amount, const QString& value, bool in, const QColor& color) {
        changeFact(*amount, value, QColor("#ffd700"));
        static_cast<ExplorerFact*>(amount->parentWidget())->pour(in, color);
    };
    auto* scene = surface(strip, {1050, 84});
    scene->play([=] {
        const QColor gold("#ffd700"), blue("#70badb");
        changeFact(*height, "977", gold);
        changeFact(*golds, "977", gold);
        changeFact(*issued, "100 171 tPGN", gold);
        pour(rosettePot, "0.00 tPGN", false, gold);
        pour(auditPot, "0.00 tPGN", false, blue);
        scene->later(1900, [=] {
            changeFact(*height, "978", gold);
            changeFact(*golds, "978", gold);
            changeFact(*issued, "100 342 tPGN", gold);
            pour(rosettePot, "8.45 tPGN", true, gold);
            pour(auditPot, "3.25 tPGN", true, blue);
        });
    }, 4000);
    return scene;
}

Scene* meritScale()
{
    auto* scale = new MeritScale;
    scale->present(28, 29.541, 31.02);
    auto* scene = surface(scale, {640, 74});
    scene->play([scale] { scale->climb(); }, 1800);
    return scene;
}
}  // namespace

Scene* chainNetworkScene(int number)
{
    switch (number) {
    case 1: return chainFooter(false);
    case 2: return explorerArrival();
    case 3: return blockLife(false);
    case 4: return blockLife(true);
    case 5:
    case 6:
    case 7: return peerMap(number);
    case 13: return chainFooter(true);
    case 21:
    case 22:
    case 23: return ticketTable(number);
    case 24: return coverage();
    case 25: return networkChart();
    case 41: return explorerFacts();
    case 42: return meritScale();
    default: return nullptr;
    }
}

}  // namespace gallery
