// C24. A wallet without a portable profile. Only public, synthetic packets
// cross into the second Qt process. Signing and storage are in-memory doubles.
#include "app/horizon_profile_activity.h"
#include "social/social_display_consent.h"
#include "social/social_leaderboard.h"
#include "ui/public_profile_store.h"
#include "ui/social_view.h"
#include <QTableWidget>
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QSettings>
#include <iostream>
#include <map>
#include <set>
#include <stdexcept>
#include <vector>

namespace pgn::app { void recordPublicNameStatus(QString,QString,QString){} }
namespace {
using namespace pgn;
using namespace pgn::social;
const QString genesis(64,'a'),anchor(64,'b'),profile="0014"+QString(40,'c'),label="OrioleTest";
QString script(int n){return "0014"+QString::number(n).rightJustified(40,'0');}
QString actor(int n){return linkHash(QByteArray::fromHex(script(n).toLatin1()));}
QString address(int n){return "tpgn1"+QString(33,'z')+QString::number(n);}
void check(bool good,const char* why){if(!good)throw std::runtime_error(why);}

struct FullNode:QObject{
    Identity identity()const{return {genesis,profile};}
};
struct Display { std::function<void(QString)> linkActivity; };

QJsonObject publish(){
    QJsonArray packets,actors;
    QJsonObject names;
    for(int n=1;n<=3;++n){
        QCoreApplication::setApplicationName("Synthetic"+QString::number(n));
        QSettings settings;
        check(ui::savePublicProfileDraft(settings,label),"draft");
        if(n<3)check(ui::confirmSavedSocialProfile(settings,label),"consent");
        else settings.setValue("public/publishDeclined",true);
        settings.sync();
        int reads=0;
        QString steps;
        FullNode local;
        auto* service=&local;
        Display display;
        auto* output=&display;
        auto* displayConnection=&output;
        app::PortableSocialProfile* portableProfile=nullptr;
        const QString profileSlot;
        PublicDisplayRpc displayRpc=[&](QString method,QJsonArray args,auto done){
            ++reads;
            if(method=="validateaddress"){
                check(args[0]==address(n),"address");
                done(QJsonObject{{"isvalid",true},{"scriptPubKey",script(n)}},{});
            }else if(method=="getpgnparticipants"){
                done(QJsonObject{{"genesis",genesis},{"participants",QJsonArray{}}},{});
            }else if(method=="getpgnprofilebinding"){
                check(args[0]==actor(n),"operator");
                done(QJsonObject{{"schema","PGN_SOCIAL_PROFILE_BINDING_1"},{"genesis",genesis},
                    {"operator_id",args[0]},{"state","unlinked"},{"bestblockhash",anchor},
                    {"height",80},{"permissions_granted",false}},{});
            }else if(method=="submitsocialdisplaylink"){
                steps+='P';
                packets.append(args.first());
                names.insert(profile,ui::confirmedSocialProfileName(settings));
                done(QJsonObject{{"state","queued"}},{});
            }else throw std::runtime_error("unknown message");
        };
        NameLinkWalletSigner displaySigner=[&](Identity session,NameLinkSide side,QString id,QByteArray consent,auto done){
            const auto body=QJsonDocument::fromJson(consent).object();
            check(session.subject==profile&&session.genesis==genesis,"session");
            if(side==NameLinkSide::Native){
                check(id==script(n)&&body["social_proof"]=="","native signer");
                steps+='N';done("K",{});
            }else{
                check(side==NameLinkSide::Social&&id==profile&&body["operator_proof"]=="K","profile signer");
                steps+='S';done("S",{});
            }
        };
        /* LINK */
        if(display.linkActivity)display.linkActivity(address(n));
        actors.append(QJsonObject{{"steps",steps},{"reads",reads},{"id",actor(n)},
                                  {"confirmed",ui::confirmedSocialProfileName(settings)}});
    }
    QFile feed("../public-fixture.json");
    check(feed.open(QIODevice::WriteOnly|QIODevice::NewOnly),"fresh public feed");
    const auto bytes=QJsonDocument(QJsonObject{{"names",names},{"packets",packets}}).toJson();
    check(feed.write(bytes)==bytes.size(),"feed complete");
    return {{"actors",actors},{"count",packets.size()}};
}

// Keep the real Gold aggregation and sorting, with minimal in-memory row types.
// Counts in the fixture fit in 64 bits. No ledger, DB or verifier is started.
struct uint256 {std::string value;auto operator<=>(const uint256&)const=default;std::string GetHex()const{return value;}};
uint256 ActivityProfileId(const std::string& value){return {activityProfileId(QString::fromStdString(value)).toStdString()};}
struct Rosettes{
    std::array<uint64_t,5> counts{};
    std::array<bool,5> complete{};
    bool largest_gap_complete=false,largest_gap_merit_above_40=false;
    uint64_t largest_gap=0,largest_gap_merit_hundredths=0;
};
struct NativeLeaderboardRow {
    uint256 operator_id;
    std::string display_name;
    uint64_t tickets_reported=0,tickets_validated=0,audits_finalized_valid=0,validated_search_positions=0;
    int last_activity_height=0;
    std::set<std::string> signing_scripts;
    Rosettes rosettes;
};
struct NativeLeaderboardSnapshot{
    int chainstate=0,genesis=0,tip=0,height=0;
    std::vector<NativeLeaderboardRow> rows;
    int unused=0,window=0;
    bool gold_public_records=true;
};
/* GROUP */

QJsonObject peer(){
    const bool clean=QSettings().allKeys().isEmpty();
    QFile feed("../public-fixture.json");
    check(feed.open(QIODevice::ReadOnly),"public feed");
    const auto wire=QJsonDocument::fromJson(feed.readAll()).object();
    const auto labels=wire["names"].toObject();
    std::map<std::string,std::string> bindings,names;
    for(const auto& item:wire["packets"].toArray()){
        NameLinkPacket packet;
        check(decodeNameLinkPacket(item.toString().toUtf8(),genesis,packet,activityProfileScope).isEmpty(),"binding packet");
        check(packet.action=="bind"&&packet.certificate["operator_proof"]=="K"&&
            packet.certificate["social_proof"]=="S"&&packet.statement["anchor_hash"]==anchor,"fixture attestations");
        check(packet.operatorId==linkHash(QByteArray::fromHex(packet.nativeScript.toLatin1())),"binding owner");
        bindings[packet.operatorId.toStdString()]=packet.socialScript.toStdString();
    }
    for(auto it=labels.begin();it!=labels.end();++it)names[it.key().toStdString()]=it.value().toString().toStdString();
    NativeLeaderboardSnapshot data;
    for(int n=1;n<=3;++n){
        NativeLeaderboardRow row;
        row.operator_id={actor(n).toStdString()};
        row.signing_scripts.insert(script(n).toStdString());
        row.tickets_reported=row.tickets_validated=1;
        row.validated_search_positions=n==1?7:n==2?13:3;
        data.rows.push_back(row);
    }
    const auto grouped=ProjectGoldActivityProfiles(data,bindings,names);
    QJsonArray rows;
    for(const auto& source:grouped.rows){
        QJsonArray signing;
        for(const auto& key:source.signing_scripts)signing.append(QString::fromStdString(key));
        QJsonObject row{{"operator_id",QString::fromStdString(source.operator_id.GetHex())},
            {"tickets_reported",QString::number(source.tickets_reported)},
            {"tickets_validated",QString::number(source.tickets_validated)},{"audits_finalized_valid","0"},
            {"validated_search_positions",QString::number(source.validated_search_positions)},
            {"last_activity_height",79},{"signing_scripts",signing},
            {"signing_scripts_total",signing.size()},{"signing_scripts_more",false}};
        if(!source.display_name.empty()){
            row.insert("display_name",QString::fromStdString(source.display_name));
            for(const auto& [key,name]:names)if(ActivityProfileId(key)==source.operator_id)
                row.insert("profile_script",QString::fromStdString(key));
        }
        rows.append(row);
    }
    const Identity reader{genesis,"0014"+QString(40,'e')};
    ReadRequest request{Section::Miners,reader};
    Snapshot decoded;
    const QJsonObject page{{"schema","PGN_LEADERBOARD_V1"},{"genesis",genesis},{"bestblockhash",anchor},
        {"height",80},{"offset",0},{"next_offset",rows.size()},{"total",rows.size()},{"more",false},
        {"sort","validated_search_positions_desc_then_operator_id_asc"},{"rows",rows},{"profile_revision",QString(64,'d')}};
    const auto error=decodeLeaderboard(request,page,decoded,true);
    if(!error.isEmpty())throw std::runtime_error(error.toStdString());
    QJsonArray shown;
    for(const auto& item:decoded.miners){
        check(bool(item.publicIdentity),"public aliases");
        shown.append(QJsonObject{{"id",item.id},{"display",item.name},{"positions",item.validatedSearchPositions.value.value_or(QString{})},
            {"profile",item.profileScript},{"aliases",QJsonArray::fromStringList(item.publicIdentity->signingScripts)}});
    }
    // A cold reader must present the same result in the actual Miners table.
    Services services;
    Services::Reply reply;
    services.read=[&](ReadRequest request,Services::Reply done){
        if(request.section==Section::Miners&&request.window==Window::AllTime)reply=std::move(done);
    };
    ui::SocialView view(QDir::current().filePath("drafts"),services);
    view.resize(1366,900);
    view.show();
    view.setIdentity(reader);
    view.selectSection(Section::Miners);
    QApplication::processEvents();
    check(bool(reply),"leaderboard read");
    reply(decoded,validate(decoded,request));
    QApplication::processEvents();
    auto* table=view.findChild<QTableWidget*>("pgn-social-miners");
    check(table&&table->isVisible(),"visible ranking");
    QJsonArray rowsShown;
    for(int row=0;row<table->rowCount();++row){
        auto* name=table->item(row,0);
        auto* count=table->item(row,1);
        check(name&&count,"name and positions");
        rowsShown.append(QJsonObject{{"id",name->data(Qt::UserRole).toString()},
            {"display",name->text()},{"positions",count->text()}});
    }
    return {{"clean",clean},{"ranking",shown},{"table",rowsShown}};
}
}

int main(int argc,char** argv){
    QApplication app(argc,argv);
    app.setOrganizationName("Isolated");
    app.setApplicationName("Peer");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,QDir::currentPath());
    if(argc!=2||app.platformName()!="offscreen"||QDir::currentPath()!=QDir::fromNativeSeparators(qEnvironmentVariable("PGN_HORIZON_HOME")))return 2;
    try{
        const auto result=QString::fromLatin1(argv[1])=="publish"?publish():peer();
        std::cout<<QJsonDocument(result).toJson(QJsonDocument::Compact).constData()<<'\n';
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 3;}
}
