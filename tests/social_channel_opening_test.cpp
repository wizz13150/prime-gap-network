// Alex 20 Dec 2026, 22:55: every channel, the chain's ones and the empty ones too, opens on its latest message, and a
// Gold card names its miner from the start (a restart keeps the names learnt from the node).
#include "ui/social_view.h"
#include "social/social_channels.h"
#include <QApplication>
#include <QListWidget>
#include <QPushButton>
#include <QTableWidget>
#include <QScrollBar>
#include <QTemporaryDir>
#include <QTimer>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QElapsedTimer>
#include <iostream>
#include <stdexcept>
using namespace pgn;
static int checks=0;
static void need(bool condition,const std::string& message){++checks;if(!condition)throw std::runtime_error(message);}
static social::Identity A(){return {QString(64,'a'),"SYNTHETIC-ACCOUNT-A"};}
static void settle(int ms=250){QElapsedTimer t;t.start();while(t.elapsed()<ms){QApplication::processEvents();}}
static bool atLatest(QListWidget* list){int last=-1;for(int r=list->count()-1;r>=0;--r)if(!list->item(r)->isHidden()){last=r;break;}
    if(last<0)return true;return list->verticalScrollBar()->maximum()-list->verticalScrollBar()->value()<=2&&list->visualItemRect(list->item(last)).bottom()<=list->viewport()->height();}
