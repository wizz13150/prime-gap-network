// R29, R30, R32. No service is contacted. Reads synthetic files in an empty directory.
#include "diagnostics/checks.h"
#include "diagnostics/gateway_identity.h"
#include "diagnostics/miner_inventory.h"
#include "diagnostics/summary_reader.h"
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QNetworkReply>
#include <QRegularExpression>
#include <iostream>

using namespace pgn::diagnostics;
namespace pgn::diagnostics {
/* PROGRAM NAME */
}

namespace {
QJsonObject lines(const QJsonObject& report){
    QJsonObject out;
    for(const auto& item:runChecks(report,{})){
        if(item.id.startsWith("NET-0") || item.id=="TIX-03" || item.id=="TIX-04")
            out.insert(item.id,QJsonObject{{"state",checkStateName(item.state)},{"evidence",item.evidence}});
    }
    return out;
}

struct RecordedReply final:QNetworkReply {
    QSslCertificate cert;
    bool aborted=false;
    explicit RecordedReply(const QSslCertificate& c):cert(c){}
    void abort() override{aborted=true;}
    qint64 readData(char*,qint64) override{return -1;}
    struct RecordedSession {
        QSslCertificate cert;
        QSslCertificate peerCertificate()const{return cert;}
        QList<QSslCertificate> peerCertificateChain()const{return {cert};}
    };
    RecordedSession sslConfiguration()const{return {cert};}
    void ignoreSslErrors(const QList<QSslError>&){}
};

/* CERTIFICATE FUNCTIONS */
QJsonObject certificate(const QSslCertificate& cert,const QByteArray& pin,QList<QSslError> errors){
    struct Run { QList<QJsonObject> results{QJsonObject{{"name","this computer"}}}; };
    const auto run=std::make_shared<Run>();
    const qsizetype index=0;
    const Node node{"this computer",QUrl("https://localhost"),pin,{}};
    RecordedReply sample(cert);
    auto* reply=&sample;
    /* CALLBACKS */
    if(!errors.isEmpty())emit reply->sslErrors(errors);
    const bool encrypted=errors.isEmpty()||*ignored;
    if(encrypted)emit reply->encrypted();
    auto result=run->results.first();
    result.insert("ok",encrypted&&!reply->aborted);
    const auto line=lines({{"nodes",QJsonArray{result}}}).value("NET-02");
    return {{"accepted",result.value("ok")},{"matched",result.value("identity_matches")},
            {"pinned",result.value("certificate_pinned_trust_errors").toArray().size()},
            {"refused",result.value("certificate_errors").toArray().size()},
            {"line",line}};
}

QJsonObject identities(){
    const auto expected=QSslCertificate::fromPath("expected.pem").value(0);
    const auto other=QSslCertificate::fromPath("other.pem").value(0);
    const auto pin=certificateKeyPin(expected);
    if(pin.isEmpty()||certificateKeyPin(other).isEmpty()||pin==certificateKeyPin(other))
        throw std::runtime_error("Need two distinct synthetic certificates");
    return {{"own",certificate(expected,pin,{QSslError(QSslError::SelfSignedCertificate,expected)})},
            {"unknown",certificate(other,pin,{QSslError(QSslError::SelfSignedCertificate,other)})},
            {"different",certificate(other,pin,{})},
            {"wrongName",certificate(expected,pin,{QSslError(QSslError::HostNameMismatch,expected)})}};
}

QJsonObject reports(){
    const auto state=QDir::current().filePath("reports");
    QJsonObject out;
    const auto measure=[&](QString label,const QJsonObject& miner){
        const auto all=lines({{"miner",miner}});
        out.insert(label,QJsonObject{{"reports",all.value("TIX-03")},{"audits",all.value("TIX-04")}});
    };
    const auto now=QDateTime::currentMSecsSinceEpoch();
    measure("absent",minerInventory(state,now).description);
    if(!QDir().mkpath(state+"/compact-audits"))throw std::runtime_error("No test folder");
    measure("empty",minerInventory(state,now).description);
    const auto path=state+"/compact-audits/"+QString(64,'a')+".json";
    const auto write=[&](QByteArray value){
        QFile file(path);
        if(!file.open(QIODevice::WriteOnly)||file.write(value)!=value.size())
            throw std::runtime_error("Failed to stage test data");
    };
    write("{\"range\":7,\"round\":1}");
    measure("listing",minerListing(state,now));
    measure("good",minerInventory(state,now).description);
    measure("old",minerInventory(state,now+86400000).description);
    write("{\"range\":");
    auto damaged=minerInventory(state,now).description;
    out.insert("damage",damaged.value("pending_reports").toArray().first().toObject().value("stage"));
    measure("unreadable",damaged);
    auto mixed=damaged.value("pending_reports").toArray();
    mixed.append(QJsonObject{{"ticket","22"},{"age_min",1440},{"stage","report sent"}});
    measure("mixed",{{"pending_reports",mixed}});
    measure("reportsOnly",{{"pending_reports",QJsonArray{}}});
    measure("auditsOnly",{{"audits_waiting_for_delivery",QJsonArray{}}});
    measure("wrongTypes",{{"pending_reports",QJsonValue::Null},{"audits_waiting_for_delivery","unknown"}});
    measure("missingAge",{{"pending_reports",QJsonArray{QJsonObject{{"ticket","8"}}}}});
    return out;
}

QJsonObject peers(){
    QJsonObject out;
    const auto capture=[&](QString name,int total,int incoming){
        QJsonObject sample{{"network",QJsonObject{{"core_state","ready"},{"synchronizing",false},{"peers",total}}}};
        QJsonObject call{{"method","getpeerinfo"},{"outcome","ok"},{"peers",total}};
        if(incoming>=0)call.insert("peers_inbound",incoming);
        const auto all=lines({{"role","Full Node"},{"sample",sample},
            {"context",QJsonObject{{"core_rpc_history",QJsonArray{call}}}}});
        out.insert(name,QJsonObject{{"peers",all.value("NET-03")},{"incoming",all.value("NET-04")}});
    };
    capture("outbound",3,0);
    capture("inbound",3,3);
    capture("mixed",3,1);
    capture("none",0,0);
    capture("unknown",3,-1);
    return out;
}
}
int main(int argc,char** argv){
    QCoreApplication app(argc,argv);
    if(QDir::currentPath()!=QDir::fromNativeSeparators(qEnvironmentVariable("PGN_HORIZON_HOME")))return 2;
    try{
        const QJsonObject out{{"certificates",identities()},{"reports",reports()},{"peers",peers()}};
        std::cout<<QJsonDocument(out).toJson(QJsonDocument::Compact).constData()<<'\n';
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 3;}
}
