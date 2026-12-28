// Real widgets compiled together. No process, connection, hardware or user data.
#include "ui/mining_results_view.cpp"
#include "ui/mining_ticket_progress.cpp"
#include "science/mining_results.cpp"
#include "booking/decimal_range.cpp"
#include "ui/mining_startup_status.h"
#include "ui/horizon_light_mining_view.h"
#include "ui/network_power.h"
#include "wallet/network_metrics_snapshot.h"
#include <QApplication>
#include <QNetworkReply>
#include <QBuffer>
#include <iostream>
#include <optional>
#include <stdexcept>

using namespace pgn;
using namespace pgn::ui;
namespace {
const QString genesis(64,'f'), hashA(64,'a'), hashB(64,'b');

void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

QJsonObject snapshot(int height, const QString& hash, int miners) {
    const auto timestamp=QDateTime::fromString("2026-12-04T21:15:00Z",Qt::ISODate).toSecsSinceEpoch();
    const QJsonObject tip{{"hash",hash},{"height",height},{"time",timestamp},{"gold_count",21},
        {"window_seconds",600},{"reported_positions","600000000000000"},{"audited_positions","0"},
        {"merit_target_q16",29*65536}};
    return {{"schema","PGN_NETWORK_METRICS_V1"},{"genesis",genesis},{"bestblockhash",hash},
        {"height",height},{"median_time_past",timestamp},{"span_seconds",86400},{"window_seconds",600},
        {"rate_scope","reported_search_positions_per_chain_second_excludes_audits"},
        {"audit_validation_scope","historical_reports_qualified_at_snapshot_tip"},
        {"audit_enabled_operators",17},{"reporting_operators_in_window",miners},
        {"audit_queue",QJsonObject{{"awaiting",4},{"awaiting_seed",1},{"assigned",2},{"committed",2}}},
        {"points",QJsonArray{tip}}};
}

// What the band of the network graph writes for the power, for each answer of the node.
QJsonObject walletRates() {
    const auto read=[](const QJsonValue& power){return networkPowerText(power.isDouble()?std::optional<double>(power.toDouble()):std::nullopt);};
    return {{"normal",read(2e12)},{"nobody",read(0)},{"null",read(QJsonValue::Null)},{"unread",read(QJsonValue::Undefined)}};
}

class Reply final : public QNetworkReply {
    QBuffer bytes;
public:
    Reply(const QJsonObject& value, bool connected) {
        bytes.setData(QJsonDocument(value).toJson(QJsonDocument::Compact));
        bytes.open(QIODevice::ReadOnly);
        open(QIODevice::ReadOnly);
        if(connected)setAttribute(QNetworkRequest::HttpStatusCodeAttribute,200);
        else setError(QNetworkReply::RemoteHostClosedError,"connection lost");
        setFinished(true);
    }
    void abort() override {}
    qint64 bytesAvailable()const override{return bytes.bytesAvailable()+QNetworkReply::bytesAvailable();}
protected:
    qint64 readData(char* data,qint64 count) override{return bytes.read(data,count);}
};

// The callbacks, status parser, tip checks, metrics admission and publication
// are included verbatim from HorizonLightStatus. read() never opens a socket.
struct InMemoryFeed {
    QNetworkRequest m_request{QUrl("/v1/status")};
    QString m_genesis=genesis,m_tip,m_issue;
    bool m_ready{},m_reading{},m_gatewayAuditBacklog{},connected=true;
    qint64 m_height=-1;
    QJsonObject m_metrics,frame=snapshot(42,hashA,2);
    QJsonValue m_auditBacklog;
    std::function<void(qint64,const QString&)> onHead;
    std::function<void(const QJsonObject&)> onMetrics;
    std::function<void(QJsonObject)> onNetworkSummary;
    /* READY */
    /* HEAD */
    /* METRICS */
    /* STATUS */
    void refreshAuditBacklog(){
        const auto miners=frame.value("reporting_operators_in_window");
        const QJsonObject recent{{"scope","gateway_signed_search_reports"},{"window_seconds",600},
            {"coverage_seconds",600},{"reports",6},{"reporting_miners",miners},
            {"reported_positions","1200000000000000"}};
        m_auditBacklog=QJsonObject{{"scope","gateway_signed_reports"},{"checked",9},{"unsettled",4},
            {"pending_audits",8},{"complete",true},{"available_audits",2},{"occupied_audits",6},
            {"gateway_recent_search",recent}};
    }
    void read(const QNetworkRequest& req,qint64,std::function<void(QNetworkReply&,bool)> callback) {
        const auto path=req.url().path();
        check(path=="/v1/status"||path=="/v1/network-metrics","unexpected request");
        const bool status=path=="/v1/status";
        QJsonObject result{{"schema",status?"PGN_LIGHT_STATUS_V1":"PGN_LIGHT_NETWORK_METRICS_V1"},
            {"head_height",frame.value("height")},{"head_hash",frame.value("bestblockhash")},
            {"genesis",genesis},{"ready",true},{"gateway_audit_backlog",true}};
        if(!status)result.insert("metrics",frame);
        Reply reply(result,connected);
        callback(reply,connected);
    }
};

QJsonObject render(QWidget* widget) {
    QImage target(widget->size(),QImage::Format_ARGB32_Premultiplied);
    target.fill(Qt::transparent);
    widget->render(&target);
    QJsonObject rows;
    for(const auto& item:widget->property("pgn_summary_layout_regions").toJsonArray()){
        const auto row=item.toObject();
        if(row.value("visible").toBool())rows.insert(row.value("label").toString(),row.value("text"));
    }
    return rows;
}

QWidget* summaryWidget(QWidget* view) {
    auto* widget=dynamic_cast<QWidget*>(view->findChild<QObject*>("pgn-session-statistics"));
    check(widget,"missing summary");
    return widget;
}

QJsonObject panel(QWidget* view) {
    auto* widget=summaryWidget(view);
    widget->setFixedSize(480,760);
    auto rows=render(widget);
    rows.insert("available",widget->property("pgn_network_summary_available").toBool());
    rows.insert("delayed",widget->property("pgn_network_summary_delayed").toBool());
    return rows;
}

QJsonObject startup(bool address) {
    QWidget surface;
    MiningTicketProgress rail;
    rail.resize(1366,120);
    rail.bindSourceCanvas(&surface);
    auto* canvas=&surface;
    auto* ticketProgressRail=&rail;
    const auto firstRunWallet=[address]{return address;};
    struct Idle {bool running()const{return false;}} idle;
    const auto* lightWorker=&idle;
    presentMiningStartup(canvas,ticketProgressRail,"ready",{});
    if(lightWorker->running())throw std::runtime_error("local work");
    /* ADDRESS */
    rail.present({{"schema","PGN_HORIZON_MINING_VIEW_V1"},{"phase","Paused"}});
    render(&rail);
    return {{"stage",canvas->property("pgn_local_runtime_stage").toString()},
            {"detail",canvas->property("pgn_local_runtime_status").toString()},
            {"status",rail.property("pgn_ticket_work_presentation").toJsonObject().value("status")}};
}

QJsonObject connection() {
    std::unique_ptr<QWidget> view(createMiningResultsView(QDir::currentPath()+"/net",nullptr,true,true));
    auto* miningResults=view.get();
    InMemoryFeed feed;
    auto* lightStatus=&feed;
    const auto installedGenesis=genesis;
    // Home listens to the same head and metrics; it has its own test (home-feed).
    struct Home {
        void head(const QString&,qint64,const QDateTime&,std::optional<qint64>,const QString&) {}
        void metrics(const QJsonObject&) {}
    } home;
    auto* homeFeed=&home;
    /* SUBSCRIBE */
    observeMiningNetworkTip(miningResults,genesis,hashA,42);
    presentMiningNetworkPower(miningResults,2e12);
    QJsonObject result;
    result.insert("startUtc",QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
    for(bool address:{false,true}){
        auto reading=startup(address);
        presentMiningTicketData(miningResults,{{"schema","PGN_HORIZON_MINING_VIEW_V1"},{"phase","Paused"}});
        feed.refreshHead();
        reading.insert("panel",panel(miningResults));
        result.insert(address?"idle":"noAddress",reading);
    }
    result.insert("beforeLossUtc",QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
    feed.connected=false;
    feed.refreshHead();
    result.insert("lost",panel(miningResults));
    feed.refreshHead();
    result.insert("stillLost",panel(miningResults));
    feed.connected=true;
    feed.frame=snapshot(43,hashB,5);
    feed.refreshHead();
    result.insert("returned",panel(miningResults));
    feed.onHead(43,QString(64,'d')); // different block at the same height
    result.insert("replaced",panel(miningResults));
    return result;
}

QJsonObject ticket(const QString& id,int sequence,bool gold) {
    const double target=id==hashA?28.5:31.;
    const int n=gold?1:0;
    QJsonObject stats{{"count_total",n},{"at_or_above_target",n},{"statistics_target",target},
        {"merit_band_counts",QJsonObject{}},{"threshold_counts",QJsonObject{{"1000",n}}}};
    QJsonArray rows;
    if(gold)rows.append(QJsonObject{{"lower_prime","150000000000000000001"},
        {"upper_prime","150000000000000001401"},{"gap",1400},
        {"merit",QString::number(1400./std::log(1.5e20),'g',17)}});
    const QJsonObject data{{"statistics",stats},{"best",rows},{"recent",rows}};
    return {{"schema","PGN_HORIZON_MINING_VIEW_V1"},{"phase",gold?"Report ready":"Searching"},
        {"ticket_id",id},{"ticket_number",id==hashA?"41":"42"},{"local_sequence",sequence},
        {"stream_id","reader"},{"work_role","search"},{"positions",gold?"1000":"0"},
        {"positions_total","1000"},{"target_merit",target},{"scopes",QJsonObject{{"ticket",data}}}};
}

QJsonObject history() {
    const auto root=QDir::currentPath()+"/gold";
    std::unique_ptr<QWidget> view;
    auto select=[&](const char* button){
        auto* selector=dynamic_cast<QPushButton*>(view->findChild<QObject*>(button));
        check(selector,"missing scope");
        selector->click();
        auto rows=panel(view.get());
        const auto scope=summaryWidget(view.get())->property("pgn_summary_statistics").toJsonObject();
        return QJsonObject{{"gold",rows.value("Gold")},{"best",scope.value("best")},
                           {"recent",scope.value("recent")},{"observed",scope.value("observed_golds")}};
    };
    view.reset(createMiningResultsView(root,nullptr,true,true));
    presentMiningTicketData(view.get(),ticket(hashA,1,false));
    presentMiningTicketData(view.get(),ticket(hashA,2,true));
    const auto before=select("pgn-summary-history");
    presentMiningTicketData(view.get(),ticket(hashA,3,true));
    auto audit=ticket(hashA,4,true);
    audit.insert("ticket_id",QString(64,'d'));
    audit.insert("work_role","audit");
    presentMiningTicketData(view.get(),audit);
    presentMiningTicketData(view.get(),ticket(hashB,5,false));
    const auto current=select("pgn-summary-ticket");
    const auto after=select("pgn-summary-history");
    view.reset();
    view.reset(createMiningResultsView(root,nullptr,true,true));
    return {{"before",before},{"current",current},{"after",after},{"reloaded",select("pgn-summary-history")}};
}

void retainedLightTelemetry() {
    HorizonLightMiningPresentation desk(nullptr);
    QJsonObject sample{{"ticket_id",hashA},{"request_id",hashB},{"phase","computing"},
        {"start","150000000000000000000"},{"end","150000000000000001000"},
        {"positions","250"},{"positions_total","1000"},{"speed_rate",6000.}};
    desk.start();
    check(desk.present(sample,hashB),"rejected local GPU sample");
    check(desk.observation().value("speed_rate").toDouble()==6000,"fresh GPU sample supplies a rate");
    desk.stop();
    check(!desk.active()&&!desk.observation().contains("speed_rate"),"stopped worker clears the live rate");
    check(desk.observation().value("sample_stale").toBool(),"what a stopped worker had measured is told as measures of before");
    desk.start();
    const auto retained=desk.observation();
    check(retained.value("sample_stale").toBool()&&!retained.contains("speed_rate")&&
          retained.value("ticket_id")==hashA&&retained.value("positions")=="250",
          "local worker restart retains progress while waiting for fresh telemetry");
    sample.insert("positions","620");
    check(desk.present(sample,hashB)&&!desk.observation().value("sample_stale").toBool()&&
          desk.observation().value("positions")=="620"&&desk.observation().value("speed_rate").toDouble()==6000,
          "fresh local telemetry restores progress and rate");
    desk.stop();
    desk.start();
    sample.insert("positions","250");
    check(desk.present(sample,hashB)&&desk.observation().value("positions")=="250","a ticket resumed from its last save tells the progress measured now");
    sample.insert("positions","200");
    check(desk.present(sample,hashB)&&desk.observation().value("positions")=="250","within one run, progress never goes back");
}

QJsonObject elapsed(const QJsonArray& input) {
    HorizonLightMiningPresentation desk(nullptr);
    MiningTicketProgress rail;
    rail.resize(1366,120);
    QJsonObject readings;
    auto paint=[&](const char* name){
        auto frame=desk.observation();
        frame.insert("schema","PGN_HORIZON_MINING_VIEW_V1");
        frame.insert("bits",69);
        frame.insert("phase",desk.active()?"Searching":"Paused");
        rail.present(frame);
        render(&rail);
        readings.insert(name,rail.property("pgn_ticket_work_presentation").toJsonObject().value("remaining"));
    };
    auto sample=[&](int i,const char* name){
        auto row=input[i].toObject();
        check(desk.present(row,row.value("request_id").toString()),"rejected search sample");
        paint(name);
    };
    auto audit=[&](const char* name){
        QJsonObject frame{{"ticket_id",QString(64,'d')},{"request_id",QString(64,'e')},
            {"work_role","audit"},{"phase","audit_computing"},{"positions","75"},{"positions_total","100"},
            {"ticket_search_elapsed_ns","40000000000"}};
        desk.presentAudit(frame);
        paint(name);
        frame.insert("phase","audit_closed");
        desk.presentAudit(frame);
    };
    desk.start();
    audit("initialAudit");
    sample(0,"first");
    desk.stop();
    paint("pause");
    desk.start();
    audit("secondAudit");
    sample(2,"resumed");
    sample(3,"later");
    auto missing=input[3].toObject();
    missing.remove("ticket_search_elapsed_ns");
    check(desk.present(missing,missing.value("request_id").toString()),"missing clock");
    paint("missing");
    sample(4,"following");
    readings.insert("pausedNs",input[1].toObject().value("ticket_search_elapsed_ns"));
    readings.insert("resetNs",desk.observation().value("ticket_search_elapsed_ns"));
    return readings;
}
}

int main(int argc,char** argv) {
    QApplication app(argc,argv);
    try {
        check(app.platformName()=="offscreen","offscreen platform required");
        check(QDir::currentPath()==QDir::fromNativeSeparators(qEnvironmentVariable("PGN_HORIZON_HOME")),
              "private working directory required");
        check(argc==2,"one mining view required");
        const auto section=QString::fromLatin1(argv[1]);
        QJsonObject out;
        if(section=="rates")out.insert(section,walletRates());
        else if(section=="clock"){
            std::string input;
            std::getline(std::cin,input);
            out.insert(section,elapsed(QJsonDocument::fromJson(QByteArray::fromStdString(input)).array()));
        }else if(section=="history"){retainedLightTelemetry();out.insert(section,history());}
        else if(section=="network")out.insert(section,connection());
        else throw std::invalid_argument("unknown mining view");
        std::cout<<QJsonDocument(out).toJson(QJsonDocument::Compact).constData()<<'\n';
    }catch(const std::exception& error){
        std::cerr<<error.what()<<'\n';
        return 3;
    }
}
