#undef NDEBUG
// Pictures of the merit records page with the Golds of a real chain, at rest and while a record falls.
// Usage: pgn-social-merit-capture <golds.json> <folder>   (each Gold: height, block, time, owner, merit, ticket, gap, first, best)
#include "ui/social_view.h"
#include "ui/social_channel_delegate.h"
#include "ui/social_merit_page.h"
#include "ui/render/horizon_workspace_style.h"
#include "social/social_faces.h"
#include <QApplication>
#include <QBuffer>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QListWidget>
#include <QSettings>
#include <QTemporaryDir>
#include <cstdio>
using namespace pgn;
using namespace pgn::social;
namespace {
void need(bool good,const char* why){if(!good){std::fprintf(stderr,"FAILED: %s\n",why);std::exit(1);}}
Face portrait(const QColor& ground,const QColor& figure){
    QImage image(faces::Side,faces::Side,QImage::Format_RGB32);
    {QPainter p(&image);p.setRenderHint(QPainter::Antialiasing);QLinearGradient shade(0,0,0,faces::Side);shade.setColorAt(0,ground.lighter(135));shade.setColorAt(1,ground.darker(150));
     p.fillRect(image.rect(),shade);p.setPen(Qt::NoPen);p.setBrush(figure);p.drawEllipse(QPointF(48,38),17,19);p.drawEllipse(QRectF(14,62,68,70));}
    QByteArray bytes;QBuffer buffer(&bytes);buffer.open(QIODevice::WriteOnly);image.save(&buffer,"jpeg",82);
    return {QDateTime::currentMSecsSinceEpoch()-3600000,bytes};
}
}
int main(int argc,char** argv){
    QApplication app(argc,argv);need(argc==3,"Usage: pgn-social-merit-capture <golds.json> <folder>");app.setFont(QFont("Segoe UI",10));
    QCoreApplication::setOrganizationName("pgn-merit-pictures");QCoreApplication::setApplicationName("trial");
    QTemporaryDir temp;need(temp.isValid(),"No temporary folder");
    QSettings::setDefaultFormat(QSettings::IniFormat);QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,temp.path());
    const QString out=QString::fromLocal8Bit(argv[2]);need(QDir().mkpath(out),"No folder for the pictures");
    QFile file(QString::fromLocal8Bit(argv[1]));need(file.open(QIODevice::ReadOnly),"No Golds");
    QVector<ChainGold> golds;
    for(const auto line:QJsonDocument::fromJson(file.readAll()).array()){
        const auto row=line.toArray();ChainGold gold;gold.height=row[0].toInt();gold.block=row[1].toString();gold.time=row[2].toInteger();gold.owner=row[3].toString();
        gold.merit=row[4].toDouble();gold.ticket=row[5].toString();gold.gap=row[6].toInteger();gold.judged=true;gold.first=row[7].toInt();gold.best=row[8].isNull()?-1:row[8].toDouble();
        gold.rosettes={1,gold.height%3,gold.height%5,gold.height%7};golds.append(gold);
    }
    need(golds.size()>100,"Too few Golds");
    struct Person{const char *script,*id,*name;};
    const Person people[]={{"0014a43236e5c075e6a142aabe34261a32c2a6c857e6","10df31f4aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaac46dbf","Rob44444uk"},
        {"0014ee5fe2c000fae8b2573d4f80fd08e919509a7198","9fd0b2d3aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa1b2c3","Wizz"},
        {"0014592e0de080ddb2aba19b9a1423a25b4e9cd039f9","cc9ebe52aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaad4e5f6","Benxy"},
        {"00141ee2bfcd751bad939cf33d24814c181abe704e0b","71a55a2baaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa071829","zaphodBeebs"}};
    const auto faces=std::make_shared<const QHash<QString,Face>>(QHash<QString,Face>{{people[1].script,portrait("#2b7a78","#def2f1")}});
    const QString genesis(64,'a');
    Services services;
    services.read=[&](ReadRequest request,Services::Reply done){
        Snapshot s;s.identity=request.identity;s.section=request.section;s.window=request.window;s.authenticated=true;s.source="Pictures";s.observedUtc=QDateTime::currentDateTimeUtc();
        if(request.section==Section::Chat){
            s.channel=request.channel.isEmpty()?QString("general"):request.channel;s.faces=faces;s.chatSend=SendAvailability{true,{}};QVector<Channel> rooms;QVector<Participant> present;
            for(const char* room:{"general","mining","support","testers","research","lounge"})rooms.append({room,room,"Prime gaps, mining and the network"});
            rooms.append({"records-golds","merit-records","Chain records",0,"On the chain"});rooms.append({"golds","golds","Every Gold of the chain",0,"On the chain"});
            for(const auto& who:people)present.append({who.script,who.name,"Online",{}});
            s.channels=rooms;s.participants=present;
            if(s.channel=="general"){int age=90;for(const char* text:{"The merit 35.86 of Tuesday still holds.","Congratulations Robert! That gap of 1,666 was a beauty.","My card found its first Gold tonight.","Welcome! Look at merit-records: every record has its card there."}){
                const auto& who=people[age%4];Entry e;e.id=QString("%1").arg(age,64,10,QChar('0'));e.author=who.name;e.authorId=who.script;e.body=text;e.createdUtc=QDateTime::currentDateTimeUtc().addSecs(-60*age);s.entries.append(e);age-=17;}}
        }else if(request.section==Section::Miners)for(const auto& who:people){Miner m;m.id=who.id;m.name=who.name;m.profileScript=who.script;s.miners.append(m);}
        done(s,{});
    };
    ui::SocialView view(temp.filePath("drafts.json"),services);
    view.setLeaderboardCacheScope(temp.path(),genesis);view.resize(1370,760);view.show();view.setIdentity({genesis,people[1].script});view.selectSection(Section::Miners);
    const auto settle=[&]{for(int i=0;i<30;++i)app.processEvents(QEventLoop::AllEvents,5);};
    settle();view.selectSection(Section::Chat);settle();
    auto* rail=view.findChild<QListWidget*>("pgn-social-chat-channels");need(rail,"No rail");
    const auto save=[&](const QString& name){settle();need(view.grab().save(out+"/"+name+".png"),"A picture was not saved");};
    const auto go=[&](const QString& id,int thread){for(int r=0;r<rail->count();++r){auto* item=rail->item(r);const auto window=item->data(ui::ChannelRecordWindowRole);
        if(thread<0?item->data(Qt::UserRole).toString()==id&&!window.isValid():window.isValid()&&window.toInt()==thread){rail->setCurrentItem(item);emit rail->itemActivated(item);settle();return;}}need(false,"No such channel");};
    // Before the blocks are read, and always on a Light Miner.
    go("records-golds",-1);save("no-blocks");go({},2);save("no-blocks-today");
    view.setChainGolds(golds);settle();
    for(const QSize size:{QSize(1165,524),QSize(1370,995),QSize(820,760)}){
        const auto tail=QString("-%1x%2").arg(size.width()).arg(size.height());view.resize(size);
        go("records-golds",-1);save("page"+tail);
        go({},0);save("all-time"+tail);go({},1);save("week"+tail);go({},2);save("today"+tail);
        go("golds",-1);save("golds"+tail);go("general",-1);save("general"+tail);
    }
    // A record falls while the page is open: its Gold joins the chain, and every instant below comes from it.
    view.resize(1370,995);go("records-golds",-1);
    ChainGold record=golds.last();record.height+=1;record.block=QString(64,'f');record.time=QDateTime::currentSecsSinceEpoch()-20;record.owner=people[1].script;record.merit=36.42;record.gap=1692;record.best=golds.last().best;record.ticket="1466";
    auto* page=static_cast<ui::SocialMeritPage*>(view.findChild<QWidget*>("pgn-social-merit-page"));need(page,"No page");
    golds.append(record);view.setChainGolds(golds);need(page->moving(),"A record that falls moves nothing");
    for(const int ms:{250,600,1100,1700,2400}){page->hold(ms);save(QString("falls-%1").arg(ms,4,10,QChar('0')));}
    page->hold(100000);save("fallen");
    go("general",-1);record.height+=1;record.block=QString(64,'e');record.merit=36.9;record.best=36.42;golds.append(record);view.setChainGolds(golds);save("rail-unread");
    std::printf("Pictures saved\n");return 0;
}
