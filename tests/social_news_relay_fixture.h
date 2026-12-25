#pragma once

#include "social/social_core_service.h"
#include "social/social_governance.h"
#include "social/social_signing_contract.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QThread>
#include <cstdio>
#include <cstdlib>

namespace pgn::test::newsfixture {
using namespace social;
inline QString digest(const QByteArray& data){return QString::fromLatin1(QCryptographicHash::hash(data,QCryptographicHash::Sha256).toHex());}
inline QString actor(char value){return "0014"+QString(40,QLatin1Char(value));}
inline bool waitFor(const std::function<bool()>& condition,int ms=5000){
    QElapsedTimer time;time.start();while(!condition()&&time.elapsed()<ms){QCoreApplication::processEvents();QThread::msleep(3);}return condition();
}
inline void require(bool result,const char* label){if(!result){std::fprintf(stderr,"News check failed: %s\n",label);std::exit(1);}}

struct Relay {
    QString genesis=QString(64,'a'),generation=QString(64,'b');
    QJsonArray rows;
    bool offline{},holdSign{},standalone{};
    int sent{},serial{},verifications{};
    QByteArray submitted;
    std::function<void()> resumeSignature;
    CoreSocialContext context(const QString& subject,const QString& decisions={})const{
        return {{genesis,subject},"fixture-"+subject.right(4),QString(32,'b'),"global","News fixture",{actor('1')},{},decisions};
    }
    CoreSocialCrypto crypto(){return {
        [this](QByteArray data,auto done){
            if(holdSign)resumeSignature=[data,done]{done(digest(data),{});};else done(digest(data),{});
        },[this](QString,QByteArray data,QString proof,auto done){++verifications;done(proof==digest(data),{});}
    };}
    CoreSocialRpc rpc(){return [this](CoreSocialCall call,QJsonArray args,auto done){
        if(offline){done({},"Offline fixture");return;}
        if(call==CoreSocialCall::ReadPeers){
            QJsonArray peers;if(!standalone)peers.append(QJsonObject{{"node_id",12},{"matching_capability",true}});
            done(QJsonObject{{"genesis",genesis},{"relay_peers",peers}},{});return;
        }
        if(call==CoreSocialCall::SubmitEvent){
            ++sent;submitted=args.at(0).toString().toUtf8();done(QJsonObject{{"genesis",genesis},{"state","queued"}},{});return;
        }
        int cursor=args.at(0).toString()==generation?args.at(1).toInt():0;
        QJsonArray page;while(cursor<rows.size()&&page.size()<50)page.append(rows.at(cursor++));
        done(QJsonObject{{"genesis",genesis},{"generation",generation},{"records",page},{"next_cursor",cursor},{"more",cursor<rows.size()}},{});
    };}
    QByteArray packet(const QString& subject,const QString& channel,const QByteArray& payload,qint64 at){
        QJsonObject body{{"v",1},{"genesis",genesis},{"origin","pgn-social://"+genesis},{"sender_script",subject},
                         {"signing_address","fixture-"+subject.right(4)},{"device",QString(32,'b')},{"channel",channel},
                         {"created_ms",at},{"nonce",digest(QByteArray::number(++serial))},{"kind","chat"},
                         {"bbcode_b64",QString::fromLatin1(payload.toBase64())},{"parents",QJsonArray{}}};
        body.insert("event_id",digest("PGN/SOCIAL/EVENT-ID/1\n"+canonical(body)));
        return "PGN/SOCIAL/EVENT/1\n"+canonical(body);
    }
    void add(const QByteArray& message,const QString& signature={}){
        rows.append(QJsonObject{{"seq",rows.size()+1},{"canonical_message",QString::fromUtf8(message)},
                                {"signature",signature.isEmpty()?digest(message):signature}});
    }
    void ruling(const QJsonObject& op,qint64 at){add(packet(actor('1'),gov::channelId(),gov::encode({op}).toUtf8(),at));}
};

inline void legacyChat(Relay& relay,const QByteArray& newsBytes){
    const auto at=QDateTime::currentMSecsSinceEpoch()-10000;
    relay.add(relay.packet(actor('1'),"global","First chat message",at));
    relay.add(newsBytes);
    relay.ruling(gov::ops::grant(actor('2'),"moderator"),at+1);
    relay.add(relay.packet(actor('2'),"global","Second chat message",at+2));
    const auto context=relay.context(actor('1'));
    CoreSocialService service(context,relay.crypto(),relay.rpc(),{});service.start();
    bool matched=false;
    require(waitFor([&]{
        service.services().read({Section::Chat,context.identity},[&](Snapshot snapshot,QString error){
            if(!error.isEmpty()||!snapshot.governance||!snapshot.governance->grants.value(actor('2')).contains("moderator"))return;
            require(snapshot.entries.size()==2,"only chat messages on inherited feed");
            require(snapshot.entries.front().body=="First chat message"&&snapshot.entries.back().body=="Second chat message","chat bytes and order");
            matched=true;
        });
        return matched;
    }),"interleaved chat and governance remain readable");
    require(relay.verifications>=4,"News was independently checked by the reader");
}
} // namespace pgn::test::newsfixture
