"""Compile main.cpp's selection, identity retry and consent paths plus the real ChainCards.

Only synthetic booleans stand in for the protected identity's presence. No file,
wallet, credentials, signing service or remote process is needed.
"""
from functools import lru_cache

import incident_native as native
from incident_gold_probe import probe


@lru_cache(maxsize=1)
def readings():
    code = (native.ROOT / "src/app/main.cpp").read_text(encoding="utf-8")

    def between(begin, end):
        start = code.index(begin)
        return code[start:code.index(end, start)]

    source = CPP.replace("/* DETECT */", between("const auto protectedWalletSeen=",
                                                   "const auto presentWalletIdentity="))
    source = source.replace("/* SELECT */", between("const auto pairedNameWallet=", "\n };") + "\n };")
    source = source.replace("/* RETRY */", between("const auto askIdentity=[toolsButton,protectedWallet,",
                                                  "QObject::connect(identityRetry,"))
    source = source.replace("/* SIGN */", between("const auto sign=[inspectWallet,current,owner,root,identity,",
                                                 "if(profileSlot.isEmpty()){sign(identity.subject)"))
    headers = [native.ROOT / "src/social" / n for n in ("social_chain_cards.h", "social_data.h", "social_timeline.h")]
    return probe("incident_social", source, headers)


CPP = r"""
#include <QPointer>
#include <QDir>
#include <QTimer>
#include <QJsonObject>
#include <QJsonArray>
#include <memory>
#include <iostream>
#include "social/social_chain_cards.h"
#include "social/social_link_flow.h"

bool available=false;
int remote=0;
namespace pgn::app {
QString mutableDataRoot(const QString& path){return path;}
}
namespace pgn::ui {
using WalletAccountRequest=std::function<void(QString,QJsonArray,std::function<void(QJsonValue,QString)>)>;
void signWalletDisplayLink(bool,QString,QString,social::NameLinkSide,QString,QByteArray,
                           std::function<void(QString,QString)> done){
    done({},"PGN_NATIVE_CONSENT_OTHER_WALLET"); // local mining profile differs from the Core wallet
}
void requestRemoteNameConsent(QObject*,QString,social::Identity,social::NameLinkSide,QString,QByteArray,
                              std::function<bool()>,std::function<void(QString,QString)> done){
    ++remote;
    done({},"offline");
}
}

namespace fixture {
struct QFileInfo {
    explicit QFileInfo(QString){}
    bool isFile() const { return available; }
};
enum class Wallet { Normal, Missing, Unavailable, Changed, Paired, AfterRetry };
void exercise(const char* label, bool presentAtStart, bool activity, Wallet scenario=Wallet::Normal) {
    available=presentAtStart;
    remote=0;
    int signedHere=0;
    const bool goldOnlyTestnet=true, inspectWallet=true;
    const std::optional<int> pairedWallet=scenario==Wallet::Paired ? std::optional<int>(1) : std::nullopt;
    const QString lightState="memory", root="memory";
    const QString script="native-mining-fixture";
    const QByteArray source="same-certificate";
    const pgn::social::Identity identity{QString(64,'a'),"social-fixture"};
    const auto side=pgn::social::NameLinkSide::Native;
    QObject object;
    auto* toolsButton=&object;
    QPointer<QObject> owner(&object);
    /* DETECT */
    pgn::ui::WalletAccountRequest protectedWallet=[&](QString method, QJsonArray args, auto done){
        if(!available&&!pairedWallet){done({},"identity not ready");return;}
        if(method=="miningIdentity"){done(script,{});return;}
        if(method!=(activity?"signProfileBinding":"signPublicName") || args.at(0).toString()!=script
                ||args.at(2).toString().toUtf8()!=source) throw std::logic_error("wrong identity or operation");
        ++signedHere;
        // The profile can change after the address was read. The same
        // certificate and name cannot authorize a different native script.
        const QString owned=scenario==Wallet::Changed ? QString("different-native-script") : script;
        if(args.at(0).toString()!=owned){done({},"script not owned by this wallet");return;}
        done(QJsonObject{{"signature","test-only"}},{});
    };
    /* SELECT */
    auto presentWalletIdentity=[&](QJsonValue value,QString error){
        if(error.isEmpty())toolsButton->setProperty("pgn_public_audit_address",value.toString());
    };
    QTimer timer;
    auto* identityRetry=&timer;
    auto asked=std::make_shared<int>(0);
    /* RETRY */
    askIdentity();
    const bool readyBefore=toolsButton->property("pgn_public_audit_address").toString()==script;
    bool complete=false;
    auto done=[&](QString reply, QString err){complete=reply=="test-only"&&err.isEmpty();};
    auto current=[](){return true;};
    /* SIGN */
    available=scenario!=Wallet::Missing&&scenario!=Wallet::Paired&&scenario!=Wallet::AfterRetry;
    askIdentity();
    const bool readyAfter=toolsButton->property("pgn_public_audit_address").toString()==script;
    if(scenario==Wallet::Unavailable)available=false;
    if(scenario==Wallet::AfterRetry)available=true;
    sign(identity.subject);
    std::cout <<label<<" "<<readyBefore<<" "<<readyAfter<<" "<<signedHere<<" "<<remote<<" "<<complete<<"\n";
}
void card(const char* label, qint64 local, bool timestamp) {
    using namespace pgn::social;
    ChainCards display;
    Snapshot before, after;
    before.window=after.window=Window::AllTime;
    before.leaderboardPeriod=LeaderboardPeriod{QString(64,'a'),90,{},0};
    after.leaderboardPeriod=LeaderboardPeriod{QString(64,'b'),91,{},1};
    Miner miner;
    miner.id="one-public-miner";
    miner.name="Test";
    if(timestamp)miner.lastActivity.value=QDateTime::fromSecsSinceEpoch(1000,Qt::UTC);
    after.miners.push_back(miner);
    if(!display.observe(&before,after,QDateTime::fromSecsSinceEpoch(local,Qt::UTC)) ||
            display.cards().size()!=1)throw std::logic_error("missing new miner card");
    const auto& c=display.cards()[0];
    if(c.kind!=ChainCard::Kind::NewMiner || c.minerId!=miner.id)throw std::logic_error("wrong card");
    const QString text=c.title+" "+c.text;
    const bool localLabel=text.contains("local",Qt::CaseInsensitive)||text.contains("seen here",Qt::CaseInsensitive)
                         ||text.contains("this device",Qt::CaseInsensitive)||text.contains("this client",Qt::CaseInsensitive);
    std::cout<<label<<" "<<(c.time.isValid()?c.time.toSecsSinceEpoch():-1)<<" "<<localLabel<<"\n";
}
}
int main(){
    fixture::exercise("name_before",true,false);
    fixture::exercise("name_after",false,false);
    fixture::exercise("binding_before",true,true);
    fixture::exercise("binding_after",false,true);
    fixture::exercise("binding_missing",false,true,fixture::Wallet::Missing);
    fixture::exercise("binding_refused",false,true,fixture::Wallet::Changed);
    fixture::exercise("name_missing",false,false,fixture::Wallet::Missing);
    fixture::exercise("name_unavailable",false,false,fixture::Wallet::Unavailable);
    fixture::exercise("name_refused",false,false,fixture::Wallet::Changed);
    fixture::exercise("name_after_retry",false,false,fixture::Wallet::AfterRetry);
    fixture::exercise("name_paired",false,false,fixture::Wallet::Paired);
    fixture::card("observed2030",20*3600+30*60,false);
    fixture::card("observed2100",21*3600,false);
    fixture::card("dated",21*3600,true);
}
"""
