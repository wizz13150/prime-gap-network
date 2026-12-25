#pragma once
#include "social/social_data.h"
#include "social/social_miner_career.h"
#include "social/social_numbers.h"
#include <array>
#include <memory>
#include <optional>
namespace pgn::social {
// The sheet shown under a leaderboard row. Everything here is derived from
// rows the leaderboard has already loaded: nothing is fetched, nothing is
// guessed. A value the chain did not supply stays absent and is drawn as a
// dash, never as zero.
struct MinerProfile {
    QString id,name;
    bool own{};
    qint64 rank{};
    std::optional<QString> positions,share;      // share of the loaded rows, e.g. "12.4 %"
    std::optional<QString> reported,validated;
    std::optional<int> validatedPercent;         // validated tickets / reported tickets
    std::optional<QString> audits;
    std::array<std::optional<QString>,5> rosettes; // Q, G, S, B, R
    std::optional<QString> largestGap,merit;
    quint64 meritHundredths{};bool meritAbove40{};
    std::optional<QString> lastBlock;
    std::optional<qint64> blocksAgo;
    std::optional<int> signingKeys;bool signingKeysComplete{true};
    QVector<QPair<QString,QString>> periods;     // "Today" -> validated positions
    QStringList linkKeys;                        // keys a public name can be linked to
    QString faceSubject;
    // From the chain on this computer; none on a Light Miner. before: the same miner before its newest Gold.
    std::shared_ptr<const MinerCareer> career,careerBefore;
    int careerSpan{7};                           // days of the graph; 0: all of them
    qint64 careerDay{};                          // the day pointed at in the graph (Julian); 0: the newest
    std::shared_ptr<const MinerProfile> before;  // the same row before the ranking was read again, when that changed it
    std::shared_ptr<const MinerProfile> other;   // another miner set beside this one, with its career
};
inline QString profileNumber(const QString& exact){
    // Thousands separators for readable exact integers; huge values keep the
    // leaderboard's scientific form.
    const auto shown=leaderboardNumber(exact);
    if(shown!=exact||exact.size()<5)return shown;
    QString out;for(int i=0;i<exact.size();++i){if(i&&(exact.size()-i)%3==0)out+=QChar(0x202f);out+=exact[i];}
    return out;
}
inline QString meritLabel(quint64 hundredths){
    return QString("%1.%2").arg(hundredths/100).arg(hundredths%100,2,10,QChar('0'));
}
inline QString blocksAgoLabel(qint64 blocks){
    if(blocks<=0)return "at the snapshot block";
    return blocks==1?QString("1 block ago"):QString("%1 blocks ago").arg(profileNumber(QString::number(blocks)));
}
struct MinerProfileContext {
    QVector<Miner> loaded;                       // rows of the selected period
    std::optional<LeaderboardPeriod> period;
    QVector<QPair<QString,QVector<Miner>>> otherPeriods; // label -> rows, when already cached
};
inline MinerProfile minerProfile(const Miner& miner,qint64 rank,bool own,const MinerProfileContext& context){
    MinerProfile p;p.id=miner.id;p.name=miner.name;p.own=own;p.rank=rank;p.faceSubject=miner.profileScript.isEmpty()?miner.id:miner.profileScript;
    const auto shown=[](const Counter& c)->std::optional<QString>{
        return c.value?std::optional{profileNumber(*c.value)}:std::nullopt;};
    p.positions=shown(miner.validatedSearchPositions);
    if(miner.validatedSearchPositions.value){
        long double total=0;bool complete=true;
        for(const auto& row:context.loaded){
            if(!row.validatedSearchPositions.value)continue;
            bool ok=false;const auto value=row.validatedSearchPositions.value->toDouble(&ok);
            if(!ok){complete=false;break;}total+=value;
        }
        bool ok=false;const auto mine=miner.validatedSearchPositions.value->toDouble(&ok);
        if(complete&&ok&&total>0)p.share=QString::number(double(100.0L*mine/total),'f',1)+" %";
    }
    p.reported=shown(miner.ticketsReported);p.validated=shown(miner.ticketsValidated);
    if(miner.ticketsReported.value&&miner.ticketsValidated.value){
        bool a=false,b=false;const auto reported=miner.ticketsReported.value->toULongLong(&a);
        const auto validated=miner.ticketsValidated.value->toULongLong(&b);
        if(a&&b&&reported>0&&validated<=reported)p.validatedPercent=int((validated*100+reported/2)/reported);
    }
    p.audits=shown(miner.validatedAudits);
    for(int i=0;i<5;++i)p.rosettes[i]=shown(miner.rosettes[i]);
    p.largestGap=shown(miner.largestRecordedGap);
    if(miner.largestGapMerit){p.merit=meritLabel(miner.largestGapMerit->hundredths);
        p.meritHundredths=miner.largestGapMerit->hundredths;p.meritAbove40=miner.largestGapMerit->above40;}
    if(miner.lastActivityHeight.value){
        p.lastBlock=profileNumber(*miner.lastActivityHeight.value);
        bool ok=false;const auto height=miner.lastActivityHeight.value->toLongLong(&ok);
        if(ok&&context.period&&context.period->height>=height)p.blocksAgo=context.period->height-height;
    }
    if(miner.publicIdentity){
        p.signingKeys=miner.publicIdentity->signingScripts.size();
        p.signingKeysComplete=miner.publicIdentity->aliasesComplete;
        p.linkKeys=miner.publicIdentity->signingScripts;
    }
    for(const auto& other:context.otherPeriods)
        for(const auto& row:other.second)
            if(row.id==miner.id&&row.validatedSearchPositions.value){
                p.periods.append({other.first,profileNumber(*row.validatedSearchPositions.value)});break;}
    return p;
}
}
