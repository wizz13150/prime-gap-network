// R28. Real presentation widgets, a local recording and a read-only event tap.
#include "ui/mining_results_view.cpp"
#include "ui/mining_ticket_progress.cpp"
#include "science/mining_results.cpp"
#include "booking/decimal_range.cpp"
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QSettings>
#include <QThreadPool>
#include <iostream>
#include <memory>

using namespace pgn::ui;
int main(int argc,char** argv){
    QApplication app(argc,argv);
    app.setOrganizationName("Isolated");
    app.setApplicationName("Burst");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,QDir::currentPath());
    QThreadPool::globalInstance()->setMaxThreadCount(1);
    if(argc!=2||app.platformName()!="offscreen"||QDir::currentPath()!=QDir::fromNativeSeparators(qEnvironmentVariable("PGN_HORIZON_HOME")))return 2;
    QFile replay("replay.json");
    if(!replay.open(QIODevice::ReadOnly)||replay.size()>4000000)return 3;
    const auto packets=QJsonDocument::fromJson(replay.readAll()).array();
    if(packets.isEmpty())return 4;
    MiningTicketProgress rail;
    rail.resize(1300,160);
    rail.show();
    std::unique_ptr<QWidget> results(createMiningResultsView(QDir::current().filePath("view"),nullptr,true,true));
    results->resize(1400,920);
    results->show();
    rail.bindResultsView(results.get());
    auto* table=dynamic_cast<QTableWidget*>(results->findChild<QObject*>("pgn-results-recent"));
    if(!table)return 5;
    app.processEvents();
    // Exercise two successive batches before the first stagger has elapsed.
    GapFlowModel fast;
    QJsonArray stages;
    for(const auto& item:packets){
        const auto packet=item.toObject();
        rail.present(packet);
        presentMiningTicketData(results.get(),packet);
        app.processEvents();
        fast.observe(packet,"GPU-fixture",10*stages.size());
        QJsonArray pairs,born,visible,fastBorn;
        for(const auto& event:fast.events())fastBorn.append(event.born);
        for(const auto& event:rail.fixtureFlow().events()){
            pairs.append(event.pair);
            born.append(event.born);
        }
        for(int i=0;i<table->rowCount();++i)
            if(auto* cell=table->item(i,0))visible.append(cell->data(Qt::UserRole).toString());
        stages.append(QJsonObject{
            {"received",rail.property("pgn_ticket_flow_received").toInt()},
            {"coalesced",rail.property("pgn_ticket_flow_coalesced").toInt()},
            {"pairs",pairs},{"born",born},{"recent",visible},{"fast",fastBorn},
            {"positions",rail.fixtureFrame().value("positions")},
            {"current",rail.fixtureFrame().value("current")}});
    }
    std::cout<<QJsonDocument(stages).toJson(QJsonDocument::Compact).constData()<<'\n';
}
