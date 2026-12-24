#include "wallet/difficulty_history.h"
#include "wallet/difficulty_history_feed.h"
#include <QStringList>
#include <vector>
#include <QCoreApplication>
#include <QTemporaryDir>
#include <QFileInfo>
#include <QJsonValue>
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <sqlite3.h>
#include <iostream>
#define REQUIRE(x) do{if(!(x)){std::cerr<<"FAIL "<<__LINE__<<": "<<#x<<'\n';return 1;}}while(0)
static QString hash(qint64 n){return QString::fromLatin1(QCryptographicHash::hash(QByteArray::number(n),QCryptographicHash::Sha256).toHex());}
static QJsonObject header(qint64 n,const QJsonValue& difficulty){QJsonObject result{{"hash",hash(n)},{"height",n},{"difficulty",difficulty},{"extension","literal $(never-execute)"}};if(n)result.insert("previousblockhash",hash(n-1));return result;}
static qint64 count(const QString& file,const char* table){sqlite3* db{};if(sqlite3_open_v2(file.toUtf8().constData(),&db,SQLITE_OPEN_READONLY,nullptr)!=SQLITE_OK)return -1;const auto sql=QByteArray("SELECT count(*) FROM ")+table;sqlite3_stmt* statement{};sqlite3_prepare_v2(db,sql.constData(),-1,&statement,nullptr);qint64 value=-1;if(sqlite3_step(statement)==SQLITE_ROW)value=sqlite3_column_int64(statement,0);sqlite3_finalize(statement);sqlite3_close(db);return value;}
int main(int argc,char** argv){QCoreApplication app(argc,argv);QTemporaryDir temp;REQUIRE(temp.isValid());using namespace pgn::wallet;
 const QString file=temp.path()+"/history.sqlite",genesis=hash(0);DifficultyHistoryStore store(file);
 const CoreEpoch owner{42,"original-birth",1};const auto utc=QDateTime::fromString("2026-10-13T12:00:00.123Z",Qt::ISODateWithMs);
 REQUIRE(!store.summary(genesis).available);REQUIRE(!store.find(genesis,genesis));REQUIRE(!QFileInfo::exists(file));
 REQUIRE(!store.record({},genesis,genesis,header(0,1.),utc).isEmpty());REQUIRE(!QFileInfo::exists(file));
 // Reverse backfill must not advertise completeness until genesis is reached.
 QElapsedTimer phase;phase.start();constexpr int length=5002;for(int i=length-1;i>0;--i)REQUIRE(store.record(owner,genesis,hash(i),header(i,i==7?QJsonValue():QJsonValue(double(i))),utc).isEmpty());
 std::cout<<"pending_header_ms="<<phase.elapsed()<<std::endl;phase.restart();
 ChainObservation anchor{owner,genesis,length-1,utc,false,hash(length-1)};
 REQUIRE(!store.activate(anchor,anchor.tipHash).isEmpty());REQUIRE(!store.summary(genesis).available);
 REQUIRE(store.record(owner,genesis,genesis,header(0,0.),utc).isEmpty());REQUIRE(store.activate(anchor,anchor.tipHash).isEmpty());
 std::cout<<"genesis_link_publish_ms="<<phase.elapsed()<<std::endl;
 auto summary=store.summary(genesis);REQUIRE(summary.available);REQUIRE(summary.height==length-1);REQUIRE(summary.points==length-1&&summary.missing==1);REQUIRE(summary.minimum==0.&&summary.maximum==double(length-1));REQUIRE(summary.observedUtc==utc);
 REQUIRE(count(file,"difficulty_headers")==length);REQUIRE(count(file,"difficulty_observations")==length);
 REQUIRE(store.record(owner,genesis,genesis,header(0,0.),utc).isEmpty());REQUIRE(count(file,"difficulty_observations")==length);
 auto conflict=header(0,2.);REQUIRE(!store.record(owner,genesis,genesis,conflict,utc.addMSecs(1)).isEmpty());REQUIRE(count(file,"difficulty_observations")==length);
 auto wrongParent=header(length,1.);wrongParent.insert("previousblockhash",genesis);REQUIRE(!store.record(owner,genesis,hash(length),wrongParent,utc).isEmpty());
 auto fork=header(8,42.);fork.insert("hash",hash(-8));REQUIRE(store.record(owner,genesis,hash(-8),fork,utc.addMSecs(1)).isEmpty());
 auto forkAnchor=anchor;forkAnchor.height=8;forkAnchor.tipHash=hash(-8);forkAnchor.observedUtc=utc.addMSecs(1);REQUIRE(store.activate(forkAnchor,forkAnchor.tipHash).isEmpty());
 summary=store.summary(genesis);REQUIRE(summary.height==8&&summary.points==8&&summary.missing==1&&summary.maximum==42.);REQUIRE(count(file,"difficulty_headers")==length+1);
 REQUIRE(!store.activate(anchor,anchor.tipHash).isEmpty());REQUIRE(store.summary(genesis).tipHash==forkAnchor.tipHash);
 auto unbound=forkAnchor;unbound.tipHash=hash(8);REQUIRE(!store.activate(unbound,forkAnchor.tipHash).isEmpty());
 REQUIRE(!store.waitsForDisk());
 DifficultyHistoryStore reopened(file);REQUIRE(reopened.summary(genesis).tipHash==forkAnchor.tipHash);REQUIRE(reopened.find(genesis,hash(length-1))->ancestryComplete);
 const auto unknownGenesis=hash(-1);auto unknownHeader=header(0,QJsonValue());unknownHeader.insert("hash",unknownGenesis);REQUIRE(store.record(owner,unknownGenesis,unknownGenesis,unknownHeader,utc).isEmpty());
 ChainObservation unknown{owner,unknownGenesis,0,utc,false,unknownGenesis};REQUIRE(store.activate(unknown,unknownGenesis).isEmpty());const auto absence=store.summary(unknownGenesis);REQUIRE(absence.available&&absence.points==0&&absence.missing==1&&!absence.minimum&&!absence.maximum);
 // PGN headers: the merit target is the difficulty. A null target is an absent value; the foreign "difficulty" field is never used in its place.
 {
  QTemporaryDir other;REQUIRE(other.isValid());DifficultyHistoryStore pgn(other.path()+"/pgn.sqlite");const auto chain=hash(1000);
  const auto block=[&](qint64 n,const QJsonValue& merit){
   QJsonObject result{{"hash",n?hash(1000+n):chain},{"height",n},{"difficulty",123.5},{"merit_target_q16",merit},{"time",1793550000+n*60},{"mediantime",1793549700+n*60}};
   if(n)result.insert("previousblockhash",n==1?chain:hash(1000+n-1));return result;
  };
  std::vector<DifficultyHistoryStore::Observation> batch{{block(0,QJsonValue()),utc}};
  for(int n=1;n<=300;++n)batch.push_back({block(n,28*65536+n),utc});
  phase.restart();REQUIRE(pgn.recordMany(owner,chain,batch).isEmpty());std::cout<<"batch_301_headers_ms="<<phase.elapsed()<<std::endl;
  // One transaction: a header that cannot be linked takes the whole batch back with it.
  auto orphan=block(302,28*65536);orphan.insert("previousblockhash",chain);
  REQUIRE(!pgn.recordMany(owner,chain,{{block(301,28*65536),utc},{orphan,utc}}).isEmpty());REQUIRE(!pgn.find(chain,hash(1301)));
  REQUIRE(!pgn.recordMany(owner,chain,{{block(301,0),utc}}).isEmpty());REQUIRE(!pgn.find(chain,hash(1301)));
  ChainObservation tip{owner,chain,300,utc,false,hash(1300)};REQUIRE(pgn.activate(tip,tip.tipHash).isEmpty());
  const auto pgnSummary=pgn.summary(chain);
  REQUIRE(pgnSummary.points==300&&pgnSummary.missing==1&&pgnSummary.minimum==28.+1./65536.&&pgnSummary.maximum==28.+300./65536.);
  const auto series=readDifficultySeries(pgn.file(),pgnSummary);
  REQUIRE(series.complete&&series.points.size()==301&&series.rowsRead==301&&!series.points[0].present()&&series.points[0].time==1793550000);
  REQUIRE(series.points[300].meritQ16==28*65536+300&&series.points[300].value==double(28*65536+300)/65536.&&series.points[300].time==1793550000+300*60&&series.points[300].medianTime==1793549700+300*60);
  // A new tip only reads the new blocks.
  REQUIRE(pgn.record(owner,chain,hash(1301),block(301,29*65536),utc.addSecs(1)).isEmpty());
  tip.height=301;tip.tipHash=hash(1301);tip.observedUtc=utc.addSecs(1);REQUIRE(pgn.activate(tip,tip.tipHash).isEmpty());
  const auto longer=readDifficultySeries(pgn.file(),pgn.summary(chain),{},&series);
  REQUIRE(longer.complete&&longer.incremental&&longer.rowsRead==1&&longer.points.size()==302&&longer.points[301].value==29.&&longer.points[150].meritQ16==series.points[150].meritQ16);
 }
 // The feed reads every header of a node once, then only what is new, and follows a branch change.
 {
  QTemporaryDir other;REQUIRE(other.isValid());DifficultyHistoryStore archive(other.path()+"/feed.sqlite");const auto chain=hash(5000);
  std::vector<QJsonObject> node;
  const auto grow=[&](int upTo,int branch){
   while(int(node.size())<=upTo){
    const int n=int(node.size());QJsonObject block{{"hash",n?hash(5000+n+branch):chain},{"height",n},{"merit_target_q16",29*65536+n},{"time",1793550000+n*60}};
    if(n)block.insert("previousblockhash",node.back().value("hash"));node.push_back(block);
   }
  };
  const auto tipOf=[&](int seconds){return ChainObservation{owner,chain,qint64(node.size())-1,utc.addSecs(seconds),false,node.back().value("hash").toString()};};
  int headerReads=0;
  DifficultyHistoryFeed feed(&archive,{
   [&](int height,auto done){if(height<0||height>=int(node.size()))done({},"No block at this height");else done(node[std::size_t(height)].value("hash").toString(),{});},
   [&](const ChainObservation&,const QString& wanted,auto done){
    ++headerReads;
    for(const auto& block:node)if(block.value("hash")==wanted){done(block,{},utc);return;}
    done({},"Unknown block",{});
   }});
  std::vector<DifficultySummary> published;QStringList errors;
  feed.onPublished=[&](const DifficultySummary& value){published.push_back(value);};feed.onError=[&](const QString& error){errors.append(error);};
  grow(300,0);feed.observe(tipOf(0));
  REQUIRE(errors.isEmpty()&&published.size()==1&&published[0].height==300&&published[0].points==301&&headerReads==301&&!feed.busy());
  feed.observe(tipOf(0));REQUIRE(headerReads==301&&published.size()==1);
  grow(302,0);feed.observe(tipOf(1));
  REQUIRE(errors.isEmpty()&&published.size()==2&&published[1].height==302&&headerReads==303);
  node.resize(301);grow(303,7);feed.observe(tipOf(2));
  REQUIRE(errors.isEmpty()&&published.size()==3&&published[2].height==303&&published[2].tipHash==node.back().value("hash").toString()&&headerReads==306);
  // A second session on the same archive publishes what is stored without reading the node again.
  DifficultyHistoryFeed second(&archive,{[&](int,auto done){done({},"must not be read");},[&](const ChainObservation&,const QString&,auto done){++headerReads;done({},"must not be read",{});}});
  int republished=0;second.onPublished=[&](const DifficultySummary& value){republished+=value.height==303;};second.observe(tipOf(2));
  REQUIRE(republished==1&&headerReads==306);
  // A read that fails publishes nothing and keeps the last complete history.
  grow(304,7);auto ahead=tipOf(3);ahead.height=305;ahead.tipHash=hash(9999);feed.observe(ahead);
  REQUIRE(errors.size()==1&&published.size()==3&&archive.summary(chain).height==303&&!feed.busy());
 }
 std::cout<<"PASS merit-target headers, one-transaction batches, in-memory series, header feed (first read, new blocks, branch change, failed read); 5002 reverse headers, exact zero/unknown, persistence, hash/parent linkage, immutable conflicts and fork retention; finite fixture only, no live Core/network claim\n";
}
