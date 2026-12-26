#pragma once
// Every coin a Gold block pays, ticket by ticket: the Gold (or Quadrigantium), the rosettes it pays and what remains
// (audit pay, or anything this reader cannot explain). Read only from the chain, block after block, with the rule of
// the engine's read_awards (src/engine/runtime_host/horizon_range_awards.py); nothing here decides what a block may pay.
//
// The rule, as Core applies it:
//  - the genesis coinbase carries the policy (PGNTESTNET-REWARDS-1): the Gold, Silver, Bronze and Rust grants, halved
//    every `era` Gold blocks, and the Quadrigantium bonus above an exceptional merit;
//  - the first payment of a Gold block is its Gold;
//  - the rosettes claimed by a Gold block are paid by the NEXT Gold block. Each colour has a pot that grows by its grant
//    at every Gold; when claims of that colour are paid, the pot is shared equally (the first ones in gap-identity order
//    take the remainder) and empties;
//  - a rosette's colour is one, two or three merits below the Gold target of its report.
// The totals owed to each owner must equal a payment of the block: otherwise the block is marked unexplained.
#include "science/published_gaps.h"
#include "ui/merit_palette.h"
#include <QDataStream>
#include <QIODevice>
#include <QCryptographicHash>
#include <QHash>
#include <array>
#include <functional>
#include <QJsonArray>
#include <QJsonObject>
#include <QMap>
#include <QString>
#include <QVector>
#include <algorithm>
#include <cmath>
#include <optional>

