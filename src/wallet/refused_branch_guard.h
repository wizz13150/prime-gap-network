#pragma once
#include "wallet/stranded_fork_guard.h"
#include <algorithm>
#include <utility>
#include <vector>

namespace pgn::wallet {
// 36 confirmations instead of 100 before a mined coin is spent, since 31 Dec 2026, 11:00 UTC (block 1857 of Gold testnet
// 551f12d3). A Core older than 1.0.37 refuses the first block that spends such a coin and writes that refusal in its block
// index. A newer Core keeps it: the computer is up to date and stays behind for ever, as Robert's did at block 231
// (19 Dec 2026). Once per Core start, each branch that Core calls "invalid" from that block on is reconsidered, the highest
// first: one ordinary reconsiderblock, after which Core checks every block of it again with every one of its rules. A branch
// that is really invalid is refused again, and one with less work than ours is only no longer refused. Below our own height
// too: computers left behind together can have mined past the block they refused, and Core hears nothing above a refused
// block. The same block is never reconsidered twice by the same Core program.
class RefusedBranchGuard {
public:
 using Rpc=StrandedForkGuard::Rpc;
 using Log=std::function<void(const QString&)>;
 static constexpr int FirstHeight=1857,MostBranches=8;
 static constexpr auto MarkerName="refused-branch-reconsidered.json";

 // coreProgram: the SHA-256 of the running Core. A later Core with later rules may look again at what this one refused.
 RefusedBranchGuard(QString runtimeDirectory,QString coreProgram)
  :marker_(runtimeDirectory+"/"+MarkerName),core_(coreProgram.toLower()){}
 ~RefusedBranchGuard(){*alive_=false;}
 RefusedBranchGuard(const RefusedBranchGuard&)=delete;
 RefusedBranchGuard& operator=(const RefusedBranchGuard&)=delete;
 void setClockForTest(std::function<qint64()> clock){clock_=std::move(clock);}
 bool settled()const{return settled_;}

 // done() is always called exactly once, after any reconsiderblock reply.
 void check(const QString& genesis,qint64 tipHeight,const Rpc& rpc,const Log& log,std::function<void()> done){
  if(settled_||busy_||clock_()<retryAt_){done();return;}
  if(!strandedForkGenesis(genesis)){settled_=true;done();return;}
  busy_=true;
  const auto alive=alive_;
  rpc(QStringLiteral("getchaintips"),QJsonArray{},StrandedForkGuard::ReadTimeoutMs,
      [this,alive,tipHeight,rpc,log,done=std::move(done)](QJsonValue value,QString error)mutable{
   if(!*alive)return;
   if(!error.isEmpty()||!value.isArray()){
    retryAt_=clock_()+StrandedForkGuard::RetryAfterErrorMs;busy_=false;done();return;
   }
   Branches refused;
   static const QRegularExpression hex(QStringLiteral("^[0-9a-f]{64}$"));
   for(const auto& entry:value.toArray()){
    const auto tip=entry.toObject();const auto name=tip.value("hash").toString().toLower();const auto at=tip.value("height").toInteger(-1);
    if(tip.value("status").toString()!=QLatin1String("invalid")||at<FirstHeight||!hex.match(name).hasMatch()||already(name))continue;
    refused.emplace_back(at,name);
   }
   std::sort(refused.rbegin(),refused.rend());
   if(refused.size()>MostBranches)refused.resize(MostBranches);
   // The refusals an older Core left are all there at the start: one reading is enough.
   settled_=true;
   next(std::move(refused),tipHeight,rpc,log,std::move(done));
  });
 }

private:
 using Branches=std::vector<std::pair<qint64,QString>>; // height, hash
 void next(Branches left,qint64 tipHeight,const Rpc& rpc,const Log& log,std::function<void()> done){
   if(left.empty()){busy_=false;done();return;}
   const auto [height,hash]=left.front();left.erase(left.begin());
   if(!remember(hash,height,QStringLiteral("requested"))){
    busy_=false;log(QStringLiteral("REFUSED BRANCH · block %1 %2 is called invalid, but the one-time marker cannot be written; nothing reconsidered").arg(height).arg(hash));
    done();return;
   }
   log(QStringLiteral("REFUSED BRANCH · Core is at block %1 and calls block %2 %3 invalid: an older Core may have refused it. "
                      "Reconsidering it once, so Core checks it again with every rule; wallet untouched").arg(tipHeight).arg(height).arg(hash));
   rpc(QStringLiteral("reconsiderblock"),QJsonArray{hash},StrandedForkGuard::InvalidateTimeoutMs,
       [this,alive=alive_,hash=hash,height=height,left=std::move(left),tipHeight,rpc,log,done=std::move(done)](QJsonValue,QString error)mutable{
    if(!*alive)return;
    remember(hash,height,error.isEmpty()?QStringLiteral("reconsidered"):QStringLiteral("reply: ")+error.left(200));
    log(error.isEmpty()?QStringLiteral("REFUSED BRANCH · block %1 %2 reconsidered; Core resynchronizes from peers").arg(height).arg(hash)
                       :QStringLiteral("REFUSED BRANCH · reconsiderblock %1 answered: %2 (not repeated)").arg(hash,error.left(200)));
    next(std::move(left),tipHeight,rpc,log,std::move(done));
   });
 }
 QJsonObject marker()const{
  QFile file(marker_);
  if(!file.open(QIODevice::ReadOnly)||file.size()>65536)return {};
  return QJsonDocument::fromJson(file.readAll()).object();
 }
 bool already(const QString& hash)const{return marker().value(core_).toObject().contains(hash);}
 // Only what this Core program did is kept: what an earlier one did no longer decides anything.
 bool remember(const QString& hash,qint64 height,const QString& outcome){
  auto mine=marker().value(core_).toObject();
  mine.insert(hash,QJsonObject{{"height",height},{"outcome",outcome},{"utc",QDateTime::currentDateTimeUtc().toString(Qt::ISODate)}});
  const auto bytes=QJsonDocument(QJsonObject{{"schema","pgn-refused-branch-1"},{core_,mine}}).toJson(QJsonDocument::Indented);
  QSaveFile file(marker_);
  return file.open(QIODevice::WriteOnly)&&file.write(bytes)==bytes.size()&&file.commit();
 }
 QString marker_,core_;
 bool settled_{},busy_{};
 qint64 retryAt_{};
 std::function<qint64()> clock_{[]{return QDateTime::currentMSecsSinceEpoch();}};
 std::shared_ptr<bool> alive_{std::make_shared<bool>(true)};
};
}
