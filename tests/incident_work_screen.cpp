#include "ui/network_work_view.h"
#include "ui/network_power_feed.h"
#include "ui/remembered_work_page.h"
#include "diagnostics/gateway_identity.h"
#include <stdexcept>
#include <QNetworkReply>
#include "booking/decimal_range.cpp"
#include "ui/scientific_coverage_presentation.cpp"
#include <QProcessEnvironment>
#include <QImage>
#include <iostream>

using namespace pgn::ui;
namespace {
const QString genesis(64,'a'),hash(64,'b');
QString request(int n){return QString::number(n,16).rightJustified(64,'0');}
QString coordinate(int n){return QString::number(10000+5*(n-1));}

QJsonObject atlas(const QString& from,const QString& to){
    const QString first=from.isEmpty()?coordinate(1):from,last=to.isEmpty()?coordinate(601):to;
    // The local atlas has an older, pending stage for 431 and no native detail for 502.
    QJsonObject stages;
    for(const auto* name:pgn::wallet::AtlasStates){
        const bool pending=QString(name)=="pending_audits";
        stages.insert(name,QJsonObject{{"tickets",pending?1:0},{"positions",pending?"5":"0"}});
    }
    const QJsonObject detail{{"request",request(431)},{"ticket_number","431"},{"start",coordinate(431)},
                             {"end",coordinate(432)},{"miner_script","ab"},{"stage","pending_audits"}};
    return {{"schema","PGN_TICKET_ATLAS_V1"},{"genesis",genesis},{"bestblockhash",hash},{"height",150},
            {"current_assignments_complete",true},{"range_origin",coordinate(1)},{"range_limit",coordinate(601)},
            {"ticket_width","5"},{"start",first},{"end",last},{"observed_start",coordinate(431)},
            {"observed_end",coordinate(432)},{"tracked_assignments",1},{"visible_assignments",1},
            {"details_truncated",false},{"details",QJsonArray{detail}},{"totals",stages},
            {"bins",QJsonArray{QJsonObject{{"start",first},{"end",last},{"stages",stages}}}}};
}

QJsonObject work(QJsonArray& recent){
    QJsonArray rows,audits,reports;
    for(int n=566;n>=431;--n){
        if(n<502&&n!=431)continue;
        const auto id=request(n),root=request(1000+n);
        const auto start=coordinate(n),end=coordinate(n+1);
        rows.append(QJsonObject{{"request",id},{"ticket_number",QString::number(n)},{"start",start},{"end",end},
                      {"report_root",root},{"issued",n}});
        reports.append(QJsonObject{{"request_id",id},{"report_root",root}});
        QJsonArray jobs;
        if(n==431||n==502||n==561||n==562)
            jobs.append(QJsonObject{{"slot",0},{"attempt",0},{"state","assigned"},{"expired",false}});
        const QJsonObject audit{{"request_id",id},{"report_root",root},{"start",start},{"end",end},
                                {"audited",false},{"jobs",jobs}};
        audits.append(audit);
        if(n>502)recent.append(audit);
    }
    return {{"leases",rows},{"reports",reports},{"audits",audits},{"genesis",genesis},
            {"bestblockhash",hash},{"height",150},{"active_lease_count",rows.size()}};
}

// Replay the error signal of the local test certificate through the production
// Windows callback. No socket, trust store or private key participates.
using namespace pgn;
/* PUBLIC CERT */
class MemoryReply final:public QNetworkReply {
public:
    QSslCertificate cert;
    QList<QSslError> accepted;
    void abort() override {}
    qint64 readData(char*,qint64)override{return -1;}
    struct Config{
        QSslCertificate peer;
        QSslCertificate peerCertificate()const{return peer;}
    };
    Config sslConfiguration()const{return {cert};}
    void ignoreSslErrors(const QList<QSslError>& errors){accepted=errors;}
    bool observed(const QByteArray& pin,bool m_privateAuthorities,bool wrongHost=false){
        auto* reply=this;
        struct Endpoint{QByteArray pin;} endpoint{pin};
        /* SELF SIGNED */
        QList<QSslError> errors{QSslError(QSslError::SelfSignedCertificate,cert)};
        if(wrongHost)errors.append(QSslError(QSslError::HostNameMismatch,cert));
        emit sslErrors(errors);
        return errors==accepted;
    }
};
bool trusted(QByteArray pin,bool local,bool wrongHost=false){
    MemoryReply reply;
    reply.cert=QSslCertificate(QByteArray(TestCertificate),QSsl::Pem);
    return !reply.cert.isNull()&&reply.observed(pin,local,wrongHost);
}

struct Feed {
    QJsonObject page;
    bool admitted=true;
    int reads{};
    bool ready()const{return admitted;}
    bool configured()const{return true;}
    QString issue()const{return {};}
    QString workFailure()const{return {};}
    void readWorkView(const QString&,int,int,const QString&,NetworkWorkView::Result deliver,bool){
        ++reads;deliver(page,{});
    }
};
}
namespace pgn::app {
// Only the provisioned/not-provisioned answer is simulated. No profile or transport is opened.
bool preferOwnedGoldWork(QProcessEnvironment& env,const QString&,const QString&){
    env.insert("PGN_HORIZON_OWNED_WORK_DISCOVERY","1");
    return true;
}
bool preferLightGateway(QProcessEnvironment&,const QString&,const QString&){
    throw std::runtime_error("a Full Node never reads the Light Miner gateway");
}
}
namespace pgn::ui {
void readWalletTicketPage(int* fallback,int,NetworkWorkView::Result consume){++*fallback;consume({},{});}
void readWalletTicketDetails(int* fallback,const QString&,NetworkWorkView::Result consume){++*fallback;consume({},{});}
}

