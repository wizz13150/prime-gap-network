#pragma once
#include "social/social_data.h"
#include "social/social_timeline.h"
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
    struct Held { ChainCard card;Window window{};qint64 count{}; };
    QVector<Held> held_;QVector<ChainCard> cards_;
    static constexpr int Limit=40;
    static qint64 number(const Counter& counter){if(!counter.value)return -1;bool ok=false;const auto value=counter.value->toLongLong(&ok);return ok?value:-1;}
    static quint64 merit(const Miner& miner){return miner.largestGapMerit?miner.largestGapMerit->hundredths:0;}
    static QString meritText(quint64 hundredths){return QString("%1.%2").arg(hundredths/100).arg(hundredths%100,2,10,QChar('0'));}
    static QString periodWords(Window window){
        switch(window){case Window::Hour:return "this hour";case Window::Day:return "today";case Window::Week:return "this week";case Window::Month:return "this month";default:return "all time";}
    }
    // Two readings can be compared when they count over the same period.
    static bool samePeriod(const Snapshot& before,const Snapshot& after){
        if(before.window!=after.window||before.leaderboardPeriod.has_value()!=after.leaderboardPeriod.has_value())return false;
        return !before.leaderboardPeriod||before.leaderboardPeriod->utcStart==after.leaderboardPeriod->utcStart;
    }
    static bool complete(const Snapshot& reading){return reading.leaderboardPeriod&&reading.leaderboardPeriod->total==reading.miners.size();}
    bool add(const ChainCard& card,Window window,qint64 count){
        for(const auto& old:held_)if(old.card.id==card.id)return false; // the same fact seen through another period
        held_.append({card,window,count});if(held_.size()>Limit)held_.remove(0,held_.size()-Limit);return true;
    }
    void publish(){cards_.clear();for(const auto& item:held_)cards_.append(item.card);}
    // One record, one card (Alex, 18 Dec 2026: "c'est la même annonce"): a merit that beats several periods at once is
    // shown once, under the widest period it beats (all time, then month, week, day, hour).
    static int breadth(Window window){switch(window){case Window::AllTime:return 0;case Window::Month:return 1;case Window::Week:return 2;case Window::Day:return 3;default:return 4;}}
    bool addRecord(const ChainCard& card,Window window,const QString& minerId,quint64 value){
        for(auto& old:held_)if(old.card.kind==ChainCard::Kind::MeritRecord&&old.card.minerId==minerId&&old.count==qint64(value)){
            if(breadth(window)>=breadth(old.window))return false; // already told under a wider period
            const auto id=old.card.id;old.card=card;old.card.id=id;old.window=window;return true;
        }
        return add(card,window,qint64(value));
    }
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
                {"height",c.lastActivityHeight},{"window",int(item.window)},{"count",item.count}});}
        return list;
    }
    void restore(const QJsonArray& list){
        held_.clear();
        for(const auto& value:list){const auto o=value.toObject();const auto kind=o.value("kind").toInt(-1),window=o.value("window").toInt(-1);
            if(kind<0||kind>int(ChainCard::Kind::NewMiner)||window<0||window>int(Window::Hour)||!o.value("id").toString().startsWith("card:"))continue;
            Held item;item.window=Window(window);item.count=o.value("count").toInteger();auto& c=item.card;c.kind=ChainCard::Kind(kind);
            c.id=o.value("id").toString();c.title=o.value("title").toString();c.text=o.value("text").toString();
            c.minerId=o.value("miner_id").toString();c.minerName=o.value("miner_name").toString();c.lastActivityHeight=o.value("height").toInteger(-1);
            if(const auto t=o.value("time_ms").toInteger(-1);t>0)c.time=QDateTime::fromMSecsSinceEpoch(t,QTimeZone::utc());
            if(const auto t=o.value("observed_ms").toInteger(-1);t>0)c.observedUtc=QDateTime::fromMSecsSinceEpoch(t,QTimeZone::utc());
            held_.append(item);}
        if(held_.size()>Limit)held_.remove(0,held_.size()-Limit);
        publish();
    }
    // Compare the reading being replaced with the new one. Returns whether the cards changed.
    bool observe(const Snapshot* before,const Snapshot& after,const QDateTime& now=QDateTime::currentDateTimeUtc()){
        if(!before||!samePeriod(*before,after))return false;
        bool changed=false;
        QHash<QString,const Miner*> old;for(const auto& miner:before->miners)old.insert(miner.id,&miner);
        QHash<QString,const Miner*> current;for(const auto& miner:after.miners)current.insert(miner.id,&miner);
        // What the chain took back: a Gold card whose miner now counts fewer Golds than the card said.
        for(int i=held_.size()-1;i>=0;--i){const auto& item=held_[i];
            if(item.card.kind!=ChainCard::Kind::Gold||item.window!=after.window)continue;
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
                card.title="Gold found";const auto found=golds-goldsBefore;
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
        // A record needs something to beat: an empty period sets none.
        if(champion&&bestBefore>0){
            ChainCard card;card.kind=ChainCard::Kind::MeritRecord;card.minerId=champion->id;card.minerName=champion->name;card.time=now;
            card.id=QString("card:merit:%1:%2:%3").arg(int(after.window)).arg(champion->id).arg(merit(*champion));
            card.title=QString::fromUtf8("Merit record \u00b7 ")+periodWords(after.window);
            card.text="reached merit "+meritText(merit(*champion))+(champion->largestRecordedGap.value?QString::fromUtf8(" \u00b7 gap %1").arg(*champion->largestRecordedGap.value):QString{})
                +QString::fromUtf8(" \u00b7 was %1").arg(meritText(bestBefore));
            changed|=addRecord(card,after.window,champion->id,merit(*champion));
        }
        if(changed)publish();
        return changed;
    }
};
// The channels where the chain speaks.
inline bool chainCardChannel(const QString& channel){return channel=="global"||channel=="records-golds";}
} // namespace pgn::social
