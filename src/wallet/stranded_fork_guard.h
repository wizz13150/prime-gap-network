#pragma once
#include <QDateTime>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QRegularExpression>
#include <QSaveFile>
#include <QString>
#include <functional>
#include <memory>

namespace pgn::wallet {
// Gold testnet 551f12d3: the target by tenths is consensus from block 232
// (Core 1.0.29, commit 52e16b78). A node that stayed on Core 1.0.28 refused the
// network's block 232 and could mine its own old-rule branch. Once that branch
// is more than -checkblocks (6) above 232, Core 1.0.29 starts on it without
// rechecking 232. This guard sends that node back to the network by one
// ordinary invalidateblock of its own block 232. It changes no consensus rule:
// Core keeps every rule, and peers then supply the network's 232 and onward.
struct StrandedForkCheckpoint {
 const char* genesis;
 int height;
 const char* hash;
};
inline constexpr StrandedForkCheckpoint GoldTenthsCheckpoint{
 "551f12d3bf09cd5a48522b80be1846b2df42713422ef93602ceaf86aaa7437bd",232,
 "7c704821b2c15c30129380be4fe8fa6504ac8b6ab1afe42f046ae2e47a78bff0"};

inline bool strandedForkGenesis(const QString& genesis,const StrandedForkCheckpoint& checkpoint=GoldTenthsCheckpoint){
 return genesis.compare(QLatin1String(checkpoint.genesis),Qt::CaseInsensitive)==0;
}

// One instance per Core process (owner epoch). Marker in the UI runtime
// directory, never in the chain or wallet folders: a hash is invalidated at
// most once, across restarts and Horizon versions.
class StrandedForkGuard {
public:
 using Reply=std::function<void(QJsonValue,QString)>;
 using Rpc=std::function<void(const QString& method,const QJsonArray& params,int timeoutMs,Reply)>;
 static constexpr int InvalidateTimeoutMs=180000;
 // The read runs before Ready on every Core start: it is short, and a failed
 // or late read is not retried for RetryAfterErrorMs (Ready goes on at once).
 static constexpr int ReadTimeoutMs=3000;
 static constexpr qint64 RetryAfterErrorMs=30000;
 void setClockForTest(std::function<qint64()> clock){clock_=std::move(clock);}
 static constexpr auto MarkerName="stranded-fork-invalidated.json";

