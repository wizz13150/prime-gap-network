#pragma once
#include "social/social_data.h"
#include <QMap>
#include <QSet>
#include <optional>

namespace pgn::social {
// Public labels are display data, never credentials or permissions. A complete
// same-anchor Total projection is required before any script is resolved.
class PublicNames {
    struct Name {QString operatorId,display;bool operator==(const Name&)const=default;};
    Identity requested_,publishedIdentity_;
    std::optional<LeaderboardPeriod> anchor_;
    QDateTime observed_,publishedUtc_;
    QSet<QString> operators_,ambiguous_,cursors_;
    QMap<QString,QString> scripts_,publishedScripts_;   // publishedScripts_: every code -> its miner, named or not
    QMap<QString,Name> candidates_,published_;
    QMap<QString,QString> activityProfiles_;
    QSet<QString> ambiguousProfiles_;
    QHash<QString,QString> publishedPresentation_;
    QString next_;
    qsizetype bytes_{};int rows_{};quint64 revision_{};bool collecting_{};
    QString fail(QString reason){clear();return reason;}
public:
    static constexpr int MaximumRows=500,MaximumBytes=1024*1024;
    void clear(){if(!published_.isEmpty()||!publishedPresentation_.isEmpty())++revision_;published_.clear();publishedScripts_.clear();publishedPresentation_.clear();publishedUtc_={};collecting_=false;}
    void begin(const Identity& identity){
        if(identity!=publishedIdentity_)clear();requested_=identity;anchor_.reset();observed_={};
        operators_.clear();ambiguous_.clear();cursors_.clear();activityProfiles_.clear();ambiguousProfiles_.clear();scripts_.clear();candidates_.clear();next_.clear();bytes_=rows_=0;collecting_=true;
    }
    QString append(const ReadRequest& request,const Snapshot& page){
        if(!collecting_||request.identity!=requested_||request.section!=Section::Miners||request.window!=Window::AllTime||request.cursor!=next_)return fail("Public-name lookup scope changed.");
        const auto error=validate(page,request);if(!error.isEmpty())return fail(error);
        if(!page.leaderboardPeriod||!validLeaderboardPeriod(*page.leaderboardPeriod,Window::AllTime)||page.leaderboardPeriod->total<0)return fail("Public-name anchor or exhaustive row count is unavailable.");
        if(!anchor_){anchor_=page.leaderboardPeriod;observed_=page.observedUtc;}
        else if(anchor_!=page.leaderboardPeriod)return fail("Public-name pages changed canonical anchor.");
        if(rows_+page.miners.size()>MaximumRows)return fail("Public-name projection exceeds the bounded display lookup.");
        for(const auto& miner:page.miners){
            if(operators_.contains(miner.id)||miner.id==QString(64,'0')||!QRegularExpression("^[0-9a-f]{64}$").match(miner.id).hasMatch())return fail("Repeated or invalid public-name operator.");
            operators_.insert(miner.id);++rows_;
            if(!miner.publicIdentity||!miner.publicIdentity->aliasesComplete||miner.publicIdentity->signingScripts.isEmpty())return fail("Complete public signing aliases are unavailable.");
            const auto& identity=*miner.publicIdentity;
            if(!miner.profileScript.isEmpty()){
                const auto known=activityProfiles_.value(miner.profileScript);
                if(!known.isEmpty()&&known!=miner.id)ambiguousProfiles_.insert(miner.profileScript);
                activityProfiles_.insert(miner.profileScript,miner.id);
            }
            bytes_+=miner.id.size()*2+miner.name.size()*2+identity.displayName.size()*2+256;
            for(const auto& script:identity.signingScripts){
                bytes_+=script.size()*2+128;if(bytes_>MaximumBytes)return fail("Public-name lookup byte limit reached.");
                if(scripts_.contains(script)&&scripts_[script]!=miner.id)ambiguous_.insert(script);
                else scripts_.insert(script,miner.id);
            }
            if(!identity.displayName.isEmpty())candidates_.insert(miner.id,{miner.id,publicIdentityDisplayName(miner.id,identity.displayName)});
        }
        if(!page.nextCursor.isEmpty()){
            if(cursors_.contains(page.nextCursor)||page.nextCursor==request.cursor)return fail("Repeated public-name page.");
            cursors_.insert(page.nextCursor);next_=page.nextCursor;return {};
        }
        if(rows_!=anchor_->total)return fail("Public-name projection is incomplete.");
        QMap<QString,Name> completed;
        for(auto it=scripts_.cbegin();it!=scripts_.cend();++it)if(!ambiguous_.contains(it.key())&&candidates_.contains(it.value()))completed.insert(it.key(),candidates_[it.value()]);
        if(completed!=published_||publishedIdentity_!=requested_)++revision_;
        QMap<QString,QString> whose;for(auto it=scripts_.cbegin();it!=scripts_.cend();++it)if(!ambiguous_.contains(it.key()))whose.insert(it.key(),it.value());
        QHash<QString,QString> presentation;
        for(auto it=whose.cbegin();it!=whose.cend();++it)presentation.insert(it.key(),it.value());
        for(auto it=activityProfiles_.cbegin();it!=activityProfiles_.cend();++it){
            if(ambiguous_.contains(it.key())||ambiguousProfiles_.contains(it.key())||
               (whose.contains(it.key())&&whose.value(it.key())!=it.value())){
                presentation.remove(it.key());
                continue;
            }
            presentation.insert(it.key(),it.value());
        }
        if((whose!=publishedScripts_||presentation!=publishedPresentation_)&&completed==published_&&publishedIdentity_==requested_)++revision_;
        publishedPresentation_=std::move(presentation);
        publishedScripts_=std::move(whose);published_=std::move(completed);publishedIdentity_=requested_;publishedUtc_=observed_;collecting_=false;next_.clear();return {};
    }
    void abandonRefresh(){collecting_=false;}
    QString nextCursor()const{return next_;}
    bool collecting()const{return collecting_;}
    int remaining()const{return MaximumRows-rows_;}
    quint64 revision()const{return revision_;}
    // Every code the chain lists today for the miners these codes belong to; an anchor is any code of the miner
    // that never changes (a script it mined with). Nothing while the registry is not complete and current.
    // A miner is an owner with or without a public name: its codes are read, not its label.
    std::optional<QSet<QString>> codesOfMiners(const Identity& context,const QSet<QString>& anchors,QDateTime now=QDateTime::currentDateTimeUtc())const{
        if(context!=publishedIdentity_||!current(publishedUtc_,now))return {};
        QSet<QString> miners;for(const auto& anchor:anchors){const auto it=publishedScripts_.constFind(anchor);if(it!=publishedScripts_.cend())miners.insert(*it);}
        QSet<QString> out;for(auto it=publishedScripts_.cbegin();it!=publishedScripts_.cend();++it)if(miners.contains(*it))out.insert(it.key());
        return out;
    }
    QHash<QString,QString> presentation(const Identity& context,QDateTime now=QDateTime::currentDateTimeUtc())const{
        if(context!=publishedIdentity_||!current(publishedUtc_,now))return {};
        return publishedPresentation_;
    }
    QString display(const Identity& context,const QString& script,QDateTime now=QDateTime::currentDateTimeUtc())const{
        if(context!=publishedIdentity_||!current(publishedUtc_,now))return {};
        return published_.value(script).display;
    }
};
}
