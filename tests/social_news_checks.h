#pragma once

#include "social_news_relay_fixture.h"
#include "ui/social_news_widget.h"
#include "ui/social_view.h"
#include <QApplication>
#include <QTabWidget>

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

inline void widgets(QApplication& app,const QString& temp,const QString& capture){
    const auto identity=Relay{}.context(actor('1')).identity;
    int rank=3,writes=0;bool online=true;
    QVector<Request> requests;
    QVector<Row> rows;
    const auto at=QDateTime::currentMSecsSinceEpoch();
    const auto make=[&](int serial,int rank,qint64 start,qint64 end,bool removed=false){
        return Row{digest(QByteArray::number(serial)),digest(QByteArray::number(serial+10000)),actor(char('4'-rank)),
            QStringList{"Member","Nora","Kai","Wizz"}.value(rank),
            {QString("Maintenance and network update %1").arg(serial),{"page","Updates"},start,end},at+serial,0,at+serial,1,rank,removed};
    };
    const auto sample=[&](int serial,int who,const QString& headline,qint64 start,qint64 end,Link link,bool removed=false){
        auto row=make(serial,who,at+start,at+end,removed);
        row.content.text=headline;row.content.link=std::move(link);return row;
    };
    const qint64 hour=day/24;
    const QVector<Row> examples{
        sample(12,3,"Horizon Beta 148 arrives tomorrow",day,8*day,{"page","Updates"}),
        sample(13,3,"Welcome to our new miners. Say hello in the chat.",-5*hour,7*day-5*hour,{"page","Chat"}),
        sample(9,1,"Join the next audit session",day+7*hour/2,day+11*hour/2,{"page","Chat"}),
        sample(8,3,"Block 1140 is ready to explore",-3*hour/2,0,{"block","1140"}),
        sample(7,2,"The holiday leaderboard is open",-day-5*hour/2,-5*hour/2,{"page","Leaderboard"}),
        sample(6,1,"Chat maintenance cancelled",-40*hour,-39*hour,{"page","Chat"},true),
        sample(5,3,"Ticket 812 has been audited",-143*hour/2,-141*hour/2,{"ticket","812"})
    };
    rows=examples;
    Services services;
    services.readNews=[&](Identity who){return who==identity?View{rank,online&&rank,online?QString{}:QString("Offline · No automatic sends"),rows}:View{};};
    services.writeNews=[&](Identity who,Request request,auto done){
        require(who==identity&&online&&rank&&request.content.link.valid(),"validated editor request");
        ++writes;requests.append(std::move(request));done({});
    };
    services.refreshNews=[&](Identity who,auto done){
        require(who==identity,"refresh uses the verified identity");
        QTimer::singleShot(520,[done=std::move(done)]{done({});});
    };
    ui::SocialView window(temp+"/news-draft.json",services);window.resize(1540,1080);window.setIdentity(identity);window.show();
    window.selectSection(Section::News);app.processEvents();
    auto* tabs=window.findChild<QTabWidget*>("pgn-social-sections");require(tabs->currentIndex()==4,"News reached by normal navigation");
    auto* text=window.findChild<QTextEdit*>("news-text");auto* link=window.findChild<QComboBox*>("news-link");
    auto* target=window.findChild<QLineEdit*>("news-destination");auto* publish=window.findChild<QPushButton*>("news-publish");
    require(text->hasFocus(),"framed editor focused on entry");
    const auto shot=[&](const QString& name){app.processEvents();if(capture.isEmpty())return;
        require(QDir().mkpath(capture)&&window.grab().save(capture+"/"+name+".png"),"offscreen capture");};
    rows.clear();window.refresh();shot("qt-empty-1540");
    rows=examples;window.refresh();
    text->setPlainText(QStringLiteral("The search is back at 1.48 × 10²⁰. Update to keep mining."));
    link->setCurrentText("Updates");shot("qt-writing-1540");
    const auto* history=window.findChild<QLabel*>("news-history-count");
    require(history&&history->text()=="7","history count on the normal entry point");
    for(int width:{800,990,1210,1540}){
        window.resize(width,width==800?715:width<=1210?900:1080);app.processEvents();
        std::printf("News viewport request %d px, realised %d × %d, minimum %d px\n",
            width,window.width(),window.height(),window.minimumWidth());
        std::fflush(stdout);
        require(window.width()==width,"requested viewport realised");shot(QString("qt-width-%1").arg(width));
    }
    link->setCurrentText("Ticket");target->setText("https://example.test/");require(!publish->isEnabled(),"external destination refused");
    target->setText("812");require(publish->isEnabled()&&window.findChild<QPushButton*>("news-preview-link")->text()=="Ticket #812","internal destination preview");
    publish->click();require(writes==0,"first activation requests confirmation");
    window.findChild<QPushButton*>("news-confirm-publication")->click();require(writes==1,"confirmed action");
    rows.prepend(sample(15,3,"The search is back at 1.48 × 10²⁰. Update to keep mining.",0,7*day,{"page","Updates"}));
    window.refresh();shot("qt-published-1540");
    auto longText=QString(241,'a');text->setPlainText(longText);shot("qt-long-1540");
    require(text->toPlainText()==longText&&!publish->isEnabled()&&window.findChild<QLabel*>("news-count")->text().contains("1 character too many"),"overflow remains intact");
    text->setPlainText("one\ntwo\nthree\nfour");
    require(!publish->isEnabled()&&window.findChild<QLabel*>("news-count")->text().contains("1 line too many"),"extra visual line counted");
    rows=examples;text->setPlainText(QStringLiteral("The search is back at 1.48 × 10²⁰. Update to keep mining."));
    link->setCurrentText("Updates");online=false;window.refresh();shot("qt-offline-1540");
    const auto* offlineRemove=window.findChild<QPushButton*>("news-remove");
    require(!publish->isEnabled()&&offlineRemove&&offlineRemove->isVisible()&&!offlineRemove->isEnabled(),"offline editor and visible disabled actions");
    text->setPlainText("Draft retained");
    rank=0;window.refresh();require(!tabs->isTabVisible(4)&&tabs->currentIndex()==0&&text->toPlainText()=="Draft retained","role loss keeps draft and hides tab");shot("qt-role-removed-1540");
    rank=3;online=true;window.refresh();window.selectSection(Section::News);require(text->toPlainText()=="Draft retained","role recovery restores draft");
    rows={make(5,3,at-10000,QDateTime::currentMSecsSinceEpoch()+1800)};window.refresh();app.processEvents();
    auto* remove=window.findChild<QPushButton*>("news-remove");require(remove&&remove->isVisible(),"owner row action");remove->click();shot("qt-remove-1540");
    require(waitFor([&]{return QDateTime::currentMSecsSinceEpoch()>rows[0].content.end+1000;}),"announcement expired during inline confirmation");
    const auto* yes=window.findChild<QPushButton*>("news-confirm-action");require((!yes||!yes->isVisible())&&writes==1,"expiry cancels inline confirmation");
    rows=examples;rows.prepend(sample(18,2,"Scheduled maintenance is complete. Check Updates.",-30000,day,{"page","Updates"}));
    window.refresh();shot("qt-two-1540");
    auto otherOwner=sample(19,3,"An announcement from a second owner.",day,2*day,{});
    otherOwner.author=actor('9');rows.prepend(otherOwner);
    for(const int viewer:{1,2,3}){
        rank=viewer;window.refresh();app.processEvents();
        int removeCount=0;for(auto* button:window.findChildren<QPushButton*>("news-remove"))if(button->isVisible())++removeCount;
        require(removeCount==viewer+2,"visible Remove actions follow all three staff ranks");
    }
    const auto click=[&](const char* name){
        auto* button=window.findChild<QPushButton*>(name);
        require(button&&button->isVisible()&&button->isEnabled(),name);
        QElapsedTimer reaction;reaction.start();button->click();app.processEvents();
        std::printf("News local UI %s %lld ms\n",name,static_cast<long long>(reaction.elapsed()));
    };
    click("news-edit");text->setPlainText("An amended scheduled announcement.");
    click("news-publish");click("news-confirm-publication");
    require(requests.back().action==Action::Edit&&text->toPlainText()=="Draft retained","edited announcement restores the new draft");
    click("news-extend");
    auto* extension=window.findChild<QDateTimeEdit*>("news-extend-until");
    require(extension&&extension->isVisible(),"extension stays in the selected row");
    extension->setDateTime(extension->dateTime().addDays(1));click("news-confirm-action");
    require(requests.back().action==Action::Extend,"extension confirmation produces only an extension");
    click("news-reuse");
    require(text->toPlainText()!=QStringLiteral("Draft retained")&&writes==3,"past announcement copied without publication");
    click("news-restore-draft");require(text->toPlainText()=="Draft retained","previous draft recovered after reuse");
    auto* refresh=window.findChild<QPushButton*>("news-refresh");click("news-refresh");
    require(waitFor([&]{return refresh->property("pgn_loading_step").toString()=="Reading News…";}),"Refresh shows its reading step");
    require(waitFor([&]{return refresh->property("pgn_loading_last_ms").isValid();}),"Refresh reports elapsed time");
    std::printf("News Refresh outline measured %lld ms for simulated delayed response\n",refresh->property("pgn_loading_last_ms").toLongLong());
    rows.clear();for(int i=0;i<1000;++i)rows.append(make(i,3,at-10000,at+day));
    QElapsedTimer clock;clock.start();window.refresh();app.processEvents();const auto historyMs=clock.elapsed();
    window.findChild<QLineEdit*>("news-search")->setText("update 999");app.processEvents();
    require(window.findChild<QLabel*>("news-total")->text()=="Showing 1 of 1 announcements","search reaches the thousandth announcement");
    std::printf("News history 1,000 rows, first page %lld ms; filter total %s\n",static_cast<long long>(historyMs),
        qPrintable(window.findChild<QLabel*>("news-total")->text()));
    require(waitFor([&]{return QFile::exists(DraftStore(temp+"/news-draft.json").path(identity)+".news");}),"News draft sidecar written");
    window.close();ui::SocialView reopened(temp+"/news-draft.json",services);reopened.setIdentity(identity);
    require(reopened.findChild<QTextEdit*>("news-text")->toPlainText()=="Draft retained","News draft reopens under the same identity");
}
} // namespace pgn::test::newscheck
