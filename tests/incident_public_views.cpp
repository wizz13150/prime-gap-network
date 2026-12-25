// R24. Synthetic public records shared by three independent local profiles.
// The simulated full node that never mined is a chat participant only.
#include "ui/public_profile_button.h"
#include "ui/social_display_session.h"
#include "ui/social_chat_list.h"
#include "ui/wallet_core_view.h"
#include "social/social_leaderboard.h"
#include <QApplication>
#include <QDir>
#include <QPaintEngine>
#include <QTableWidget>
#include <QThreadPool>
#include <iostream>

namespace pgn::ui {
void readWalletPublicNameIdentity(QWidget* wallet,std::function<void(QJsonObject,QString)> done){
    wallet->setProperty("reads",wallet->property("reads").toInt()+1);
    done(wallet->property("answer").toJsonObject(),{});
}
}

namespace {
using namespace pgn;
using namespace pgn::social;
const QString genesis(64,'a'),anchor(64,'b');
QString subject(int n){return "0014"+QString(40,QChar('0'+n));}
QString key(int n){return "0014"+QString(40,QChar('5'+n));}
QString op(int n){return QString(64,QChar('0'+n));}
QString label(int n){return n==1?"IrisTest":n==2?"CedarTest":"DraftOnly";}
QString address(int n){return "tpgn1"+QString(34,QChar('z'-n));}
int signedRequests=0;
NameLinkWalletSigner inert=[](Identity,NameLinkSide,QString,QByteArray,auto done){
    ++signedRequests;done({},"No wallet");
};
PublicDisplayRpc fixture(bool replaced){
    return [=](QString method,QJsonArray args,auto done){
        if(method=="getblockhash"){
            done(replaced?QString(64,'c'):anchor,{});return;
        }
        if(method=="validateaddress"){
            for(int n=1;n<=3;++n)if(args[0]==address(n)){
                done(QJsonObject{{"isvalid",true},{"scriptPubKey",key(n)}},{});return;
            }
        }
        if(method!="getsocialdisplaylinks"){done({},"No service");return;}
        const bool ranking=args.size()==2;
        QJsonArray rows;
        for(const auto& id:args.first().toArray())for(int n=1;n<=3;++n){
            if(id!=(ranking?op(n):subject(n)))continue;
            if(ranking){
                if(n==1)rows.append(QJsonObject{{"operator_id",op(n)},{"display_name",label(n)}});
                continue;
            }
            QJsonObject row{{"social_script",subject(n)},{"complete",true},{"state",n==3?"unlinked":"linked"}};
            if(n!=3){
                row.insert("operator_id",op(n));row.insert("operator_script",key(n));
                row.insert("certificate_id",QString(64,'f'));row.insert("display_name",label(n));
            }
            rows.append(row);
        }
        done(QJsonObject{{"schema",ranking?"PGN_SOCIAL_CURRENT_OPERATOR_NAMES_1":"PGN_SOCIAL_CURRENT_DISPLAY_1"},
            {"genesis",genesis},{"bestblockhash",anchor},{"height",80},{"results",rows},
            {"current_display_only",true},{"permissions_granted",false}},{});
    };
}

QJsonObject profile(int n){
    QCoreApplication::setApplicationName("Owner"+QString::number(n));
    QSettings stored;
    if(!ui::savePublicProfileDraft(stored,label(n)))std::abort();
    if(n!=3&&!ui::confirmSavedSocialProfile(stored,label(n)))std::abort();
    if(n==3){stored.setValue("public/publishDeclined",true);stored.sync();}
    QWidget window;
    auto* toolsButton=ui::createPublicProfileButton(&window);
    if(n!=2){
        toolsButton->setProperty("pgn_public_mining_genesis",genesis);
        ui::presentPublicAuditIdentity(toolsButton,address(n));
    }
    const Identity current{genesis,subject(n)};
    ui::SocialDisplaySession session(fixture(false),inert,current,QDir::current().filePath("recovery"),nullptr,nullptr);
    auto* live=&session;
    auto* displayConnection=&live;
    /* LABEL */
    int links=0;
    session.linkActivity=[&](QString){++links;};
    struct Connection{Identity self;Identity identity()const{return self;}} owner{current};
    Connection* ptr=&owner;
    auto* socialConnection=&ptr;
    struct NoAccess{void ensureNative(QString){}};
    NoAccess* empty=nullptr;
    auto* accessConnection=&empty;
    const bool useLocalCore=true;
    const QString binding="fixture",wanted="fixture|";
    const auto socialBinding=&wanted;
    const auto nodeName=std::make_shared<QPair<QString,QString>>();
    const auto nodeNameReading=std::make_shared<bool>(false);
    QWidget* inspectWallet=&window;
    inspectWallet->setProperty("answer",QJsonObject{{"genesis",genesis},{"address",address(n)}});
    const auto sync=[&]{ /* DISPLAY */ };
    sync();sync();
    return {{"name",toolsButton->text()},{"observed",QSettings().value("public/networkProfileName").toString()},
        {"address",toolsButton->property("pgn_public_audit_address").toString()},
        {"links",links},{"nodeReads",window.property("reads").toInt()}};
}

// Record text requested by the same Qt delegate that paints the ranking.
class TextEngine final:public QPaintEngine {
public:
    TextEngine():QPaintEngine(AllFeatures){}
    bool begin(QPaintDevice*) override{return true;}
    bool end() override{return true;}
    Type type()const override{return User;}
    void updateState(const QPaintEngineState&)override{}
    void drawPath(const QPainterPath&)override{}
    void drawRects(const QRect*,int)override{}
    void drawRects(const QRectF*,int)override{}
    void drawLines(const QLine*,int)override{}
    void drawLines(const QLineF*,int)override{}
    void drawPolygon(const QPointF*,int,PolygonDrawMode)override{}
    void drawPolygon(const QPoint*,int,PolygonDrawMode)override{}
    void drawEllipse(const QRectF&)override{}
    void drawEllipse(const QRect&)override{}
    void drawPixmap(const QRectF&,const QPixmap&,const QRectF&)override{}
    void drawTextItem(const QPointF&,const QTextItem& item)override{words+=item.text();}
    QString words;
};
class Capture final:public QPaintDevice{
public:
    mutable TextEngine engine;
    QPaintEngine* paintEngine()const override{return &engine;}
    int metric(PaintDeviceMetric kind)const override{
        if(kind==PdmWidth)return 1200;
        if(kind==PdmHeight)return 36;
        if(kind==PdmDepth)return 32;
        if(kind==PdmDevicePixelRatio)return 1;
        if(kind==PdmDevicePixelRatioScaled)return int(devicePixelRatioFScale());
        return 96;
    }
};

QJsonObject read(bool replaced){
    QCoreApplication::setApplicationName("FreshReader");
    const Identity identity{genesis,subject(4)};
    Services::Reply chat,ranking;
    ReadRequest chatRequest,rankRequest;
    Services services;
    services.read=[&](ReadRequest request,Services::Reply done){
        if(request.section==Section::Chat){chat=std::move(done);chatRequest=request;}
        if(request.section==Section::Miners){ranking=std::move(done);rankRequest=request;}
    };
    ui::SocialView view(QDir::current().filePath("drafts"),services);
    auto* social=&view;
    ui::SocialDisplaySession session(fixture(replaced),inert,identity,QDir::current().filePath("lookup"),social,nullptr);
    auto* live=&session;
    ui::SocialDisplaySession* other=nullptr;
    auto* displayConnection=&live;
    auto* lightDisplay=&other;
    const auto currentNameTip=[]{return anchor;};
    /* NAMES */
    view.resize(1360,900);
    view.show();view.setIdentity(identity);view.selectSection(Section::Chat);
    QApplication::processEvents();
    if(!chat)throw std::runtime_error("No chat read");
    Snapshot posts;
    posts.section=Section::Chat;posts.identity=identity;posts.source="Synthetic chat";
    posts.authenticated=true;posts.observedUtc=QDateTime::currentDateTimeUtc();posts.channel=chatRequest.channel;
    for(int n=1;n<=3;++n){
        Entry item;
        item.id=op(n);item.authorId=subject(n);item.author=subject(n);
        item.body="Message "+QString::number(n);item.createdUtc=posts.observedUtc.addSecs(n-4);
        posts.entries.append(item);
    }
    const auto error=validate(posts,chatRequest);
    if(!error.isEmpty())throw std::runtime_error(error.toStdString());
    session.decorate(posts,std::move(chat));
    QApplication::processEvents();
    auto* list=dynamic_cast<QListWidget*>(view.findChild<QObject*>("pgn-social-list-0"));
    if(!list||!list->isVisible())throw std::runtime_error("Chat list unavailable");
    QJsonObject messages;
    for(int row=0;row<list->count();++row){
        auto* item=list->item(row);
        if(!item)throw std::runtime_error("Chat item unavailable");
        const auto id=item->data(ui::AuthorIdRole).toString();
        if(!id.isEmpty())messages.insert(id,item->data(ui::AuthorRole).toString());
    }
    view.selectSection(Section::Miners);
    QApplication::processEvents();
    if(!ranking)throw std::runtime_error("No ranking read");
    QJsonArray rows;
    for(int n:{1,3})rows.append(QJsonObject{{"operator_id",op(n)},{"tickets_reported","1"},
        {"tickets_validated","1"},{"audits_finalized_valid","0"},{"validated_search_positions",n==1?"20":"3"},
        {"last_activity_height",79}});
    const QJsonObject page{{"schema","PGN_LEADERBOARD_V1"},{"genesis",genesis},{"bestblockhash",anchor},
        {"height",80},{"offset",0},{"next_offset",2},{"total",2},{"more",false},
        {"sort","validated_search_positions_desc_then_operator_id_asc"},{"rows",rows}};
    Snapshot decoded;
    auto failed=decodeLeaderboard(rankRequest,page,decoded);
    if(!failed.isEmpty())throw std::runtime_error(failed.toStdString());
    ranking(decoded,{});
    QApplication::processEvents();
    auto* table=dynamic_cast<QTableWidget*>(view.findChild<QObject*>("pgn-social-miners"));
    if(!table||(!replaced&&!table->isVisible()))throw std::runtime_error("Ranking unavailable");
    QJsonObject cells;
    for(int row=0;row<table->rowCount();++row){
        auto* cell=table->item(row,0);
        const auto index=table->model()->index(row,0);
        auto* delegate=table->itemDelegateForIndex(index);
        if(!cell||!delegate)throw std::runtime_error("Ranking item or delegate unavailable");
        QStyleOptionViewItem option;
        option.rect=QRect(0,0,1200,36);
        Capture capture;
        QPainter painter(&capture);
        if(!painter.isActive())throw std::runtime_error("Ranking painter unavailable");
        delegate->paint(&painter,option,index);
        painter.end();
        cells.insert(cell->data(Qt::UserRole).toString(),QJsonObject{{"text",cell->text()},{"paint",capture.engine.words}});
    }
    return {{"chat",messages},{"ranking",cells},{"visible",table->isVisible()}};
}
}

int main(int argc,char** argv){
    QApplication app(argc,argv);
    app.setOrganizationName("Isolated");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,QDir::currentPath());
    QThreadPool::globalInstance()->setMaxThreadCount(1);
    if(argc!=2||app.platformName()!="offscreen"||QDir::currentPath()!=QDir::fromNativeSeparators(qEnvironmentVariable("PGN_HORIZON_HOME")))return 2;
    try{
        const bool replaced=QString::fromLatin1(argv[1])=="replaced";
        QJsonObject out;
        if(!replaced)for(int n=1;n<=3;++n)out.insert(QString::number(n),profile(n));
        out.insert("reader",read(replaced));
        out.insert("signatures",signedRequests);
        QThreadPool::globalInstance()->waitForDone();
        std::cout<<QJsonDocument(out).toJson(QJsonDocument::Compact).constData()<<'\n';
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 3;}
}