 explicit StrandedForkGuard(QString runtimeDirectory,StrandedForkCheckpoint checkpoint=GoldTenthsCheckpoint)
  :marker_(runtimeDirectory+"/"+MarkerName),checkpoint_(checkpoint){}
 bool settled()const{return settled_;}
 bool busy()const{return busy_;}
 // tipHeight is the verified active height of this Core. done() is always
 // called exactly once, after any invalidateblock reply.
 void check(const QString& genesis,qint64 tipHeight,const Rpc& rpc,
            const std::function<void(const QString&)>& log,std::function<void()> done){
  if(settled_||busy_){done();return;}
  if(!strandedForkGenesis(genesis,checkpoint_)){settled_=true;done();return;}
  if(tipHeight==checkpoint_.height-1){reconsiderNetworkBlock(rpc,log,std::move(done));return;}
  if(tipHeight<checkpoint_.height){done();return;}
  if(clock_()<retryAt_){done();return;}
  busy_=true;
  const auto alive=alive_;
  rpc(QStringLiteral("getblockhash"),QJsonArray{checkpoint_.height},ReadTimeoutMs,
      [this,alive,rpc,log,done=std::move(done)](QJsonValue value,QString error)mutable{
   if(!*alive)return;
   const auto hash=value.toString().toLower();
   static const QRegularExpression hex(QStringLiteral("^[0-9a-f]{64}$"));
   if(!error.isEmpty()||!hex.match(hash).hasMatch()){retryAt_=clock_()+RetryAfterErrorMs;busy_=false;done();return;}
   if(hash==QLatin1String(checkpoint_.hash)){settled_=true;busy_=false;done();return;}
   if(invalidated(hash)){
    settled_=true;busy_=false;
    log(QStringLiteral("STRANDED FORK · block %1 %2 was already invalidated once; not repeated").arg(checkpoint_.height).arg(hash));
    done();return;
   }
   if(!remember(hash,QStringLiteral("requested"))){
    settled_=true;busy_=false;
    log(QStringLiteral("STRANDED FORK · block %1 %2 differs from the network block %3, but the one-time marker cannot be written; nothing invalidated")
        .arg(checkpoint_.height).arg(hash,QLatin1String(checkpoint_.hash)));
    done();return;
   }
   log(QStringLiteral("STRANDED FORK · active block %1 is %2, the network block is %3 (rule by tenths, Core 1.0.29). "
                      "Invalidating %2 once so Core returns to block %4 and resynchronizes from peers; wallet untouched")
       .arg(checkpoint_.height).arg(hash,QLatin1String(checkpoint_.hash)).arg(checkpoint_.height-1));
   rpc(QStringLiteral("invalidateblock"),QJsonArray{hash},InvalidateTimeoutMs,
       [this,alive,hash,log,done=std::move(done)](QJsonValue,QString error)mutable{
    if(!*alive)return;
    remember(hash,error.isEmpty()?QStringLiteral("invalidated"):QStringLiteral("reply: ")+error.left(200));
    log(error.isEmpty()
        ?QStringLiteral("STRANDED FORK · block %1 %2 invalidated; waiting for the network block %3 from peers").arg(checkpoint_.height).arg(hash,QLatin1String(checkpoint_.hash))
        :QStringLiteral("STRANDED FORK · invalidateblock %1 answered: %2 (not repeated)").arg(hash,error.left(200)));
    busy_=false;done();
   });
  });
 }
 // Robert, 19 Dec 2026 07:54: Core 1.0.28 had refused the network's block 232 and marked it failed in its block
 // index. Once the guard above returned that node to 231, Core 1.0.29 still kept that mark: it never asked for 232
 // again and stayed at 231, the GPU idle. At 231, a chain tip of this genesis at 232 or above that Core calls
 // "invalid" means that mark: one ordinary reconsiderblock of the network's 232 lifts it (Core checks the block again
 // with every rule; the node's own old-rule blocks stay invalidated). Once per node, as invalidateblock.
 void reconsiderNetworkBlock(const Rpc& rpc,const std::function<void(const QString&)>& log,std::function<void()> done){
  const QString network=QLatin1String(checkpoint_.hash);
  if(clock_()<retryAt_){done();return;}
  if(reconsidered(network)){settled_=true;done();return;}
  busy_=true;
  const auto alive=alive_;
  rpc(QStringLiteral("getchaintips"),QJsonArray{},ReadTimeoutMs,
      [this,alive,rpc,log,network,done=std::move(done)](QJsonValue value,QString error)mutable{
   if(!*alive)return;
   bool failedAbove=false;
   for(const auto& tip:value.toArray()){
    const auto entry=tip.toObject();
    failedAbove=failedAbove||(entry.value(QStringLiteral("status")).toString()==QLatin1String("invalid")
                              &&entry.value(QStringLiteral("height")).toInteger(-1)>=checkpoint_.height);
   }
   if(!error.isEmpty()||!failedAbove){retryAt_=clock_()+RetryAfterErrorMs;busy_=false;done();return;}
   if(!remember(network,QStringLiteral("requested"),QStringLiteral("reconsidered"))){
    settled_=true;busy_=false;
    log(QStringLiteral("STRANDED FORK · Core stays at block %1 with an invalid branch above it, but the one-time marker "
                       "cannot be written; nothing reconsidered").arg(checkpoint_.height-1));
    done();return;
   }
   log(QStringLiteral("STRANDED FORK · Core stays at block %1 and calls a branch above it invalid: an older Core refused "
                      "the network block %2 %3. Reconsidering it once, so Core checks it again and resynchronizes from peers; wallet untouched")
       .arg(checkpoint_.height-1).arg(checkpoint_.height).arg(network));
   rpc(QStringLiteral("reconsiderblock"),QJsonArray{network},InvalidateTimeoutMs,
       [this,alive,network,log,done=std::move(done)](QJsonValue,QString error)mutable{
    if(!*alive)return;
    remember(network,error.isEmpty()?QStringLiteral("reconsidered"):QStringLiteral("reply: ")+error.left(200),
             QStringLiteral("reconsidered"));
    log(error.isEmpty()
        ?QStringLiteral("STRANDED FORK · network block %1 %2 reconsidered; Core resynchronizes from peers").arg(checkpoint_.height).arg(network)
        :QStringLiteral("STRANDED FORK · reconsiderblock %1 answered: %2 (not repeated)").arg(network,error.left(200)));
    settled_=true;busy_=false;done();
   });
  });
 }
 bool reconsidered(const QString& hash)const{return markerEntries(QStringLiteral("reconsidered")).contains(hash);}
 ~StrandedForkGuard(){*alive_=false;}
 StrandedForkGuard(const StrandedForkGuard&)=delete;
 StrandedForkGuard& operator=(const StrandedForkGuard&)=delete;

 bool invalidated(const QString& hash)const{return markerEntries().contains(hash);}
private:
 QJsonObject marker()const{
  QFile file(marker_);
  if(!file.open(QIODevice::ReadOnly)||file.size()>65536)return {};
  return QJsonDocument::fromJson(file.readAll()).object();
 }
 QJsonObject markerEntries(const QString& section=QStringLiteral("invalidated"))const{
  return marker().value(section).toObject();
 }
 bool remember(const QString& hash,const QString& outcome,const QString& section=QStringLiteral("invalidated")){
  auto whole=marker();
  auto entries=whole.value(section).toObject();
  entries.insert(hash,QJsonObject{{"height",checkpoint_.height},{"network_hash",QLatin1String(checkpoint_.hash)},
                                  {"outcome",outcome},{"utc",QDateTime::currentDateTimeUtc().toString(Qt::ISODate)}});
  whole.insert(QStringLiteral("schema"),QStringLiteral("pgn-stranded-fork-1"));
  whole.insert(section,entries);
  const auto bytes=QJsonDocument(whole).toJson(QJsonDocument::Indented);
  QSaveFile file(marker_);
  return file.open(QIODevice::WriteOnly)&&file.write(bytes)==bytes.size()&&file.commit();
 }
 QString marker_;
 StrandedForkCheckpoint checkpoint_;
 bool settled_{},busy_{};
 qint64 retryAt_{};
 std::function<qint64()> clock_{[]{return QDateTime::currentMSecsSinceEpoch();}};
 std::shared_ptr<bool> alive_{std::make_shared<bool>(true)};
};
}