int main(int argc,char** argv){
    QApplication app(argc,argv);
    QWidget window;
    int fallback=0;
    int* inspectWallet=&fallback;
    const bool issuerFreeChain=true,useLocalCore=true,goldOnlyTestnet=true;
    const auto installedGenesis=genesis;
    const QString ownedGatewayDirectory;
    const bool peerLightMiner = false; // this screen is a Full Node's
    const QString lightGatewayDirectory;
    const QProcessEnvironment lightEnvironment;
    /* ORIGIN */
    QJsonArray recent;
    Feed local{work(recent),trusted(TestPin,true)},remote{};
    auto* gatewayStatus=statusOf().contains("PGN_HORIZON_OWNED_WORK_DISCOVERY")?&local:&remote;
    auto* lightStatus=&remote;
    const auto seenWorkPage=std::make_shared<bool>(false);
    const auto lastWorkPage=std::make_shared<RememberedWorkPage>(QDir::current().filePath("work-page.json"),true);
    NetworkPowerFeed* networkPower=nullptr;
    /* READER */
    NetworkWorkView view([workReader](int offset,auto consume){workReader(offset,{},std::move(consume));},
        [workReader](const QString& id,auto consume){workReader(0,id,std::move(consume));},nullptr,
        [](const QString& from,const QString& to,int,auto consume){consume(atlas(from,to),{});});
    view.resize(1360,820);
    view.show();
    view.prepareStartupMap();
    app.processEvents();
    auto* table=dynamic_cast<QTableWidget*>(view.findChild<QObject*>("pgn-network-ticket-table"));
    auto* bar=dynamic_cast<TicketAtlasView*>(view.findChild<QObject*>("pgn-ticket-atlas"));
    if(!table||!bar){
        std::cerr<<"Work table or ticket atlas unavailable\n";
        return 2;
    }
    view.observeAuditRows(recent);
    view.auditProjection(recent,&view);
    bar->setFixedSize(1260,250);
    QImage image(bar->size(),QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    bar->render(&image);
    QJsonObject cells;
    for(int r=0;r<table->rowCount();++r){
        auto* ticket=table->item(r,0);
        auto* stage=table->item(r,4);
        if(!ticket||!stage){
            std::cerr<<"Missing ticket or stage at work row "<<r<<'\n';
            return 3;
        }
        const auto id=ticket->data(Qt::UserRole).toString();
        const auto point=bar->inspectionPoint(id).toPoint();
        cells.insert(ticket->text(),QJsonObject{{"id",id},{"stage",stage->text()},
            {"color",stage->foreground().color().name()},{"bar",bar->ticketColor(id).name()},
            {"pixel",image.rect().contains(point)?image.pixelColor(point).name():QString{}}});
    }
    bar->embed();
    app.processEvents();
    const auto projected=view.auditProjection(recent,&view).value("__atlas").toObject();
    const QJsonObject state{{"height",150},{"bestblockhash",hash},{"genesis",genesis}};
    const QJsonObject activity{{"schema","PGN_AUDIT_ACTIVITY_V1"},{"state",state},
        {"live_audits",QJsonObject{{"truncated",true},{"rows",recent}}}};
    const QJsonObject result{{"cells",cells},{"atlas",projected},{"activity",activity},
        {"origin",window.property("pgn_work_page_source").toString()},
        {"reason",window.property("pgn_work_page_reason").toString()},
        {"admitted",local.admitted},{"wrongHost",trusted(TestPin,true,true)},
        {"wrongKey",trusted(OtherPin,true)},{"public",trusted(TestPin,false)},
        {"local",local.reads},{"remote",remote.reads},{"fallback",fallback}};
    std::cout<<QJsonDocument(result).toJson(QJsonDocument::Compact).constData()<<'\n';
}
