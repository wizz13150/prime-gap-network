#pragma once
// Alex's screen of 24 Dec 2026, 13:47: three owners the node names by their mining script only, and a ranking of the day before.
#include "social/social_leaderboard_cache.h"
#include "social_leaderboard_utc_checks.h"
#include "ui/social_message_delegate.h"
#include "ui/social_view.h"
#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QListWidget>
#include <QThread>
#include <iostream>

namespace pgn::test::owners {
inline void run(QApplication& app,const QString& scratch){
    using namespace social;using utc::expect;using utc::control;
    const Identity identity{QString(64,'a'),"SYNTHETIC-OWNERS-ACCOUNT"};
    const QString ben="0014"+QString(40,'5'),rob="0014"+QString(40,'a'),wizz="0014"+QString(40,'e');
    const auto folder=QFileInfo(leaderboard_cache::path(scratch,identity.genesis,Window::AllTime)).absolutePath();
    expect(QDir().mkpath(folder),"No folder for the names");
    {
        QJsonArray signers;
        const auto add=[&signers](const QString& script,QChar id,const QString& name){
            signers.append(QJsonObject{{"script",script},{"id",QString(64,id)},{"name",name}});};
        add(ben,'2',"Benxy");add(rob,'6',"Rob44444uk");add(wizz,'7',"wizz-rtx");
        QFile names(folder+"/chain-card-names.json");
        expect(names.open(QIODevice::WriteOnly),"The names cannot be written");
        names.write(QJsonDocument(QJsonObject{{"schema","PGN_SOCIAL_CHAIN_CARD_NAMES_V1"},{"genesis",identity.genesis},{"signers",signers}}).toJson());
    }
    int rankings=0;
    Services service;
    service.read=[&](ReadRequest request,Services::Reply reply){
        Snapshot s;s.identity=request.identity;s.section=request.section;s.window=request.window;
        s.authenticated=true;s.source="SYNTHETIC TEST FIXTURE";s.observedUtc=QDateTime::currentDateTimeUtc();
        if(request.section==Section::Miners){
            ++rankings;
            auto page=utc::page(0,false);page.insert("height",972);
            auto row=page.value("rows").toArray().first().toObject();
            row.insert("last_activity_height",970);page.insert("rows",QJsonArray{row});
            if(request.window!=Window::AllTime){reply({},"Only the whole ranking is asked by the Chat");return;}
            const auto error=decodeLeaderboard(request,page,s);
            expect(error.isEmpty(),"The ranking of this check is malformed");reply(s,{});return;
        }
        s.chatHistoryGeneration=QString(64,'d');
        s.governance=std::make_shared<const gov::State>(gov::defaults({ben,rob,wizz}));
        s.participants=QVector<Participant>{{request.identity.subject,"Alex","You",{}}};
        for(const auto& script:{ben,rob,wizz})s.people.append({script,script,{},{}});
        Entry said;said.id="m1";said.authorId=rob;said.author=rob;said.body="Hello";said.createdUtc=QDateTime::currentDateTimeUtc();
        s.entries={said};reply(s,{});
    };
    ui::SocialView view(scratch+"/drafts.json",service);
    const QString tip(64,'1');view.setLeaderboardTipReader([tip]{return tip;});
    view.setLeaderboardCacheScope(scratch,identity.genesis);
    view.resize(1280,677);view.show();view.setIdentity(identity);view.refresh();
    const auto wait=[&app](int ms){QElapsedTimer t;t.start();while(t.elapsed()<ms){app.processEvents();QThread::msleep(5);}};
    wait(600);
    auto* people=control<QListWidget>(view,"pgn-social-chat-members");
    QStringList shown;for(int n=0;n<people->count();++n)shown<<people->item(n)->text().replace('\n'," / ");
    std::cout<<"members: "<<shown.join(" | ").toStdString()<<"\n";
    expect(!shown.filter("Benxy").isEmpty()&&!shown.filter("Rob44444uk").isEmpty()&&!shown.filter("wizz-rtx").isEmpty()&&shown.filter("Miner ").isEmpty(),
           "An owner of the chat is shown by a code although their miner has a name");
    expect(shown.filter("Benxy").value(0).endsWith("last work 2 blocks ago"),"A miner paid two blocks ago is not shown at work");
    auto* list=control<QListWidget>(view,"pgn-social-list-0");bool found=false;
    for(int n=0;n<list->count();++n)found|=ui::SocialMessageDelegate::row(list->model()->index(n,0)).author=="Rob44444uk";
    expect(found,"The author of a message is shown by a code although their miner has a name");
    const int before=rankings;view.refresh();wait(200);
    expect(before>0&&rankings==before,"Without a new block the Chat must not read the ranking again");
}
}