int main(int argc,char** argv){
    qputenv("QT_QPA_PLATFORM","offscreen");QApplication app(argc,argv);
    try{
        QTemporaryDir temp;
        social::Services services{[](social::ReadRequest request,social::Services::Reply reply){
            QTimer::singleShot(0,[request,reply]{
                social::Snapshot s;s.identity=request.identity;s.section=request.section;s.window=request.window;s.authenticated=true;s.source="SYNTHETIC CHANNEL OPENING FIXTURE";s.observedUtc=QDateTime::currentDateTimeUtc();
                if(request.section==social::Section::Chat){s.channel=request.channel.isEmpty()?"global":request.channel;s.channels=social::shippedChannels();
                    if(s.channel!="research"&&s.channel!="golds"&&s.channel!="records-golds")
                        for(int n=60;n>0;--n)s.entries.append({QString("%1-%2").arg(s.channel).arg(n),QString("Author %1").arg(n%5),{},QString("Message %1 of %2").arg(61-n).arg(s.channel),QDateTime::currentDateTimeUtc().addSecs(-n*400),{},{},{}});}
                reply(s,{});});}};
        // A restart: the names learnt from the node before it are on disk, the ranking is not read yet.
        QDir().mkpath(temp.path()+"/leaderboard/"+A().genesis);
        {QFile names(temp.path()+"/leaderboard/"+A().genesis+"/chain-card-names.json");need(names.open(QIODevice::WriteOnly),"names file");
         names.write(QJsonDocument(QJsonObject{{"schema","PGN_SOCIAL_CHAIN_CARD_NAMES_V1"},{"genesis",A().genesis},{"signers",QJsonArray{
             QJsonObject{{"script","0014a43236e5c075e6a142aabe34261a32c2a6c857e6"},{"id",QString(64,'1')},{"name","Rob44444uk"}},
             QJsonObject{{"script","0014ee5fe2c000fae8b2573d4f80fd08e919509a7198"},{"id",QString(64,'2')},{"name","wizz-rtx"}}}}}).toJson());}
        ui::SocialView view(temp.path()+"/drafts.json",services);view.setLeaderboardCacheScope(temp.path()+"/leaderboard",A().genesis);view.resize(1280,760);view.show();view.setIdentity(A());settle(400);
        QVector<social::ChainGold> golds;
        for(int h=300;h<500;++h){social::ChainGold g;g.height=h;g.block=QString("%1").arg(h,64,16,QChar('0'));g.time=1797700000+h*600;g.owner=h%2?"0014a43236e5c075e6a142aabe34261a32c2a6c857e6":"0014ee5fe2c000fae8b2573d4f80fd08e919509a7198";
            g.merit=28.0+(h%7)*0.3;g.gap=1300+h%90;g.rosettes={1,0,0,0};g.judged=true;g.first=h<302;g.best=-1;golds.append(g);}
        view.setChainGolds(golds);settle();
        auto* channels=view.findChild<QListWidget*>("pgn-social-chat-channels");need(channels,"no channel list");
        auto* list=view.findChild<QListWidget*>("pgn-social-list-0");need(list,"no chat list");
        QStringList order;for(int r=0;r<channels->count();++r){const auto id=channels->item(r)->data(Qt::UserRole).toString();if(!id.isEmpty())order<<id;}
        need(order.contains("golds")&&order.contains("global"),"golds or general missing: "+order.join(",").toStdString());
        if(qEnvironmentVariableIsSet("TRACE")){QObject::connect(list->verticalScrollBar(),&QScrollBar::valueChanged,[list](int v){std::cout<<"    value "<<v<<" max "<<list->verticalScrollBar()->maximum()<<" rows "<<list->count()<<"\n";});
            QObject::connect(list->verticalScrollBar(),&QScrollBar::rangeChanged,[list](int,int m){std::cout<<"    range max "<<m<<" value "<<list->verticalScrollBar()->value()<<" rows "<<list->count()<<"\n";});}
        // Twice round every channel, from a long conversation into another, scrolled to its top before leaving it.
        for(int round=0;round<2;++round)for(const auto& id:order){
            if(channels->currentItem()&&channels->currentItem()->data(Qt::UserRole).toString()==id)continue;
            list->verticalScrollBar()->setValue(0);settle(50);
            for(int r=0;r<channels->count();++r)if(channels->item(r)->data(Qt::UserRole).toString()==id){channels->setCurrentRow(r);emit channels->itemClicked(channels->item(r));break;}
            settle(400);int shown=0;for(int r=0;r<list->count();++r)shown+=!list->item(r)->isHidden();
            need(atLatest(list),QString("channel %1 opened away from its latest message (%2 rows, value %3 of %4)").arg(id).arg(shown).arg(list->verticalScrollBar()->value()).arg(list->verticalScrollBar()->maximum()).toStdString());
            if(id=="golds"){int rob=0,wizz=0,unnamed=0;for(int r=0;r<list->count();++r){const auto text=list->item(r)->text();rob+=text.contains("Rob44444uk");wizz+=text.contains("wizz-rtx");unnamed+=text.contains("Miner 0014")||text.contains("Miner a432")||text.contains("Miner ee5f");}
                need(rob==100&&wizz==100&&unnamed==0,QString("golds cards unnamed: Rob %1, wizz %2, without a name %3").arg(rob).arg(wizz).arg(unnamed).toStdString());}
            std::cout<<"  "<<id.toStdString()<<" : "<<shown<<" rows, at the latest\n";}
        // A first start, nothing learnt yet: the Golds with an unknown miner make the ranking be read once (it gives the names).
        {QTemporaryDir fresh;int rankings=0;
         social::Services counting{[&rankings](social::ReadRequest request,social::Services::Reply reply){if(request.section==social::Section::Miners)++rankings;
             QTimer::singleShot(0,[request,reply]{social::Snapshot s;s.identity=request.identity;s.section=request.section;s.window=request.window;s.authenticated=true;s.source="SYNTHETIC";s.observedUtc=QDateTime::currentDateTimeUtc();
                 if(request.section==social::Section::Chat){s.channel="global";s.channels=social::shippedChannels();}reply(s,{});});}};
         ui::SocialView first(fresh.path()+"/drafts.json",counting);first.setLeaderboardCacheScope(fresh.path()+"/leaderboard",A().genesis);first.resize(1280,760);first.show();first.setIdentity(A());settle(300);
         const int before=rankings;first.setChainGolds(golds);settle(300);first.setChainGolds(golds);settle(200);
         need(rankings==before+1,QString("unnamed Golds asked the ranking %1 times, once expected").arg(rankings-before).toStdString());}
        // The Top 100 after a restart: the node has given no name yet, the names on disk are shown (Alex, 22 Dec 2026).
        {QVector<social::RankedRange> ranges(2);ranges[0].owner="0014a43236e5c075e6a142aabe34261a32c2a6c857e6";ranges[1].owner="0014ee5fe2c000fae8b2573d4f80fd08e919509a7198";
         ui::SocialView restarted(temp.path()+"/drafts-2.json",services);restarted.setLeaderboardCacheScope(temp.path()+"/leaderboard",A().genesis);restarted.resize(1280,760);restarted.show();
         restarted.setRankedRangeReader([&](qint64){return std::optional(ranges);});restarted.findChild<QPushButton*>("pgn-social-mode-ranges")->click();settle(100);
         auto* table=restarted.findChild<QTableWidget*>("pgn-social-record-ranges");need(table&&table->rowCount()==2,"no Top 100 rows");
         QString shown;for(int r=0;r<2;++r)for(int c=0;c<table->columnCount();++c)if(auto* item=table->item(r,c))shown+=item->text()+"|"+item->data(Qt::AccessibleDescriptionRole).toString()+"|";
         need(shown.contains("Rob44444uk")&&shown.contains("wizz-rtx")&&!shown.contains("Miner 0014"),"Top 100 without its names after a restart: "+shown.toStdString());}
        std::cout<<"PASS "<<checks<<" channel opening checks\n";return 0;
    }catch(const std::exception& e){std::cout<<"FAIL after "<<checks<<": "<<e.what()<<"\n";return 1;}
}
