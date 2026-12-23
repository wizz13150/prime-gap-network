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
};
inline QString miningStatus(qint64 blocksAgo){
    // The height is that of the miner's last recorded work (a ticket, an audit or a Gold), not of a Gold it found:
    // "found the latest block" for every miner of that block read as if they all found it (Alex, 18 Dec 2026).
    if(blocksAgo<=0)return QStringLiteral("worked in the latest block");
    return QStringLiteral("last work %1 block%2 ago").arg(blocksAgo).arg(blocksAgo==1?QString():QStringLiteral("s"));
}
inline QVector<MemberRow> memberRows(const MembersInput& in){
    struct Person { MemberRow row;int rolePosition{-1};QString role; };
    QHash<QString,const Miner*> byScript;
    qint64 tip=in.tip;
    const auto heightOf=[](const Miner& miner)->qint64{
        if(!miner.lastActivityHeight.value)return -1;bool ok=false;const auto height=miner.lastActivityHeight.value->toLongLong(&ok);return ok?height:-1;};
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
        row.name=!participant.name.isEmpty()?participant.name:miner?miner->name:QString{};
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
        const auto title=group(person)==0?person.role:group(person)==1?QString("Mining now"):QString("In the conversation");
        if(heading<0||title!=current){MemberRow head;head.heading=true;head.title=title;rows.append(head);heading=rows.size()-1;current=title;}
        ++rows[heading].count;rows.append(person.row);
    }
    return rows;
}
inline int memberCount(const QVector<MemberRow>& rows){return int(std::count_if(rows.cbegin(),rows.cend(),[](const MemberRow& row){return !row.heading;}));}
} // namespace pgn::social
