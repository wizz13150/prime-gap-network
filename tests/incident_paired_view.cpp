// R19. These events are observations only. No relay, device or process.
#include "ui/mining_canvas.h"
#include "ui/render/mining_status_button.h"
#include "ui/mining_ticket_progress.cpp"
#include "ui/mining_control_binding.h"
#include "ui/horizon_light_mining_view.h"
#include "ui/mining_startup_status.h"
#include "engine/local_runtime_client.h"
#include "mining/gap_rate_window.h"
#include <QApplication>
#include <QSaveFile>
#include <QSettings>
#include <iostream>
#include <stdexcept>

namespace pgn::app { bool computerOffline(){return false;} }
namespace pgn::ui { void presentBenchmarkResources(QWidget*,const FrontierResourceTelemetrySnapshot&){} }
namespace pgn::diagnostics { void recordEvent(QString,QJsonObject){} }

/* PACKET */
/* GAPS */
namespace {
const QString gpu="GPU-aaaaaaaa-aaaa-aaaa-aaaa-aaaaaaaaaaaa";
const QString other="GPU-bbbbbbbb-bbbb-bbbb-bbbb-bbbbbbbbbbbb";
struct Host{QString computer="Orchid",gpu;};
struct Signals {
    QString linkName;
    bool wanted=true,lost=false;
    bool requested()const{return wanted;}
    bool reconnecting()const{return lost;}
    bool stopping()const{return false;}
    bool draining()const{return false;}
    bool canDrain()const{return false;}
    bool restarting()const{return false;}
    bool preparing()const{return false;}
    bool running()const{return wanted&&!lost;}
    void setNextEnvironment(const QProcessEnvironment&){}
    std::function<void()> onStarted,onMessage,onStopping;
    std::function<void(int)> onReconnecting;
    std::function<void(const QJsonObject&)> onObservation;
};
struct UnusedCardWorkers {
    void rememberAttached(const QString&) { throw std::logic_error("paired selection reached the local workers"); }
    QString start(const QString&,int) { throw std::logic_error("paired selection started a local worker"); }
};
struct NoFirstStart{
    bool pending()const{return false;}
    bool due(qint64)const{return false;}
};

QJsonObject simulate(bool firstTelemetry){
    // A feed that is already running holds its latest sample for a new subscriber.
    Signals input;
    QJsonObject sample;
    auto observe=[&](int positions){
        sample={{"ticket_id",QString(64,'a')},{"request_id",QString(64,'b')},
            {"phase","computing"},{"work_role","search"},{"ticket_number","82"},
            {"start","150000000000000000000"},{"end","150000000000000001000"},
            {"positions",QString::number(positions)},{"positions_total","1000"},
            {"speed_rate",6000.},{"compute_time_ns","2000000000"}};
        if(input.onObservation)input.onObservation(sample);
    };
    if(firstTelemetry)observe(250);
    QWidget window;
    auto* canvas=pgn::ui::createMiningCanvas(&window);
    pgn::ui::configureMiningDashboard(canvas);
    canvas->resize(1380,900);
    auto* pgn=new MiningStatusButton("Mining",&window);
    pgn->resize(240,38);
    auto* ticketProgressRail=new pgn::ui::MiningTicketProgress;
    std::unique_ptr<QWidget> hold(ticketProgressRail);
    ticketProgressRail->resize(1360,120);
    ticketProgressRail->bindSourceCanvas(canvas);
    auto* status=new QLabel(&window);
    auto* testnetSummary=new QLabel(&window);
    const auto state=QDir::currentPath();
    const QString installedGenesis(64,'f');
    const auto paired=std::make_shared<Host>(Host{"Orchid",gpu});
    auto* benchmark=&window;
    auto* lightWorker=&input;
    /* DESK */
    };
    int commands=0;
    const bool cardWorkersLive=!paired;
    UnusedCardWorkers localCards;
    auto* cardWorkers=&localCards;
    auto hardware=[&](QJsonObject value,QString error=QString{}){
        const bool remotelyConfigured=true;
        /* INVENTORY */
        QProcessEnvironment environment;
        const auto profileGpu=paired->gpu;
        const auto pendingUpdateResume=std::make_shared<QJsonArray>();
        QElapsedTimer start,run;
        auto* resumeWindow=&start;
        resumeWindow->start();
        auto* switchRun=&run;
        const auto switchTo=std::make_shared<QString>(),switchFrom=std::make_shared<QString>();
        const auto switchStarted=std::make_shared<bool>(false);
        const auto firstRunMining=std::make_shared<NoFirstStart>();
        const auto firstRunWallet=[] {return true;};
        const bool resumeAfterInterruption=false;
        const auto recordMiningRequested=[&](QString){++commands;};
        const auto requestLightMining=[&](bool,QString){++commands;return false;};
        /* MATCH */
    };
    auto inventory=[&](bool reversed){
        const QJsonObject target{{"id",gpu},{"name","Selected adapter"},{"utilization_percent",86}};
        const QJsonObject neighbor{{"id",other},{"name","Other adapter"},{"utilization_percent",99}};
        const auto devices=reversed?QJsonArray{target,neighbor}:QJsonArray{neighbor,target};
        hardware({{"schema","PGN_LOCAL_HARDWARE_V1"},{"available",true},{"devices",devices}});
    };
    QJsonObject result;
    auto capture=[&](const char* name){
        QImage rail(ticketProgressRail->size(),QImage::Format_ARGB32_Premultiplied);
        ticketProgressRail->render(&rail);
        const auto frame=canvas->property("pgn_network_ticket_frame").toJsonObject();
        const auto visible=ticketProgressRail->property("pgn_ticket_work_presentation").toJsonObject();
        QImage dot(pgn->size(),QImage::Format_ARGB32_Premultiplied);
        pgn->render(&dot);
        const auto cards=pgn->property("miningCardStates").toList();
        const auto controls=canvas->property("pgn_controlled_source_devices").toStringList();
        result.insert(name,QJsonObject{{"phase",visible.value("phase")},{"message",visible.value("status")},
            {"startup_step",ticketProgressRail->property("pgn_mining_startup").toJsonObject()},
            {"device",frame.value("source_device")},{"position",frame.value("positions")},
            {"ticket",frame.value("ticket_id")},{"cards",QJsonArray::fromVariantList(cards)},
            {"selected",QJsonArray::fromStringList(controls)},{"rates",pgn::ui::miningDeviceRates(canvas)},
            {"dot",dot.pixelColor(pgn->width()-14,pgn->height()/2).name()},{"tip",pgn->toolTip()},
            {"description",pgn->accessibleDescription()},{"startup",canvas->property("pgn_local_runtime_stage").toString()}});
    };
    input.onStarted();
    if(!sample.isEmpty())input.onObservation(sample);
    inventory(false);
    if(!firstTelemetry){capture("waiting");observe(250);}
    capture("attached");
    input.lost=true;
    testnetSummary->setText("Orchid link lost");
    input.onReconnecting(2000);
    hardware({},"lost");
    capture("lost");
    input.lost=false;
    testnetSummary->clear();
    input.onStarted();
    inventory(true);
    capture("beforeNewSample");
    observe(620);
    capture("again");
    input.wanted=false;
    lightMining->stop();
    capture("stopped");
    result.insert("commands",commands);
    result.insert("links",window.findChildren<QProcess*>().size());
    return result;
}
}

int main(int argc,char** argv){
    QApplication app(argc,argv);
    app.setOrganizationName("Isolated");
    app.setApplicationName("PairedView");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,QDir::currentPath());
    if(app.platformName()!="offscreen"||QDir::currentPath()!=QDir::fromNativeSeparators(qEnvironmentVariable("PGN_HORIZON_HOME")))return 2;
    const QJsonObject out{{"early",simulate(true)},{"late",simulate(false)}};
    std::cout<<QJsonDocument(out).toJson(QJsonDocument::Compact).constData()<<'\n';
}