namespace pgn::ui::rewards {
enum class Kind { Gold, Quadrigantium, Silver, Bronze, Rust, Audit };
inline QString kindName(Kind kind){
    switch(kind){
    case Kind::Gold:return QStringLiteral("Gold");
    case Kind::Quadrigantium:return QStringLiteral("Quadrigantium");
    case Kind::Silver:return QStringLiteral("Silver rosette");
    case Kind::Bronze:return QStringLiteral("Bronze rosette");
    case Kind::Rust:return QStringLiteral("Rust rosette");
    case Kind::Audit:return QStringLiteral("Audit pay");
    }
    return {};
}
inline MeritTier kindTier(Kind kind){
    switch(kind){
    case Kind::Gold:case Kind::Quadrigantium:return MeritTier::Gold;
    case Kind::Silver:return MeritTier::Silver;
    case Kind::Bronze:return MeritTier::Bronze;
    case Kind::Rust:return MeritTier::NearMiss;
    default:return MeritTier::Ordinary;
    }
}
struct Policy { quint32 era{}; qint64 gold{},silver{},bronze{},rust{},exceptional{}; quint32 exceptionalTarget{}; };
struct Output { qint64 value{}; QByteArray script; };
// A report as getpgnworkview "tickets" lists it, with what the reader needs.
struct Report {
    QString request,ticketRequest,ticketNumber,owner,ticket,detailsRoot,start,end;
    int height{},targetHeight{};
    QStringList auditors;     // scripts of its first and second audit, once both passed
};
struct Award {
    int height{};QString block;qint64 time{};Kind kind{Kind::Gold};qint64 coin{};
    QString owner;            // script, hex
    QString request,ticketNumber;
    quint64 gap{};QString lower;double merit{std::nan("")};
    int claimedAt{};          // block that published the rosette claim
    qint64 pot{};int shares{}; // the pot of its colour in this block and the number of rosettes that shared it equally
};
struct BlockRewards { int height{};QString hash;qint64 time{};bool gold{};bool explained{true};QString problem;QVector<Award> awards; };

namespace detail {
using science::published_gaps_detail::Reader;
using science::published_gaps_detail::Malformed;
inline QByteArray hex(QByteArrayView bytes){return QByteArray(bytes.data(),bytes.size()).toHex();}
// The outputs of a coinbase with their values (published_gaps keeps only the scripts).
inline QVector<Output> coinbaseOutputs(QByteArrayView raw){
    Reader reader(raw);reader.take(4);
    const bool witness=raw.size()>6&&raw[4]==0&&raw[5]==1;if(witness)reader.take(2);
    const auto inputs=reader.count();if(inputs!=1)throw Malformed("a coinbase has exactly one input");
    reader.take(36);reader.field(10000);reader.take(4);
    const auto count=reader.count();if(count==0||count>4096)throw Malformed("output count over its limit");
    QVector<Output> outputs;
    for(quint64 i=0;i<count;++i){Output out;out.value=qint64(reader.little(8));const auto script=reader.field(4*1024*1024);out.script=QByteArray(script.data(),script.size());outputs.append(out);}
    return outputs;
}
inline std::optional<QByteArrayView> tagged(const QVector<Output>& outputs,const QByteArray& tag){
    for(const auto& out:outputs)if(const auto payload=science::published_gaps_detail::taggedPayload(out.script,tag))return payload;
    return std::nullopt;
}
// ln of an exact decimal integer, to double precision.
inline double lnDecimal(const QString& digits){
    if(digits.isEmpty())return std::nan("");
    const int keep=std::min<int>(17,int(digits.size()));
    return std::log(digits.left(keep).toDouble())+double(digits.size()-keep)*std::log(10.0);
}
inline double merit(quint64 gap,const QString& lower){return double(gap)/lnDecimal(lower);}
inline QByteArray bigEndian(const QString& decimal){
    boost::multiprecision::cpp_int value(decimal.toStdString());QByteArray raw;
    while(value>0){raw.prepend(char(static_cast<unsigned>(value&0xff)));value>>=8;}
    return raw;
}
// Core's gap identity orders the claims that share a remainder.
inline QByteArray gapIdentity(const QString& lower,quint64 gap){
    QByteArray encoded("PGN/UNAPPROVED/GLOBAL-GAP-FACT/1",33);
    for(const auto& raw:{bigEndian(lower),bigEndian(QString::number(gap))}){encoded.append(char(raw.size()));encoded.append(raw);}
    return QCryptographicHash::hash(encoded,QCryptographicHash::Sha256);
}
inline QByteArray compactSize(quint64 n){
    QByteArray out;
    if(n<253){out.append(char(n));return out;}
    const int bytes=n<=0xffff?2:n<=0xffffffffULL?4:8;out.append(char(bytes==2?253:bytes==4?254:255));
    for(int i=0;i<bytes;++i)out.append(char((n>>(8*i))&0xff));
    return out;
}
struct Claim { QString request,lower;quint64 gap{};quint32 index{};QVector<QByteArray> siblings;QByteArray segment;std::optional<std::pair<QByteArray,QByteArray>> roots; };
inline QVector<Claim> rosetteClaims(QByteArrayView payload){
    Reader reader(payload);
    reader.domain(reader.startsWith(science::published_gaps_detail::NearMissV2)?science::published_gaps_detail::NearMissV2:science::published_gaps_detail::NearMissV1);
    const auto count=reader.count();if(count>4096)throw Malformed("too many near misses");
    QVector<Claim> claims;
    for(quint64 i=0;i<count;++i){
        Claim claim;claim.request=science::published_gaps_detail::displayHash(reader.take(32));
        const auto index=quint32(reader.little(4));claim.index=index&0x7fffffff;
        reader.count();
        const auto siblings=reader.count();if(siblings>64)throw Malformed("too many claim siblings");
        for(quint64 s=0;s<siblings;++s){const auto raw=reader.take(32);claim.siblings.append(QByteArray(raw.data(),raw.size()));}
        const auto segment=reader.field(quint64(payload.size()));claim.segment=QByteArray(segment.data(),segment.size());
        QString upper;std::tie(claim.lower,claim.gap)=science::published_gaps_detail::certifiedGap(reader.field(quint64(payload.size())),&upper);
        if(index>>31){const auto a=reader.take(32),b=reader.take(32);claim.roots=std::make_pair(QByteArray(a.data(),a.size()),QByteArray(b.data(),b.size()));}
        claims.append(claim);
    }
    reader.end();return claims;
}
// True when a near miss proves its place in this report (Core verifySegment and CombinedGoldScientificRoot).
inline bool inReport(const Claim& claim,const Report& report){
    const auto sha=[](const QByteArray& bytes){return QCryptographicHash::hash(bytes,QCryptographicHash::Sha256);};
    auto expected=QByteArray::fromHex(report.detailsRoot.toLatin1());if(expected.size()!=32)return false;
    if(claim.roots){if(sha(QByteArray("PGN/GOLD-SCIENTIFIC-ROOT/2",27)+claim.roots->first+claim.roots->second)!=expected)return false;expected=claim.roots->first;}
    auto node=sha(claim.segment);quint32 index=claim.index;
    for(const auto& sibling:claim.siblings){node=sha(QByteArray("PGN result node V1",19)+(index%2?sibling+node:node+sibling));index/=2;}
    const auto integer=[](const QString& decimal){const auto raw=bigEndian(decimal);return compactSize(quint64(raw.size()))+raw;};
    boost::multiprecision::cpp_int width(report.end.toStdString());width-=boost::multiprecision::cpp_int(report.start.toStdString());
    const auto identity=QByteArray::fromHex(report.ticket.toLatin1())+integer(report.start)+integer(QString::fromStdString(width.str()))+compactSize(100);
    return sha(QByteArray("PGN range root V1",18)+identity+node)==expected;
}
}

inline std::optional<Policy> policyFromGenesis(QByteArrayView coinbase){
    try{
        const auto outputs=detail::coinbaseOutputs(coinbase);
        const auto payload=detail::tagged(outputs,QByteArray("PGNTESTNET-REWARDS-1"));
        if(!payload||payload->size()!=61||quint8((*payload)[0])!=1)return std::nullopt;
        detail::Reader reader(payload->sliced(1));Policy policy;
        policy.era=quint32(reader.little(4));reader.little(4);
        policy.gold=qint64(reader.little(8));policy.silver=qint64(reader.little(8));policy.bronze=qint64(reader.little(8));policy.rust=qint64(reader.little(8));
        reader.little(8);policy.exceptional=qint64(reader.little(8));policy.exceptionalTarget=quint32(reader.little(4));
        if(policy.era==0)return std::nullopt;
        return policy;
    }catch(const std::exception&){return std::nullopt;}
}

// Reports of getpgnworkview "tickets" pages, keyed by report request (Gold reports also by their own request).
struct ReportBook {
    QHash<QString,Report> reports;   // by report request
    QHash<QString,Report> tickets;   // by ticket request (a ticket without a Gold is leased under its own request)
    void add(const Report& report){reports.insert(report.request,report);if(!report.ticketRequest.isEmpty())tickets.insert(report.ticketRequest,report);}
    // Returns the reports of the page, as they were understood.
    QVector<Report> addPage(const QJsonObject& page){
        QVector<Report> read;
        QHash<QString,QJsonObject> leases,audits;
        for(const auto& v:page.value("state").toObject().value("leases").toArray()){const auto lease=v.toObject();leases.insert(lease.value("request").toString(),lease);}
        for(const auto& v:page.value("audits").toArray()){const auto audit=v.toObject();audits.insert(audit.value("request_id").toString(),audit);}
        for(const auto& v:page.value("reports").toArray()){const auto row=v.toObject();Report report;
            report.request=row.value("request_id").toString();report.ticketRequest=row.value("ticket_request").toString();
            // CoreRuntime names the row of a report without a Gold by the report; Core itself, by the ticket.
            const auto lease=report.ticketRequest.isEmpty()||leases.contains(report.request)?leases.value(report.request):leases.value(report.ticketRequest);
            const auto audit=audits.value(report.request);
            report.ticketNumber=lease.value("ticket_number").toString();report.start=lease.value("start").toString();report.end=lease.value("end").toString();
            report.owner=row.value("miner_script").toString();report.ticket=row.value("ticket").toString();report.height=row.value("height").toInt();
            report.detailsRoot=audit.value("details_root").toString();
            // A report audited before its block keeps the target it was audited under.
            const auto jobs=audit.value("jobs").toArray();QList<int> passedSlots;QSet<int> passedHeights;
            for(const auto& j:jobs){const auto job=j.toObject();if(job.value("state")=="passed"){passedSlots<<job.value("slot").toInt();passedHeights.insert(job.value("passed_height").toInt());}}
            const bool validated=row.value("state")=="audits_passed"&&row.value("scientific_accepted").toBool()&&audit.value("audited").toBool()&&passedSlots==QList<int>{0,1};
            const bool early=validated&&passedHeights==QSet<int>{report.height};
            report.targetHeight=early&&!jobs.isEmpty()?jobs.first().toObject().value("issued").toInt():report.height;
            // Beta 144: the target of the start of its ticket judges all its gaps, and Core names the block that carries it.
            if(const auto started=audit.value("ticket_target_height").toInt();started>0)report.targetHeight=started;
            if(validated)for(const auto& j:jobs)if(j.toObject().value("state")=="passed")report.auditors<<j.toObject().value("actor").toString();
            add(report);read.append(report);
        }
        return read;
    }
    int size()const{return int(reports.size());}
};

// The ledger reads Gold blocks in chain order, from block 1, and remembers what it needs for the next one.
class Ledger {
public:
    explicit Ledger(Policy policy):policy_(policy){}
    // What the ledger asks while it reads a block, wherever the answers are kept.
    struct Lookup {
        std::function<qint64(int)> target;                           // merit_target_q16 of a height read so far, below zero when unknown
        std::function<Report(const QString&)> report;                // by report request
        std::function<QVector<Report>(const QString&)> tickets;      // every report of a ticket request
    };
    bool add(int height,const QString& hash,qint64 time,QByteArrayView coinbase,const QHash<int,qint64>& targets,const ReportBook& book,BlockRewards* out){
        return add(height,hash,time,coinbase,Lookup{[&](int h){return targets.value(h,-1);},[&](const QString& r){return book.reports.value(r);},
            [&](const QString& r){const auto found=book.tickets.constFind(r);return found==book.tickets.cend()?QVector<Report>{}:QVector<Report>{*found};}},out);}
    // Returns false when a claim names a report that is not known yet: read the tickets again, then retry.
    bool add(int height,const QString& hash,qint64 time,QByteArrayView coinbase,const Lookup& known,BlockRewards* out){
        using namespace detail;
        BlockRewards block;block.height=height;block.hash=hash;block.time=time;
        QVector<Output> outputs;
        try{outputs=coinbaseOutputs(coinbase);}catch(const std::exception& error){block.explained=false;block.problem=QString("Unreadable coinbase: %1").arg(error.what());*out=block;commit(block);return true;}
        const auto proof=tagged(outputs,science::published_gaps_detail::ProofTag);
        if(!proof){*out=block;commit(block);return true;}
        // Resolve the claims this Gold publishes before changing any state, so a retry starts from the same point.
        QVector<Pending> published;
        try{
            if(const auto payload=tagged(outputs,science::published_gaps_detail::NearMissTag)){
                for(const auto& claim:rosetteClaims(*payload)){
                    auto report=known.report(claim.request);const auto tickets=known.tickets(claim.request);
                    // A ticket and a later Gold of another miner can share a request: the proof names the report, as in Core.
                    const auto proven=std::find_if(tickets.begin(),tickets.end(),[&](const Report& r){return inReport(claim,r);});
                    if(proven!=tickets.end())report=*proven;else if(report.request.isEmpty()&&!tickets.isEmpty())report=tickets.first();
                    if(report.request.isEmpty())return false;
                    const auto target=known.target(report.targetHeight);
                    const double scaled=double(claim.gap)*65536.0/lnDecimal(claim.lower);
                    Kind colour=Kind::Audit;
                    if(target>0){if(scaled>=target-65536&&scaled<target)colour=Kind::Silver;else if(scaled>=target-2*65536&&scaled<target)colour=Kind::Bronze;else if(scaled>=target-3*65536&&scaled<target)colour=Kind::Rust;}
                    published.append({gapIdentity(claim.lower,claim.gap),colour,report.owner,claim.gap,claim.lower,claim.request,report.ticketNumber,height});
                }
            }
        }catch(const std::exception& error){block.explained=false;block.problem=QString("Unreadable list of rosettes: %1").arg(error.what());}
        block.gold=true;
        const int halvings=int(golds_/policy_.era);
        const auto grant=[&](qint64 amount){return halvings>=63?qint64(0):amount>>halvings;};
        ++golds_;
        QVector<Output> payments;for(const auto& o:outputs)if(o.script.isEmpty()||quint8(o.script[0])!=0x6a)payments.append(o);
        // The Gold.
        science::PublishedGap gap;bool gapRead=false;
        try{gap=science::published_gaps_detail::goldGap(*proof);gapRead=true;}catch(const std::exception&){}
        if(payments.isEmpty()){block.explained=false;block.problem="This Gold block pays nothing";}
        else{
            const auto winner=payments.takeFirst();Award award;award.height=height;award.block=hash;award.time=time;award.owner=QString::fromLatin1(winner.script.toHex());award.claimedAt=height;
            if(gapRead){award.gap=gap.gap;award.lower=gap.lower;award.merit=merit(gap.gap,gap.lower);award.request=gap.request;
                const auto report=known.report(gap.request);award.ticketNumber=report.ticketNumber;}
            const bool record=gapRead&&double(gap.gap)*65536.0/lnDecimal(gap.lower)>=double(policy_.exceptionalTarget);
            if(record&&winner.value>=grant(policy_.gold)+policy_.exceptional){award.kind=Kind::Quadrigantium;award.coin=grant(policy_.gold)+policy_.exceptional;}
            else{award.kind=Kind::Gold;award.coin=grant(policy_.gold);if(winner.value<award.coin){block.explained=false;block.problem="This block pays less than its Gold award";}}
            // Whatever the winner output carries above the award stays visible as its own line.
            if(winner.value>award.coin){Award extra=award;extra.kind=Kind::Audit;extra.coin=winner.value-award.coin;extra.request.clear();extra.ticketNumber.clear();extra.gap=0;extra.lower.clear();extra.merit=std::nan("");block.awards.append(award);block.awards.append(extra);}
            else block.awards.append(award);
        }
        // The rosettes claimed by the previous Gold, paid from the pot of their colour.
        QHash<QString,qint64> owed;
        for(const Kind colour:{Kind::Silver,Kind::Bronze,Kind::Rust}){
            const int c=colour==Kind::Silver?0:colour==Kind::Bronze?1:2;
            pots_[c]+=grant(colour==Kind::Silver?policy_.silver:colour==Kind::Bronze?policy_.bronze:policy_.rust);
            QVector<Pending> claims;for(const auto& p:pending_)if(p.colour==colour)claims.append(p);
            std::sort(claims.begin(),claims.end(),[](const Pending& a,const Pending& b){
                if(a.identity!=b.identity)return a.identity<b.identity;if(a.owner!=b.owner)return a.owner<b.owner;if(a.gap!=b.gap)return a.gap<b.gap;return a.lower<b.lower;});
            for(int i=0;i<claims.size();++i){const auto& p=claims[i];const qint64 n=claims.size();
                Award award;award.height=height;award.block=hash;award.time=time;award.kind=colour;award.coin=pots_[c]/n+(i<pots_[c]%n?1:0);
                award.owner=p.owner;award.request=p.request;award.ticketNumber=p.ticketNumber;award.gap=p.gap;award.lower=p.lower;award.merit=merit(p.gap,p.lower);award.claimedAt=p.claimedAt;award.pot=pots_[c];award.shares=int(n);
                owed[p.owner]+=award.coin;block.awards.append(award);}
            if(!claims.isEmpty())pots_[c]=0;
        }
        // Each owner's rosettes are one payment of the block; any other payment is audit pay or unexplained.
        for(auto it=owed.cbegin();it!=owed.cend();++it){
            const auto found=std::find_if(payments.begin(),payments.end(),[&](const Output& o){return o.value==it.value()&&QString::fromLatin1(o.script.toHex())==it.key();});
            if(found==payments.end()){block.explained=false;block.problem="The rosettes paid differ from the rosettes written";}else payments.erase(found);
        }
        for(const auto& rest:payments){Award award;award.height=height;award.block=hash;award.time=time;award.kind=Kind::Audit;award.coin=rest.value;award.owner=QString::fromLatin1(rest.script.toHex());award.claimedAt=height;block.awards.append(award);}
        pending_=published;
        *out=block;commit(block);return true;
    }
    int height()const{return height_;}
    QString hash()const{return hash_;}
    int pendingClaims()const{return int(pending_.size());}
    // Of one person, whose addresses are `owners`, or of one ticket: its Silver, Bronze and Rust written in the last Gold block, paid with the next one, and
    // those whose colour is not known.
    std::array<int,4> waiting(const QStringList& owners,const QString& ticket)const{
        std::array<int,4> found{};
        for(const auto& p:pending_)if((owners.isEmpty()||owners.contains(p.owner))&&(ticket.isEmpty()||p.ticketNumber==ticket))
            ++found[p.colour>=Kind::Silver&&p.colour<=Kind::Rust?std::size_t(int(p.colour)-int(Kind::Silver)):3];
        return found;
    }
    // The rosettes the last Gold inscribed. The next Gold pays them: until then they have no coin.
    QVector<Award> inscribed()const{QVector<Award> out;for(const auto& p:pending_){Award a;a.kind=p.colour;a.owner=p.owner;a.request=p.request;a.ticketNumber=p.ticketNumber;a.gap=p.gap;a.lower=p.lower;a.merit=detail::merit(p.gap,p.lower);a.claimedAt=p.claimedAt;out.append(a);}
        std::stable_sort(out.begin(),out.end(),[](const Award& a,const Award& b){return a.kind<b.kind;});return out;}
    // The tickets keep their place and take another number (RewardStore::renumber).
    void shiftTickets(qint64 by){for(auto& p:pending_)if(!p.ticketNumber.isEmpty())p.ticketNumber=QString::number(p.ticketNumber.toLongLong()+by);}
    // What the next block needs: everything but the policy, which the genesis gives again.
    QByteArray save()const{QByteArray bytes;QDataStream s(&bytes,QIODevice::WriteOnly);s.setVersion(QDataStream::Qt_6_0);s<<qint32(height_)<<hash_<<golds_<<pots_[0]<<pots_[1]<<pots_[2]<<qint32(pending_.size());
        for(const auto& p:pending_)s<<p.identity<<qint32(p.colour)<<p.owner<<p.gap<<p.lower<<p.request<<p.ticketNumber<<qint32(p.claimedAt);return bytes;}
    bool restore(const QByteArray& bytes){Ledger next(policy_);QDataStream s(bytes);s.setVersion(QDataStream::Qt_6_0);qint32 height{},count{};s>>height>>next.hash_>>next.golds_>>next.pots_[0]>>next.pots_[1]>>next.pots_[2]>>count;
        if(s.status()!=QDataStream::Ok||height<1||count<0||count>bytes.size())return false;next.height_=height;
        for(qint32 i=0;i<count;++i){Pending p;qint32 colour{},claimed{};s>>p.identity>>colour>>p.owner>>p.gap>>p.lower>>p.request>>p.ticketNumber>>claimed;if(s.status()!=QDataStream::Ok||colour<0||colour>qint32(Kind::Audit))return false;p.colour=Kind(colour);p.claimedAt=claimed;next.pending_.append(p);}
        if(!s.atEnd())return false;*this=next;return true;}
private:
    struct Pending { QByteArray identity;Kind colour{};QString owner;quint64 gap{};QString lower,request,ticketNumber;int claimedAt{}; };
    void commit(const BlockRewards& block){height_=block.height;hash_=block.hash;}
    Policy policy_;qint64 pots_[3]{};QVector<Pending> pending_;qint64 golds_{};int height_{};QString hash_;
};
}
