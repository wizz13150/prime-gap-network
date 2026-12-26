#pragma once
#include "social/social_chain_gold.h"
#include "social/social_data.h"
#include "social/social_timeline.h"
#include <QSet>
#include <QTimeZone>
#include <algorithm>
#include <cmath>
#include <optional>
#include <QJsonArray>
#include <QJsonObject>

namespace pgn::social {
// The chain speaks in the channel: a Gold found, a merit record, a new miner.
// A card is drawn by this application from two leaderboard readings it
// already made; nothing is sent to anyone, so nobody can forge one and it
// costs the network nothing. A card is what THIS Horizon saw while it ran:
// it is kept on disk per genesis (Alex, 19 Dec 2026: a restart for an update
// must not erase the merit records of the day), and a card whose fact the
// chain takes back (a reorganisation) is removed.
class ChainCards {
    struct Held { ChainCard card;Window window{};qint64 count{};qint64 seenHeight{-1}; };  // seenHeight: chain height of the reading
    QVector<Held> held_;QVector<ChainCard> cards_;
    static constexpr int Limit=40;
    static qint64 number(const Counter& counter){if(!counter.value)return -1;bool ok=false;const auto value=counter.value->toLongLong(&ok);return ok?value:-1;}
    static quint64 merit(const Miner& miner){return miner.largestGapMerit?miner.largestGapMerit->hundredths:0;}
    static QString meritText(quint64 hundredths){return QString("%1.%2").arg(hundredths/100).arg(hundredths%100,2,10,QChar('0'));}
    // Two readings can be compared when they count over the same period.
    static bool samePeriod(const Snapshot& before,const Snapshot& after){
        if(before.window!=after.window||before.leaderboardPeriod.has_value()!=after.leaderboardPeriod.has_value())return false;
        return !before.leaderboardPeriod||before.leaderboardPeriod->utcStart==after.leaderboardPeriod->utcStart;
    }
    static bool complete(const Snapshot& reading){return reading.leaderboardPeriod&&reading.leaderboardPeriod->total==reading.miners.size();}
    qint64 readingHeight_{-1};  // height of the reading being observed
    bool add(const ChainCard& card,Window window,qint64 count){
        for(const auto& old:held_)if(old.card.id==card.id)return false; // the same fact seen through another period
        held_.append({card,window,count,readingHeight_});if(held_.size()>Limit)held_.remove(0,held_.size()-Limit);return true;
    }
    void publish(){cards_.clear();for(const auto& item:held_)cards_.append(item.card);}
public:
    const QVector<ChainCard>& cards()const{return cards_;}
    void clear(){held_.clear();cards_.clear();}
    // Saved and read back by the Social view, one file per genesis.
    QJsonArray toJson()const{
        QJsonArray list;
        for(const auto& item:held_){const auto& c=item.card;
            list.append(QJsonObject{{"kind",int(c.kind)},{"id",c.id},{"title",c.title},{"text",c.text},{"miner_id",c.minerId},
                {"miner_name",c.minerName},{"time_ms",c.time.isValid()?c.time.toMSecsSinceEpoch():-1},
                {"observed_ms",c.observedUtc.isValid()?c.observedUtc.toMSecsSinceEpoch():-1},
                {"height",c.lastActivityHeight},{"merit",c.merit},{"beaten",c.beaten},{"gap",c.gap},{"window",int(item.window)},{"count",item.count},{"seen_height",item.seenHeight}});}
        return list;
    }
    void restore(const QJsonArray& list){
        held_.clear();
        for(const auto& value:list){const auto o=value.toObject();const auto kind=o.value("kind").toInt(-1),window=o.value("window").toInt(-1);
            if(kind<0||kind>int(ChainCard::Kind::NewMiner)||window<0||window>int(Window::Hour)||!o.value("id").toString().startsWith("card:"))continue;
            if(ChainCard::Kind(kind)==ChainCard::Kind::MeritRecord&&Window(window)!=Window::AllTime)continue; // told before 20 Dec
            Held item;item.window=Window(window);item.count=o.value("count").toInteger();item.seenHeight=o.value("seen_height").toInteger(-1);auto& c=item.card;c.kind=ChainCard::Kind(kind);
            c.id=o.value("id").toString();c.title=o.value("title").toString();c.text=o.value("text").toString();
            c.minerId=o.value("miner_id").toString();c.minerName=o.value("miner_name").toString();c.lastActivityHeight=o.value("height").toInteger(-1);
            c.merit=o.value("merit").toInteger(-1);c.beaten=o.value("beaten").toInteger(-1);c.gap=o.value("gap").toInteger(-1);
            if(const auto t=o.value("time_ms").toInteger(-1);t>0)c.time=QDateTime::fromMSecsSinceEpoch(t,QTimeZone::utc());
            if(const auto t=o.value("observed_ms").toInteger(-1);t>0)c.observedUtc=QDateTime::fromMSecsSinceEpoch(t,QTimeZone::utc());
            held_.append(item);}
        if(held_.size()>Limit)held_.remove(0,held_.size()-Limit);
        publish();
    }
    // Compare the reading being replaced with the new one. Returns whether the cards changed.
    bool observe(const Snapshot* before,const Snapshot& after,const QDateTime& now=QDateTime::currentDateTimeUtc()){
        if(!before||!samePeriod(*before,after))return false;
        bool changed=false;readingHeight_=after.leaderboardPeriod?after.leaderboardPeriod->height:-1;
        QHash<QString,const Miner*> old;for(const auto& miner:before->miners)old.insert(miner.id,&miner);
        QHash<QString,const Miner*> current;for(const auto& miner:after.miners)current.insert(miner.id,&miner);
        // What the chain took back: a Gold card whose miner now counts fewer Golds than the card said.
        for(int i=held_.size()-1;i>=0;--i){const auto& item=held_[i];
            if(item.card.kind!=ChainCard::Kind::Gold||item.window!=after.window)continue;
            // A node still catching up (after a restart or an update) reads fewer Golds: it takes nothing back.
            if(item.seenHeight<0||readingHeight_<item.seenHeight)continue;
            const auto* miner=current.value(item.card.minerId,nullptr);
            if(miner&&number(miner->acceptedGold)>=0&&number(miner->acceptedGold)<item.count){held_.remove(i);changed=true;}}
        quint64 bestBefore=0;for(const auto& miner:before->miners)bestBefore=qMax(bestBefore,merit(miner));
        const Miner* champion=nullptr;
        for(const auto& miner:after.miners){
            const auto* was=old.value(miner.id,nullptr);const auto height=number(miner.lastActivityHeight);
            const auto when=miner.lastActivity.value&&miner.lastActivity.value->isValid()&&*miner.lastActivity.value<=now?*miner.lastActivity.value:now;
            const auto golds=number(miner.acceptedGold),goldsBefore=was?number(was->acceptedGold):-1;
            if(was&&golds>goldsBefore&&goldsBefore>=0){
                ChainCard card;card.kind=ChainCard::Kind::Gold;card.minerId=miner.id;card.minerName=miner.name;card.time=when;
                card.id=height>=0?QString("card:gold:%1:%2").arg(miner.id).arg(height):QString("card:gold:%1:%2:%3").arg(miner.id).arg(int(after.window)).arg(golds);
                card.title="Gold found";card.lastActivityHeight=height;const auto found=golds-goldsBefore;
                card.text=(found==1?QString("found a Gold"):QString("found %1 Golds").arg(found))+(height>=0?QString::fromUtf8(" \u00b7 block %1").arg(height):QString{});
                changed|=add(card,after.window,golds);
            }
            if(!was&&after.window==Window::AllTime&&complete(*before)&&complete(after)){
                // Two complete readings establish a new entry, not when its first work happened.
                ChainCard card;card.kind=ChainCard::Kind::NewMiner;card.minerId=miner.id;card.minerName=miner.name;
                card.time=miner.lastActivity.value.value_or(QDateTime{});
                card.lastActivityHeight=height;card.observedUtc=now;
                card.id="card:miner:"+miner.id;card.title="New miner";card.text="appeared on the all-time leaderboard";
                changed|=add(card,after.window,0);
            }
            if(merit(miner)>bestBefore&&(!champion||merit(miner)>merit(*champion)))champion=&miner;
        }
        // The records of all time only (Alex, 20 Dec 2026). A record needs something to beat.
        if(champion&&bestBefore>0&&after.window==Window::AllTime){
            ChainCard card;card.kind=ChainCard::Kind::MeritRecord;card.minerId=champion->id;card.minerName=champion->name;card.time=now;
            card.merit=qint64(merit(*champion));card.beaten=qint64(bestBefore);
            if(champion->largestRecordedGap.value)card.gap=champion->largestRecordedGap.value->toLongLong();
            card.id=QString("card:merit:%1:%2:%3").arg(int(after.window)).arg(champion->id).arg(merit(*champion));
            card.title=QString::fromUtf8("Merit record \u00b7 all time");
            card.text="reached merit "+meritText(merit(*champion))+(champion->largestRecordedGap.value?QString::fromUtf8(" \u00b7 gap %1").arg(*champion->largestRecordedGap.value):QString{})
                +QString::fromUtf8(" \u00b7 was %1").arg(meritText(bestBefore));
            changed|=add(card,after.window,qint64(merit(*champion)));
        }
        if(changed)publish();
        return changed;
    }
};
// The chain speaks in its own channels only, never in General (Alex, 19 Dec 2026): the merit records in one, the
// Golds in the other, a first Gold among them (Alex, 20 Dec 2026: "les golds, c'est vraiment du spam").
// Alex 20 Dec 2026, 22:20: a record of all time is rare, so it is also told in General.
inline bool chainCardChannel(const QString& channel){return channel=="records-golds"||channel=="golds"||channel=="global";}
inline QVector<ChainCard> chainCardsOf(const QString& channel,const QVector<ChainCard>& cards,int limit=200){
    QVector<ChainCard> out;if(!chainCardChannel(channel))return out;
    const bool records=channel=="records-golds"||channel=="global";
    for(const auto& card:cards)if((card.kind==ChainCard::Kind::MeritRecord)==records)out.append(card);
    if(limit>0&&out.size()>limit)out.remove(0,out.size()-limit);
    return out;
}


// The cards read from the chain itself, block after block (Alex, 19 Dec 2026: "comme des messages, permanent pour tout
// le monde"): every full node that reads the same chain shows the same cards, from the genesis on, whatever it saw
// while it ran. One fact, one card:
//  - a miner's first Gold: "New miner";
//  - a Gold whose merit is at least 30 and beats every earlier Gold of the chain: "Merit record" (Alex, 20 Dec 2026:
//    all time only; a best of the hour, day, week or month is a plain Gold);
//  - any other Gold: "Gold found".
// names: owner script (hex) -> (leaderboard id, name); an owner not in the ranking yet keeps its script as id.
inline QVector<ChainCard> chainCardsFromGolds(QVector<ChainGold> golds,const QHash<QString,QPair<QString,QString>>& names,
                                              int limit=0){
    std::sort(golds.begin(),golds.end(),[](const ChainGold& a,const ChainGold& b){return a.height<b.height;});
    double best=-1;
    QSet<QString> seen;QVector<ChainCard> cards;
    const auto meritText=[](double merit){return QString::number(qRound64(merit*100.0)/100.0,'f',2);};  // nearest hundredth, as Core ranks it
    for(const auto& gold:golds){
        if(gold.recordsOnly||gold.height<=0||gold.owner.isEmpty())continue;
        const auto named=names.value(gold.owner);
        ChainCard card;card.minerId=named.first.isEmpty()?gold.owner:named.first;card.minerName=named.second;card.owner=gold.owner;
        card.time=gold.time>0?QDateTime::fromSecsSinceEpoch(gold.time,QTimeZone::utc()):QDateTime{};card.lastActivityHeight=gold.height;card.rosettes=gold.rosettes;card.gap=gold.gap;
        const bool first=gold.judged?gold.first:!seen.contains(gold.owner);seen.insert(gold.owner);if(gold.judged)best=gold.best;
        const double beaten=best;
        const bool known=std::isfinite(gold.merit)&&gold.merit>=0,record=known&&best>=0&&gold.merit>best&&gold.merit>=MeritRecordFloor;
        if(known){best=qMax(best,gold.merit);card.merit=qRound64(gold.merit*100.0);}
        if(record)card.beaten=qRound64(beaten*100.0);
        // A merit never goes without the length of its gap (Alex, 26 Dec 2026).
        const auto merit=(gold.gap>0?QString::fromUtf8(" \u00b7 gap %1").arg(gold.gap):QString{})+(known?QString::fromUtf8(" \u00b7 merit %1").arg(meritText(gold.merit)):QString{});
        if(first){
            card.kind=ChainCard::Kind::NewMiner;card.id=QString("card:miner:%1").arg(gold.owner);card.title="New miner";
            card.text=QString::fromUtf8("found a first Gold \u00b7 block %1").arg(gold.height)+merit;
        }else if(record){
            card.kind=ChainCard::Kind::MeritRecord;card.id=QString("card:merit:%1").arg(gold.block);
            card.title=QString::fromUtf8("Merit record \u00b7 all time");
            // Robert 20 Dec 2026: a record is about a gap, not a range: its gap, and no rosettes.
            card.rosettes.clear();
            card.text=QString("reached merit %1").arg(meritText(gold.merit))+(gold.gap>0?QString::fromUtf8(" \u00b7 gap %1").arg(gold.gap):QString{})
                +QString::fromUtf8(" \u00b7 was %1 \u00b7 block %2").arg(meritText(beaten)).arg(gold.height);
        }else{
            card.kind=ChainCard::Kind::Gold;card.id=QString("card:gold:%1").arg(gold.block);card.title="Gold found";
            card.text=QString::fromUtf8("found a Gold \u00b7 block %1").arg(gold.height)+merit;
        }
        cards.append(card);
    }
    if(limit>0&&cards.size()>limit)cards.remove(0,cards.size()-limit);
    return cards;
}
} // namespace pgn::social
