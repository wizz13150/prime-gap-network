#pragma once

#include "social_news_relay_fixture.h"
#include "ui/social_news_widget.h"
#include "ui/social_view.h"
#include <QApplication>
#include <QClipboard>
#include <QTabWidget>
#include <limits>

namespace pgn::test::newscheck {
using namespace newsfixture;
using namespace social::news;

inline void rules(){
    const auto owner=actor('1'),mod=actor('2'),admin=actor('3'),member=actor('4');
    const auto start=QDateTime::currentMSecsSinceEpoch()-10000;
    auto defaults=gov::defaults({owner});defaults.grants[mod].insert("moderator");defaults.grants[admin].insert("administrator");
    defaults.grants[member].insert("custom");defaults.roles.insert("custom",defaults.roles.value("administrator"));
    require(defaults.newsRank(owner)==3&&defaults.newsRank(admin)==2&&defaults.newsRank(mod)==1&&defaults.newsRank(member)==0,"rank comes from built-in role IDs, not Admin on custom role");
    const Row row{QString(64,'a'),QString(64,'b'),admin,{}, {"Scheduled notice",{},start+100,start+2000},start,0,start,1,2,false};
    const auto remove=[&](QString who){return Event{Action::Remove,row.id,row.proof,QString(64,'c'),who,start+101,0,2,row.content,row.author};};
    require(!refusal(remove(mod),&row,1,2,true).isEmpty(),"moderator cannot remove an administrator's announcement");
    require(refusal(remove(admin),&row,2,2,true).isEmpty()&&refusal(remove(owner),&row,3,2,true).isEmpty(),"administrator and owner can remove");
    auto publish=remove(admin);publish.action=Action::Publish;publish.previous.clear();publish.proof=QString(64,'1');publish.created=start;publish.revision=1;
    auto edit=publish;edit.action=Action::Edit;edit.previous=publish.proof;edit.proof=QString(64,'2');edit.created=start+1;edit.revision=2;
    auto concurrent=edit;concurrent.proof=QString(64,'3');concurrent.created=start+2;edit.created=start+3;
    auto withdrawal=remove(owner);withdrawal.previous=edit.proof;withdrawal.revision=3;
    Book book;for(const auto& record:{publish,edit,withdrawal})book.add(record);
    const auto rank=[&](const QString& who,qint64){return Authority{defaults.newsRank(who),0};};
    const auto neverLost=[](const Row&,qint64){return false;};
    require(book.resolve(rank,neverLost).first().removed,"valid removal");
    book.add(concurrent);
    require(book.resolve(rank,neverLost).first().removed,"concurrent edit cannot undo valid removal");
    auto projection=gov::resolve({{QString(64,'a'),owner,start,{gov::ops::grant(mod,"moderator")}}},{owner},{},true);
    const auto at=start+1000;const auto parts=gov::parts(gov::pictureOps(projection,at));
    QVector<gov::Event> saved{{QString(64,'a'),owner,start,{gov::ops::grant(mod,"moderator")}}};QVector<gov::Event> snapshots;
    for(int i=0;i<parts.size();++i)snapshots.append({digest(QByteArray::number(i)),owner,at+i+1,parts.at(i),QString(64,'d'),int(parts.size()),i,at});
    auto compact=gov::resolve(snapshots,{owner},{},true);saved.append(snapshots);
    require(compact.snapshotAt==at,"real compacted governance picture");
    gov::extendNewsHistory(compact,saved,{owner},{});
    require(!compact.newsRanks.value(mod).isEmpty()&&compact.newsRanks.value(mod).first().at==start,"compaction preserves original signed mandate");
}

inline void transport(const QString& temp){
    Relay relay;
    const auto at=QDateTime::currentMSecsSinceEpoch()-10000;
    const auto owner=actor('1'),mod=actor('2'),admin=actor('3'),member=actor('4');
    const auto context=relay.context(owner,temp+"/roles.json");
    relay.ruling(gov::ops::grant(mod,"moderator"),at);
    relay.ruling(gov::ops::grant(admin,"administrator"),at+1);
    const auto record=[&](QString who,int serial,qint64 mandate,qint64 time,QString body,QString signature={}){
        const Event event{Action::Publish,digest(QByteArray::number(serial)),{},{},who,time,mandate,1,
            {std::move(body),{"page","Chat"},time,time+7*day},who};
        relay.add(relay.packet(who,channel,canonical(encode(event)),time),signature);
    };
    record(mod,1,at,at+10,"First live announcement");
    record(admin,2,at+1,at+20,"Latest live announcement");
    record(member,3,0,at+30,"Unauthorized announcement");
    record(owner,4,0,at+40,"Bad proof","forged-proof");
    const auto path=temp+"/outbox.json";
    {
        CoreSocialService service(context,relay.crypto(),relay.rpc(),path);service.start();
        auto api=service.services();int resets=0;
        QObject::connect(service.newsFeed(),&QAbstractItemModel::modelReset,&service,[&]{++resets;});
        const auto verified=waitFor([&]{return api.readNews(context.identity).writable&&service.newsFeed()->rows().size()==2;});
        if(!verified){const auto view=api.readNews(context.identity);std::fprintf(stderr,"News state: %lld rows, %d active, %d verified, %s\n",
            static_cast<long long>(view.rows.size()),service.newsFeed()->rowCount(),relay.verifications,qPrintable(view.reason));}
        require(verified,"verify signed announcement and exact built-in roles");
        require(service.newsFeed()->rows().front().content.text=="Latest live announcement","live starts descending");
        require(resets>0,"Home update signal");
        const auto now=QDateTime::currentMSecsSinceEpoch();
        Request publish{Action::Publish,{},{},{"Signed owner message",{"ticket","812"},0,now+7*day}};
        bool confirmed=false;api.writeNews(context.identity,publish,[&](QString error){require(error.isEmpty(),"confirmed publish");confirmed=true;});
        require(relay.sent==1&&!confirmed,"queued is not confirmed or retried");
        relay.add(relay.submitted);relay.add(relay.submitted);
        require(waitFor([&]{return confirmed;}),"signed local echo");
        require(api.readNews(context.identity).rows.size()==3&&relay.sent==1,"idempotent publication");
        relay.standalone=true;
        require(waitFor([&]{return !api.readNews(context.identity).writable&&service.newsFeed()->rows().isEmpty();}),"local Core without peers is offline for News");
        relay.standalone=false;
        relay.offline=true;
        require(waitFor([&]{return !api.readNews(context.identity).writable;}),"offline disclosure");
        bool refused=false;api.writeNews(context.identity,publish,[&](QString error){refused=!error.isEmpty();});
        require(refused&&service.newsFeed()->rows().isEmpty(),"offline no official display or write");
        relay.offline=false;
        relay.ruling(gov::ops::revoke(mod,"moderator"),QDateTime::currentMSecsSinceEpoch()-10);
        relay.ruling(gov::ops::grant(mod,"moderator"),QDateTime::currentMSecsSinceEpoch()-5);
        require(waitFor([&]{const auto rows=api.readNews(context.identity).rows;return rows.size()==3&&rows.back().removed;}),"revoke and regrant together never resurrect");
        require(relay.sent==1&&service.newsFeed()->rows().size()==2,"no reconnect replay");
    }
    relay.rows={};relay.generation=QString(64,'c');
    {
        CoreSocialService service(context,relay.crypto(),relay.rpc(),path);service.start();
        require(waitFor([&]{return service.newsFeed()->rows().size()==2;}),"signed shelf survives empty relay generation and restart");
    }
    {
        const auto modContext=relay.context(mod,temp+"/roles.json");
        relay.holdSign=true;
        CoreSocialService service(modContext,relay.crypto(),relay.rpc(),temp+"/mod-outbox.json");service.start();auto api=service.services();
        require(waitFor([&]{return api.readNews(modContext.identity).writable;}),"restored moderator grant");
        bool refused=false;
        api.writeNews(modContext.identity,{Action::Publish,{},{},{"Draft",{},0,at+day}},[&](QString error){refused=!error.isEmpty();});
        require(bool(relay.resumeSignature),"signing started under valid role");
        relay.ruling(gov::ops::revoke(mod,"moderator"),QDateTime::currentMSecsSinceEpoch());
        require(waitFor([&]{return api.readNews(modContext.identity).rank==0;}),"role lost during signing");
        relay.resumeSignature();require(refused&&relay.sent==1,"no submission with stale authority");
    }
}

// Stands in front of the page assets/audit3d/news.html: keeps what it is told, says what a person asks.
class Page final:public ui::LocalPage{
public:
    QVector<QJsonObject> packets;int starts=0;
    void start()override{++starts;}
    void present(const QJsonObject& packet)override{packets.append(packet);}
    QJsonObject last(const QString& key)const{for(auto it=packets.crbegin();it!=packets.crend();++it)if(it->contains(key))return it->value(key).toObject();return {};}
    void ask(QJsonObject asked){onCommand(asked);}
};

inline void widgets(QApplication& app,const QString& temp){
    const auto identity=Relay{}.context(actor('1')).identity;
    const auto at=QDateTime::currentMSecsSinceEpoch();
    int rank=3;bool online=true;QVector<Row> rows;QVector<Request> requests;QVector<Link> opened;std::function<void(QString)> answer;
    const auto make=[&](int serial,int who){return Row{digest(QByteArray::number(serial)),digest(QByteArray::number(serial+10000)),actor(char('4'-who)),"Nora",
        {QString("Announcement %1").arg(serial),{"block","1140"},at-10000,at+day},at,0,at,1,who,false};};
    rows={make(1,3),make(2,1)};
    Services services;
    services.readNews=[&](Identity who){return who==identity?View{rank,online&&rank,online?QString{}:QString("Offline"),rows}:View{};};
    services.writeNews=[&](Identity who,Request request,auto done){require(who==identity,"signed by the verified identity");requests.append(std::move(request));answer=done;};
    services.refreshNews=[&](Identity who,auto done){require(who==identity,"refresh of the verified identity");rows.append(make(3,2));done({});};
    services.openNewsLink=[&](const Link& link){opened.append(link);};
    const auto file=temp+"/news-draft.json";
    const QJsonObject form{{"draft",QJsonObject{{"title","The search is back at 1.48 × 10²⁰."},{"kind","Updates"}}}};
    const QJsonObject content{{"title","The search is back at 1.48 × 10²⁰."},{"kind","Page"},{"value","Updates"},{"start",0},{"end",double(at+7*day)}};
    {
        auto* page=new Page;
        auto* links=new Page;
        ui::SocialView window(file,services);window.setPages(page,links);window.resize(1540,1080);window.setIdentity(identity);window.show();
        require(page->starts==0,"the page starts when News is opened");
        window.selectSection(Section::News);app.processEvents();
        auto* tabs=window.findChild<QTabWidget*>("pgn-social-sections");
        require(tabs->currentIndex()==5&&page->starts==1&&page->packets.isEmpty(),"News reached by normal navigation");
        page->onReady();
        auto view=page->last("view");
        require(page->packets.first().value("identity")==identity.subject&&view.value("rank")==3&&view.value("writable")==true,"the page knows who writes");
        require(view.value("rows").toArray().size()==2&&page->packets.first().value("faces").toArray().size()==2,"every announcement and every author");
        const auto row=view.value("rows").toArray().at(1).toObject();
        require(row.value("kind")=="block"&&row.value("value")=="1140"&&row.value("rank")==1&&!row.value("author").toString().isEmpty(),"the facts of an announcement");
        const auto told=page->packets.size();window.refresh();require(page->packets.size()==told,"an identical reading tells the page nothing");

        page->ask({{"action","draft"},{"form",form}});
        page->ask({{"action","write"},{"write","publish"},{"content",content}});
        require(requests.size()==1&&requests[0].action==Action::Publish&&requests[0].content.link==Link{"page","Updates"}&&requests[0].content.end==at+7*day,"publication request");
        answer("The network did not answer.");
        require(page->last("written").value("error")=="The network did not answer.","a failure is told");
        page->ask({{"action","write"},{"write","publish"},{"content",content}});
        require(requests.size()==2&&requests[1].id==requests[0].id&&idValid(requests[0].id),"trying again never publishes twice");
        answer({});
        require(page->last("written").value("error").toString().isEmpty(),"the network has it");
        page->ask({{"action","write"},{"write","publish"},{"content",content}});
        require(requests[2].id!=requests[0].id,"the next announcement is another one");answer({});
        page->ask({{"action","write"},{"write","publish"},{"content",content}});
        const auto late=requests.back().id;answer("The node has not confirmed yet.");
        auto held=make(9,3);held.id=late;rows.append(held);window.refresh();
        page->ask({{"action","write"},{"write","publish"},{"content",content}});
        require(requests.back().id!=late,"an announcement confirmed late does not hold the next one");answer({});rows.removeLast();
        const auto first=rows[0];
        const std::array<std::pair<const char*,Action>,3> actions{{{"edit",Action::Edit},{"extend",Action::Extend},{"remove",Action::Remove}}};
        for(const auto& [name,action]:actions){
            page->ask({{"action","write"},{"write",name},{"id",first.id},{"proof",first.proof},{"content",content}});
            require(requests.back().action==action&&requests.back().id==first.id&&requests.back().previous==first.proof,name);answer({});
        }
        const auto sent=requests.size();page->ask({{"action","write"},{"write","unknown"}});require(requests.size()==sent,"an unknown request is not sent");

        page->ask({{"action","open"},{"kind","Block"},{"value","1140"}});
        page->ask({{"action","open"},{"kind","Page"},{"value","https://example.test/"}});
        require(opened==QVector<Link>{{"block","1140"}},"only destinations inside Horizon open");
        page->ask({{"action","refresh"},{"token",7}});
        require(page->last("refreshed").value("token")==7&&page->last("view").value("rows").toArray().size()==3,"Refresh reads again, then answers");

        online=false;window.refresh();require(page->last("view").value("writable")==false&&page->last("view").value("reason")=="Offline","offline is told");
        online=true;rank=0;window.refresh();require(!tabs->isTabVisible(5)&&tabs->isTabVisible(4)&&tabs->currentIndex()==0,"role loss hides News");
        rank=3;window.refresh();require(tabs->isTabVisible(5),"role recovery shows News");
        rows.clear();for(int i=0;i<1000;++i)rows.append(make(i,3));
        // The best of a few: a busy computer slows some of them, a slow page slows them all.
        qint64 fastest=std::numeric_limits<qint64>::max();for(int turn=0;turn<20&&fastest>=250;++turn){QElapsedTimer clock;clock.start();window.refresh();fastest=std::min(fastest,clock.elapsed());}
        const auto bytes=QJsonDocument(page->packets.last()).toJson(QJsonDocument::Compact).size();
        std::printf("News, 1,000 announcements: %lld ms, %lld kB\n",static_cast<long long>(fastest),static_cast<long long>(bytes/1000));
        require(fastest<250&&page->last("view").value("rows").toArray().size()==1000,"a thousand announcements");
        require(links->starts==0,"Links starts when it is opened");
        window.selectSection(Section::Links);app.processEvents();
        require(tabs->currentIndex()==4&&links->starts==1,"Links reached by normal navigation");
        auto* clipboard=QGuiApplication::clipboard();clipboard->setText("kept");
        for(const auto* refused:{"http://example.test/","file:///etc/passwd","https://user@example.test/","https:///nowhere","PGN"})links->ask({{"action","copy"},{"value",refused}});
        require(clipboard->text()=="kept","only a plain https address is taken from the page");
        links->ask({{"action","copy"},{"value","https://riecoin.xyz"}});require(clipboard->text()=="https://riecoin.xyz","the address is copied");
        links->ask({{"action","section"},{"value",2}});require(tabs->currentIndex()==3,"Alt+2 leaves the page for the ranking");
        links->ask({{"action","section"},{"value",9}});require(tabs->currentIndex()==3,"no ninth section");
        rank=0;window.refresh();window.selectSection(Section::Links);require(tabs->currentIndex()==4&&!tabs->isTabVisible(5),"everybody sees Links");
        page->onError("late");require(page->isVisibleTo(page->parentWidget()),"a late error keeps the page");
    }
    auto* page=new Page;ui::SocialView reopened(file,services);reopened.setPages(page,new Page);reopened.setIdentity(identity);page->onReady();
    require(page->last("form")==form,"the draft reopens under the same identity");
    auto* broken=new Page;ui::SocialView without(file,services);without.setPages(broken,new Page);without.setIdentity(identity);broken->onError("no component");
    const auto* message=without.findChild<QLabel*>("pgn-news-message");
    require(message&&message->text().startsWith("News cannot be shown")&&broken->isHidden(),"a missing web component is said");
}
} // namespace pgn::test::newscheck
