#pragma once
#include "social/social_data.h"
#include <QHash>
#include <QSet>
#include <algorithm>

namespace pgn::social {
// Who is here, as the right-hand column shows it. There are no accounts and
// no "online" signal on this network; what is certain is the chain: a miner
// whose work was recorded in the last blocks is mining. Everything else a
// row says comes from the conversation itself.
constexpr int MiningNowBlocks=24;      // about one hour of blocks
constexpr int MembersShownLimit=200;
struct MemberRow {
    bool heading{};QString title;int count{};        // a group title and its size
    QString id,name,status;bool mining{},self{};     // a person
    QString minerId;                                 // their leaderboard row, when known
    QString color;                                   // of their highest coloured role
    bool operator==(const MemberRow&)const=default;
};
struct MembersInput {
    QVector<Participant> participants;   // who wrote in the channel
    QVector<Miner> miners;               // leaderboard rows already loaded
    qint64 tip{-1};                      // height of that leaderboard; -1 when unknown
    QString self;
    QVector<AccessRole> roles;           // the roles shown apart, each with its height; empty: no group by role
    QHash<QString,QString> colors;       // person -> the colour of their highest coloured role
    QHash<QString,QString> minerIds;     // mining script -> leaderboard id: the ranking saved on disk keeps no script
};
inline QString miningStatus(qint64 blocksAgo){
    // The height is that of the miner's last recorded work (a ticket, an audit or a Gold), not of a Gold it found:
    // "found the latest block" for every miner of that block read as if they all found it (Alex, 18 Dec 2026).
    if(blocksAgo<=0)return QStringLiteral("worked in the latest block");
    return QStringLiteral("last work %1 block%2 ago").arg(blocksAgo).arg(blocksAgo==1?QString():QStringLiteral("s"));
}
// The rankings already read, as one list: each miner once, with their most recent work and a name when any ranking has one.
// Alex, 24 Dec 2026: a miner paid in the last blocks read "No recent message", from a ranking of the day before.
// Who is mining is read again when the chain moved since the last reading, or when its last block is not told.
inline bool presenceDue(qint64 now,qint64 notBefore,const QString& tip,const QString& readAt){return now>=notBefore&&(tip.isEmpty()||tip!=readAt);}
struct MinersKnown { QVector<Miner> miners;qint64 tip{-1}; };
inline bool unnamedMiner(const QString& name,const QString& id){
    const auto text=name.trimmed();return text.isEmpty()||text==id||(text.startsWith(QStringLiteral("Miner "))&&(id.isEmpty()||text.contains(id.left(8))));}
inline void addRanking(MinersKnown& known,const QVector<Miner>& miners,qint64 height){
    const auto heightOf=[](const Miner& miner)->qint64{if(!miner.lastActivityHeight.value)return -1;bool ok=false;const auto at=miner.lastActivityHeight.value->toLongLong(&ok);return ok?at:-1;};
    known.tip=qMax(known.tip,height);QHash<QString,qsizetype> at;for(qsizetype i=0;i<known.miners.size();++i)at.insert(known.miners[i].id,i);
    for(const auto& miner:miners){
        const auto found=at.constFind(miner.id);
        if(found==at.cend()){at.insert(miner.id,known.miners.size());known.miners.append(miner);continue;}
        auto& kept=known.miners[*found];
        if(heightOf(miner)>heightOf(kept))kept.lastActivityHeight=miner.lastActivityHeight;
        if(unnamedMiner(kept.name,kept.id)&&!unnamedMiner(miner.name,miner.id))kept.name=miner.name;
        if(kept.profileScript.isEmpty())kept.profileScript=miner.profileScript;
        if(kept.socialMemberId.isEmpty())kept.socialMemberId=miner.socialMemberId;
        if((!kept.publicIdentity||kept.publicIdentity->signingScripts.isEmpty())&&miner.publicIdentity)kept.publicIdentity=miner.publicIdentity;
    }
}
inline QVector<MemberRow> memberRows(const MembersInput& in){
    struct Person { MemberRow row;int rolePosition{-1};QString role; };
    QHash<QString,const Miner*> byScript;
    qint64 tip=in.tip;
    const auto heightOf=[](const Miner& miner)->qint64{
        if(!miner.lastActivityHeight.value)return -1;bool ok=false;const auto height=miner.lastActivityHeight.value->toLongLong(&ok);return ok?height:-1;};
    QHash<QString,const Miner*> byId;for(const auto& miner:in.miners)byId.insert(miner.id,&miner);
    for(auto it=in.minerIds.cbegin();it!=in.minerIds.cend();++it)if(const auto* miner=byId.value(it.value(),nullptr))byScript.insert(it.key(),miner);
    for(const auto& miner:in.miners){
        if(miner.publicIdentity)for(const auto& script:miner.publicIdentity->signingScripts)byScript.insert(script,&miner);
        if(!miner.profileScript.isEmpty())byScript.insert(miner.profileScript,&miner);
        if(!miner.socialMemberId.isEmpty())byScript.insert(miner.socialMemberId,&miner);
        // Without the leaderboard's own height, the most recent recorded work is the best known tip.
        if(in.tip<0)tip=qMax(tip,heightOf(miner));
    }
    const auto ago=[&](const Miner* miner)->qint64{if(!miner||tip<0)return -1;const auto height=heightOf(*miner);return height<0||height>tip?-1:tip-height;};
    QVector<Person> people;QSet<const Miner*> present;
    for(const auto& participant:in.participants){
        Person person;auto& row=person.row;row.id=participant.id;row.self=!in.self.isEmpty()&&participant.id==in.self;
        const auto* miner=byScript.value(participant.id,nullptr);if(miner){present.insert(miner);row.minerId=miner->id;}
        // The node gives the script itself for a person it has no name for: the miner's name is worth more.
        const bool named=!participant.name.isEmpty()&&participant.name!=participant.id;
        row.name=named?participant.name:miner&&!unnamedMiner(miner->name,miner->id)?miner->name:participant.name;
        const auto blocks=ago(miner);row.mining=blocks>=0&&blocks<=MiningNowBlocks;
        row.status=row.mining?miningStatus(blocks):row.self?QString("you"):participant.presence;row.color=in.colors.value(participant.id);
        for(const auto& role:in.roles)if(participant.roleIds.contains(role.id)&&role.position>person.rolePosition){person.rolePosition=role.position;person.role=role.name;}
        people.append(person);
    }
    // Miners at work who never wrote here are part of the room too.
    for(const auto& miner:in.miners){
        if(people.size()>=MembersShownLimit)break;
        const auto blocks=ago(&miner);if(present.contains(&miner)||blocks<0||blocks>MiningNowBlocks)continue;
        Person person;auto& row=person.row;row.minerId=miner.id;row.name=miner.name;row.mining=true;row.status=miningStatus(blocks);
        row.id=!miner.profileScript.isEmpty()?miner.profileScript:miner.publicIdentity&&!miner.publicIdentity->signingScripts.isEmpty()?miner.publicIdentity->signingScripts.first():miner.id;
        people.append(person);
    }
    // Groups: roles first (highest first), then who is mining, then the rest.
    const auto group=[](const Person& p){return p.rolePosition>=0?0:p.row.mining?1:2;};
    std::stable_sort(people.begin(),people.end(),[&](const Person& a,const Person& b){
        if(group(a)!=group(b))return group(a)<group(b);
        if(group(a)==0&&a.rolePosition!=b.rolePosition)return a.rolePosition>b.rolePosition;
        if(a.row.self!=b.row.self)return a.row.self;
        return QString::compare(a.row.name,b.row.name,Qt::CaseInsensitive)<0;});
    QVector<MemberRow> rows;int heading=-1;QString current;
    for(const auto& person:people){
        const auto title=group(person)==0?person.role:group(person)==1?QString("Mined recently"):QString("In the conversation");
        if(heading<0||title!=current){MemberRow head;head.heading=true;head.title=title;rows.append(head);heading=rows.size()-1;current=title;}
        ++rows[heading].count;rows.append(person.row);
    }
    return rows;
}
inline int memberCount(const QVector<MemberRow>& rows){return int(std::count_if(rows.cbegin(),rows.cend(),[](const MemberRow& row){return !row.heading;}));}
} // namespace pgn::social
