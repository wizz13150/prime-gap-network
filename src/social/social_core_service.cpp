#include "social/social_core_service.h"
#include "social/social_channels.h"
#include "social/social_governance.h"
#include "social/social_faces.h"
#include "social/social_link_preview.h"
#include "social/social_signing_contract.h"
#include "social/social_public_names.h"
#include "diagnostics/clock_watch.h"
#include <QElapsedTimer>
#include <QCryptographicHash>
#include <QCoreApplication>
#include <QThreadPool>
#include <QUuid>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QPointer>
#include <QRandomGenerator>
#include <QSaveFile>
#include <QTimer>
#include <QSet>
#include <algorithm>
#include <functional>
#include <vector>
#include <cstring>

namespace pgn::social {
namespace {
constexpr int OutboxBytes=2*1024*1024,RetainedOperations=128,VisibleRecords=1000,MarkRecords=4000;
constexpr qint64 ReactionEarlyMs=60*1000;   // a reaction is not older than the message it is put on, give or take two clocks that disagree: dating one before a ban or a rule does not bring it under later messages
constexpr qint64 PreviewLateMs=10*60*1000;   // a preview comes with its message, or minutes after: never days later, as a way to change the card
QString hash(const QByteArray& bytes){return QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex());}
QString nonce(){QByteArray b(32,Qt::Uninitialized);for(int i=0;i<32;i+=4){auto n=QRandomGenerator::system()->generate();memcpy(b.data()+i,&n,4);}return QString::fromLatin1(b.toHex());}
QByteArray envelope(const QByteArray& domain,const QJsonObject& object){return domain+'\n'+canonical(object);}
QJsonObject fields(const QByteArray& message){return QJsonDocument::fromJson(message.mid(message.indexOf('\n')+1)).object();}
bool requestId(const QString& s){return QRegularExpression("^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$").match(s).hasMatch();}
}
struct CoreSocialService::Impl {
 CoreSocialService* owner;CoreSocialContext context;CoreSocialCrypto crypto;CoreSocialRpc rpc;QString path;
 QTimer clock;bool running{},reading{},submitting{},ready{},outboxBad{},outboxRead{};quint64 epoch{};
 QString generation,error,historyNotice; qint64 cursor{};int peers{};
  PublicNames names;QElapsedTimer nameClock;bool nameReading{};quint64 nameLookup{};qint64 nextNames{};QString nameError;
 struct Record{QByteArray message;QString signature;QJsonObject object;qint64 observed{};};
 struct Operation{QString digest;QByteArray message;QString signature;bool local{},confirmed{};QByteArray receipt;QString receiptSignature;bool rejected{},posted{};};
 struct Waiting{SendRequest request;std::function<void(SendResult)> done;QPointer<QTimer> timer;};
 QMap<QString,Record> records;QMap<QString,Record> marks;QMap<QString,Operation> operations;   // marks: what travels beside the channels (reactions, previews), on a shelf of its own so that it never pushes a message out of memory
 // What travels beside a channel belongs to that channel.
 static bool beside(const QString& channel){return channel.startsWith(chatSidePrefix());}
 static QString roomOf(const QString& channel){return beside(channel)?channel.mid(chatSidePrefix().size()):channel;}
QMap<QString,QVector<Waiting>> waiting;
 QSet<QString> receipting;
 // ---- Roles, channels, sanctions, removed messages: signed decisions read from the relay like any message, kept on
 // disk, and resolved the same way by every Horizon (social_governance.h). Nothing here trusts the interface. ----
 struct Decision{QByteArray message;QString signature;bool verified{};int tries{};qint64 retryAt{};};
 QMap<QString,Decision> decisions;QMap<QString,gov::Event> rulings;std::shared_ptr<const gov::State> governance;
 QString decisionsPath;QThreadPool worker;bool decisionsRead{},decisionsUnsaved{},decisionsDirty{},checkingSaved{},picturing{},resolving{},resolveAgain{};
 qint64 startedMs{},pictureDue{},pictureHold{},pictureTime{},recordsSincePicture{};int savedChecked{};
 using SavedRows=QVector<QPair<QByteArray,QString>>;
 struct Saved{SavedRows rows;QSet<QString> owners;QHash<QString,QString> groups;};
 // Nothing long runs on the interface's thread (Alex, 22 Dec 2026: a loading time is allowed, a frozen screen is
 // not). Files and the computing of rights go to one worker, in order; the answer comes back on this thread.
 // current: false when the connection changed meanwhile.
 template<class Work,class Then> void aside(Work work,Then then){
  const QPointer<CoreSocialService> weak(owner);const auto e=epoch;
  worker.start([weak,e,work=std::move(work),then=std::move(then)]()mutable{
   auto result=std::make_shared<std::decay_t<decltype(work())>>(work());
   if(auto* app=QCoreApplication::instance())QMetaObject::invokeMethod(app,[weak,e,result,then]()mutable{if(weak)then(*weak->impl_,std::move(*result),weak->impl_->running&&weak->impl_->epoch==e);},Qt::QueuedConnection);
  });
 }
 // ---- Profile pictures. Each member's latest one, as their identity signed it; kept on this computer so that a
 // picture travels when it changes, not each time Horizon starts. ----
 struct FaceParts{qint64 time{};int count{};QMap<int,QByteArray> chunks;};
 QHash<QString,Face> faces;                 // member -> picture; an empty one says "removed", so an older one stays away
 QHash<QString,QString> faceIds;            // member -> the id of that picture
 QHash<QString,FaceParts> faceParts;        // "member/id" -> the pieces received so far
 std::shared_ptr<const QHash<QString,Face>> facesShown=std::make_shared<const QHash<QString,Face>>();
 QString facesPath;bool facesRead{},faceSending{};
 // A picture received from the node is neither shown nor written on the disk before the rules that may take it down
 // are known: the node is read from the oldest message on, fifty at a time, and the rules are computed again at the
 // end of each page only, so a picture arrived before the decision that removes it (a Horizon that starts, a new
 // computer). It waits here, apart, until nothing is left to read and every decision read has been judged.
 // Meanwhile the member's last judged picture stays as it is, shown and on the disk: there is never an empty moment
 // between two pictures, and only a decision takes the older one away (purgeFaces, at each computation of the rules).
 struct WaitingFace{qint64 time{};QByteArray jpeg;QString id;};
 QHash<QString,WaitingFace> facesWaiting;bool behind{true};   // behind: the node said it has more pages to give
 bool settled()const{return !reading&&!behind&&!decisionsDirty&&!resolving&&!resolveAgain&&decisionsRead&&!pendingSaved();}
 // Every waiting picture is judged with the rules now known: it takes the place of the older one, or, taken down,
 // only its date is kept (so that it is never fetched again) and its bytes are forgotten.
 void settleFaces(){
  if(facesWaiting.isEmpty()||!settled())return;
  const auto waiting=std::move(facesWaiting);facesWaiting.clear();
  for(auto it=waiting.cbegin();it!=waiting.cend();++it){
   const auto known=faces.constFind(it.key());if(known!=faces.cend()&&known->time>=it->time)continue;
   faces.insert(it.key(),{it->time,governance->faceShown(it.key(),it->time)?it->jpeg:QByteArray{}});faceIds.insert(it.key(),it->id);}
  purgeFaces();facesChanged();
 }
 // Messages read since my own picture was published: what tells when it is about to leave the relays.
 int faceRecords{},faceResend{900};
 QSet<QString> faceSeen;                    // pictures' messages whose signature was checked already
 static constexpr int MaxFaces=1000,MaxFaceParts=200;
 void facesChanged(bool save=true){
  while(faces.size()>MaxFaces){auto oldest=faces.end();for(auto it=faces.begin();it!=faces.end();++it)if(it.key()!=context.identity.subject&&(oldest==faces.end()||it->time<oldest->time))oldest=it;
   if(oldest==faces.end())break;faceIds.remove(oldest.key());faces.erase(oldest);}
  auto shown=std::make_shared<QHash<QString,Face>>(faces);
  facesShown=std::move(shown);changed();if(save)saveFaces();
 }
 // A picture a moderator took down, or a banned member's, is not only hidden: its bytes are deleted from this
 // computer, memory and disk (Alex, 23 Dec 2026). Its date stays, so that the same picture is never fetched again.
 bool purgeFaces(){
  bool any=false;
  for(auto it=faces.begin();it!=faces.end();++it)if(!it->jpeg.isEmpty()&&!governance->faceShown(it.key(),it->time)){it->jpeg.clear();any=true;}
  for(auto it=faceParts.begin();it!=faceParts.end();){if(!governance->faceShown(it.key().section('/',0,0),it->time))it=faceParts.erase(it);else ++it;}
  return any;
 }
 // A message of the pictures' channel whose signature was checked.
 void admitFace(const QJsonObject& body){
  const auto who=body.value("sender_script").toString();const auto time=body.value("created_ms").toInteger();
  const auto part=faces::decode(QString::fromUtf8(QByteArray::fromBase64(body.value("bbcode_b64").toString().toLatin1())));
  if(!part||!gov::memberText(who))return;
  if(part->count>0&&!governance->faceShown(who,time))return;   // taken down, or banned: not even kept in pieces
  const auto known=faces.constFind(who);const auto waits=facesWaiting.constFind(who);
  if(faceIds.value(who)==part->id||(known!=faces.cend()&&known->time>=time))return;   // held already, or older than what is held
  if(waits!=facesWaiting.cend()&&(waits->id==part->id||waits->time>=time))return;      // the same, for the one that waits
  // "No picture any more", said by the member: nothing to wait for, hiding is always allowed.
  if(part->count==0){if(who==context.identity.subject)faceRecords=0;faces.insert(who,{time,{}});faceIds.insert(who,part->id);facesWaiting.remove(who);facesChanged();return;}
  const auto key=who+"/"+part->id;
  if(!faceParts.contains(key)&&faceParts.size()>=MaxFaceParts){auto oldest=faceParts.begin();for(auto it=faceParts.begin();it!=faceParts.end();++it)if(it->time<oldest->time)oldest=it;faceParts.erase(oldest);}
  auto& held=faceParts[key];if(held.count==0)held.count=part->count;
  if(held.count!=part->count){faceParts.remove(key);return;}   // pieces that disagree make no picture
  held.time=qMax(held.time,time);held.chunks.insert(part->index,part->chunk);
  if(held.chunks.size()<held.count)return;
  QVector<QByteArray> chunks;for(const auto& chunk:held.chunks)chunks<<chunk;const auto when=held.time;const auto id=part->id;faceParts.remove(key);
  // Decoding a stranger's image is never done on the interface's thread.
  aside([chunks]{const auto bytes=faces::join(chunks);return faces::checked(bytes).isNull()?QByteArray{}:bytes;},
        [who,when,id](Impl& p,QByteArray bytes,bool current){
   if(!current||bytes.isEmpty()||!p.governance->faceShown(who,when))return;const auto known=p.faces.constFind(who);
   if(known!=p.faces.cend()&&known->time>=when)return;
   if(who==p.context.identity.subject)p.faceRecords=0;   // mine, from another computer of this identity or sent again
   if(!p.settled()){   // judged once the rules are known (settleFaces); what is shown and written does not move
    const auto waits=p.facesWaiting.constFind(who);
    if(waits!=p.facesWaiting.cend()?waits->time>=when:p.facesWaiting.size()>=MaxFaces)return;
    p.facesWaiting.insert(who,{when,bytes,id});return;}
   p.settleFaces();   // whatever still waited is judged first, in its order
   if(const auto now=p.faces.constFind(who);now!=p.faces.cend()&&now->time>=when)return;
   p.faces.insert(who,{when,bytes});p.faceIds.insert(who,id);p.facesChanged();});
 }
 void saveFaces(){
  if(facesPath.isEmpty()||!facesRead)return;   // never write over a file that was not read yet
  // (A picture that still waits for the rules is not in this table: taken down, it is never written on this disk.)
  worker.start([file=facesPath,genesis=context.identity.genesis,all=faces,ids=faceIds]{
   QJsonArray list;for(auto it=all.cbegin();it!=all.cend();++it)list.append(QJsonObject{{"m",it.key()},{"t",double(it->time)},{"id",ids.value(it.key())},{"d",QString::fromLatin1(it->jpeg.toBase64())}});
   const auto bytes=QJsonDocument(QJsonObject{{"schema",1},{"genesis",genesis},{"pictures",list}}).toJson(QJsonDocument::Compact);
   QDir().mkpath(QFileInfo(file).absolutePath());QSaveFile f(file);if(f.open(QIODevice::WriteOnly)&&f.write(bytes)==bytes.size())f.commit();
  });
 }
 struct SavedFaces{QHash<QString,Face> all;QHash<QString,QString> ids;};
 void readFaces(){
  facesRead=false;
  if(facesPath.isEmpty()){facesRead=true;return;}
  aside([file=facesPath,genesis=context.identity.genesis]{
   SavedFaces saved;QFile f(file);
   if(!f.open(QIODevice::ReadOnly)||f.size()>32*1024*1024)return saved;
   const auto root=QJsonDocument::fromJson(f.readAll()).object();
   if(root.value("schema").toInt()!=1||root.value("genesis").toString()!=genesis)return saved;
   for(const auto entry:root.value("pictures").toArray()){
    if(saved.all.size()>=MaxFaces)break;const auto o=entry.toObject();const auto who=o.value("m").toString(),id=o.value("id").toString();
    const auto bytes=QByteArray::fromBase64(o.value("d").toString().toLatin1());const auto time=qint64(o.value("t").toDouble());
    // The disk is checked like the network: only a picture of the expected shape is ever decoded.
    if(!gov::memberText(who)||!faces::pictureId(id)||time<=0||(!bytes.isEmpty()&&faces::checked(bytes).isNull()))continue;
    saved.all.insert(who,{time,bytes});saved.ids.insert(who,id);}
   return saved;
  },[](Impl& p,SavedFaces saved,bool current){
   if(!current)return;
   for(auto it=saved.all.cbegin();it!=saved.all.cend();++it){const auto known=p.faces.constFind(it.key());if(known!=p.faces.cend()&&known->time>=it->time)continue;p.faces.insert(it.key(),*it);p.faceIds.insert(it.key(),saved.ids.value(it.key()));}
   p.facesRead=true;p.facesChanged(p.purgeFaces());
  });
 }
 // The member's own picture, from a file of theirs or removed.
 void setFace(FaceRequest request,std::function<void(FaceResult)> done){
  const auto answer=[done,request](bool ok,QString why,std::shared_ptr<const QHash<QString,Face>> faces={}){done({request.identity,request.requestId,ok,std::move(why),std::move(faces)});};
  if(!running||!ready||!validContext()||outboxBad||request.identity!=context.identity||!requestId(request.requestId)){answer(false,"The chat is not connected yet.");return;}
  if(!facesRead){answer(false,"The pictures kept on this computer are still being read. Try again in a moment.");return;}
  if(faceSending){answer(false,"A picture is already being sent.");return;}
  faceSending=true;
  // The file is read, cut and reduced away from the interface.
    aside([file=request.file,remove=request.remove,prepared=request.prepared]{
   QString error;
   if(remove)return qMakePair(QByteArray{},error);
   if(!prepared.isEmpty()){
    if(faces::checked(prepared).isNull())return qMakePair(QByteArray{},QString("This picture could not be prepared."));
    return qMakePair(prepared,error);
   }
   return qMakePair(faces::prepare(file,&error),error);
  },
        [answer,request](Impl& p,QPair<QByteArray,QString> made,bool current){
   if(!current){p.faceSending=false;answer(false,"The chat connection changed.");return;}
   if(!request.remove&&made.first.isEmpty()){p.faceSending=false;answer(false,made.second);return;}
   p.publishFace(made.first,request.requestId,[answer,weak=QPointer<CoreSocialService>(p.owner)](bool ok,QString error){answer(ok,std::move(error),ok&&weak?weak->impl_->facesShown:nullptr);});});
 }
 void publishFace(const QByteArray& jpeg,const QString& request,std::function<void(bool,QString)> done){
  const auto id=QString("%1").arg(QRandomGenerator::global()->generate64(),16,16,QChar('0'));
  const auto texts=faces::encode(jpeg,id);
  if(texts.isEmpty()){faceSending=false;done(false,"This picture is too large.");return;}
  sendFacePart(texts,0,request,jpeg,id,QDateTime::currentMSecsSinceEpoch(),std::move(done));
 }
 void sendFacePart(QStringList texts,int index,QString requestId,QByteArray jpeg,QString id,qint64 at,std::function<void(bool,QString)> done){
  if(index>=texts.size()){   // shown here at once; the other computers of this identity receive it from the relays
   faceSending=false;faces.insert(context.identity.subject,{at,jpeg});faceIds.insert(context.identity.subject,id);faceRecords=0;facesChanged();done(true,{});return;}
  SendRequest request{context.identity,faces::channelId(),index==0?requestId:QUuid::createUuid().toString(QUuid::WithoutBraces),texts[index],{}};
  const auto settled=std::make_shared<bool>(false);const QPointer<CoreSocialService> weak(owner);const auto e=epoch;
  send(request,[=](SendResult result){
   if(*settled||result.outcome==SendOutcome::Waiting)return;*settled=true;
   if(!weak||!weak->impl_->running||weak->impl_->epoch!=e){done(false,"The chat connection changed.");return;}
   auto& p=*weak->impl_;
   if(result.outcome==SendOutcome::Accepted||result.outcome==SendOutcome::Posted)p.sendFacePart(texts,index+1,requestId,jpeg,id,at+1,done);
   else{p.faceSending=false;done(false,result.reason.isEmpty()?QString("The picture could not be sent."):result.reason);}
  },true,at);
 }
 // The relays keep the last 2000 messages only, and a Horizon that starts reads the latest of them. When about a
 // thousand messages have passed since my picture was published, it is sent once more, so that a newcomer still
 // receives it. Nothing else makes a picture travel again: every Horizon reads the pictures from its own disk.
 void maybeFace(){
  if(!ready||!facesRead||faceSending||outboxBad||faceRecords<faceResend)return;
  const auto mine=faces.constFind(context.identity.subject);
  if(mine==faces.cend()){faceRecords=0;return;}   // never chose one: nothing to say
  faceSending=true;faceRecords=0;
  publishFace(mine->jpeg,QUuid::createUuid().toString(QUuid::WithoutBraces),[](bool,QString){});
 }
 // My votes about an owner must stay readable by a Horizon that starts: the relays keep the last 2000 messages,
 // so each vote is signed again, as it stands, once about 1200 messages have passed since it was sent.
 qint64 voteTime{};int voteRecords{};bool voting{};
 void maybeVotes(){
  if(!ready||voting||resolving||decisionsDirty||!decisionsRead||pendingSaved()||outboxBad||voteTime==0||voteRecords<1200)return;
  QJsonArray again;const auto now=QDateTime::currentMSecsSinceEpoch();
  // A withdrawn vote is signed again too: it must stay the latest word wherever the older vote is still read.
  for(const auto& word:governance->words)if(word.by==context.identity.subject)again.append(word.standing?gov::ops::oust(word.target,word.from):gov::ops::unoust(word.target));
  // And which other computers are mine, for the same reason.
  for(const auto& word:governance->links)if(word.by==context.identity.subject)again.append(word.standing?gov::ops::same(word.other):gov::ops::notSame(word.other));
  voteRecords=0;if(again.isEmpty())return;
  voting=true;const QPointer<CoreSocialService> weak(owner);
  publish({again},0,QUuid::createUuid().toString(QUuid::WithoutBraces),{},0,0,qMax(now,governance->latest+1),[weak](bool,QString){if(weak)weak->impl_->voting=false;});
 }
 // Who the owners are now: the codes written in Horizon, and those the chain lists for the owner miners.
 QSet<QString> owners;
 // Which owner each of these codes speaks for (the miner's code that never changes). Two owners out of three set
 // the third aside by naming the miner, so that renewing a chat code escapes nothing.
 QHash<QString,QString> ownerGroups;
 // The owners are miners; the chain says which chat codes speak for each of them today. A renewed code leaves the
 // list, so a stolen copy of the old one decides nothing any more. While the registry cannot say, or does not know
 // these miners (a chain started again), what was known last is kept: the chat is never left without its owners.
 void followOwnerMiners(){
  if(context.ownerMiners.isEmpty())return;
  auto next=context.owners;QHash<QString,QString> groups;
  for(const auto& miner:context.ownerMiners){
   const auto codes=names.codesOfMiners(context.identity,{miner});
   if(!codes)return;                       // the registry cannot say now
   for(const auto& code:*codes){next.insert(code);groups.insert(code,miner);}}
  seek.wanted=false;ownersAre(std::move(next),std::move(groups));
 }
 // The codes written in Horizon for an owner miner. They count once the chain has named the owners, never before: with
 // one owner known out of three, the decisions of the two others would be read as a stranger's.
 void addOwnerCodes(QSet<QString>& next,QHash<QString,QString>& groups)const{
  for(auto it=context.ownerCodes.cbegin();it!=context.ownerCodes.cend();++it)
   if(context.ownerMiners.contains(it.value())){next.insert(it.key());groups.insert(it.key(),it.value());}
 }
 void ownersAre(QSet<QString> next,QHash<QString,QString> groups){
  if(groups.isEmpty())return;
  addOwnerCodes(next,groups);
  if(next==owners&&groups==ownerGroups)return;
  owners=std::move(next);ownerGroups=std::move(groups);if(owner->diagnostic)owner->diagnostic(QString("Chat owners: %1 codes named by the chain").arg(owners.size()));
  saveDecisions();resolveDecisions();
 }
 QVector<gov::Event> knownRulings()const{QVector<gov::Event> out;out.reserve(rulings.size());for(const auto& e:rulings)out<<e;return out;}
 bool pendingSaved()const{for(const auto& row:decisions)if(!row.verified&&row.tries<5)return true;return false;}
 // The state is computed again from everything known, away from the interface; one computation at a time.
 // judged: what this computation has read. A decision that arrives while it runs is not in its answer; it is read
 // by the next one, and nothing is concluded about it meanwhile.
 QSet<QString> judged;
 void resolveDecisions(){
  if(resolving){resolveAgain=true;return;}
  resolving=true;judged=QSet<QString>(rulings.keyBegin(),rulings.keyEnd());
  aside([events=knownRulings(),owners=owners,groups=ownerGroups,proofs=newsRulings]{
   auto state=gov::resolve(events,owners,groups,true);
   QVector<gov::Event> archive;archive.reserve(proofs.size());for(const auto& proof:proofs)archive.append(proof);
   gov::extendNewsHistory(state,archive,owners,groups);gov::extendNewsOwnerHistory(state,archive,owners,groups);
   return std::make_shared<const gov::State>(std::move(state));},
        [](Impl& p,std::shared_ptr<const gov::State> state,bool current){if(current)p.resolved(std::move(state));});
 }
 void resolved(std::shared_ptr<const gov::State> state){
  resolving=false;
  const bool newPicture=state->snapshotId!=governance->snapshotId||state->snapshotAt!=governance->snapshotAt;
  // An owner's picture replaces what came before it: the older decisions are forgotten, here and on disk.
  // Votes about an owner are the exception: no single owner's picture speaks for the others, so the votes standing
  // now are kept whatever their age (a handful at most: one word of each owner about each other owner).
  QSet<QString> standing;qint64 firstVote=0;
  // The latest word of each owner about each other owner, a withdrawn vote included: were the withdrawal forgotten,
  // the older vote, received again from a relay or a file, would count once more.
  for(const auto& word:state->words){standing.insert(word.event);if(word.by==context.identity.subject&&(firstVote==0||word.time<firstVote))firstVote=word.time;}
  // So does what each code says of the other computers of its person: no picture speaks for them. (Unlike a vote, it
  // gives way when the memory is full: anyone may sign some.)
  QSet<QString> links;
  for(const auto& word:state->links){links.insert(word.event);if(word.by==context.identity.subject&&(firstVote==0||word.time<firstVote))firstVote=word.time;}
  if(firstVote!=voteTime){voteTime=firstVote;voteRecords=0;}
  qint64 seen=0;
  for(auto it=rulings.begin();it!=rulings.end();){
   const bool part=it->snapParts>0&&state->snapshotAt>0&&it->snapAt==state->snapshotAt&&it->snapId==state->snapshotId&&state->owners.contains(it->author);
   if(part)seen=qMax(seen,it->time);
   // (A vote that arrived during the computation is not among its standing votes yet: it is not "old", it is unread.)
   const bool old=judged.contains(it.key())&&state->snapshotAt>0&&!part&&(it->snapParts>0?it->snapAt<state->snapshotAt:it->time<=state->snapshotAt)&&!standing.contains(it.key())&&!links.contains(it.key());
   if(old){decisions.remove(it.key());it=rulings.erase(it);}else ++it;}
  // Memory is bounded. What a member without any right signed leaves first: nobody pushes the decisions that
  // count out of it by signing many that do not.
  while(rulings.size()>gov::MaxEvents){auto oldest=rulings.end(),idle=rulings.end();
   for(auto it=rulings.begin();it!=rulings.end();++it){
    if(standing.contains(it.key())||!judged.contains(it.key()))continue;
    if(oldest==rulings.end()||it->time<oldest->time)oldest=it;
    if(!state->owner(it->author)&&!state->formers.contains(it->author)&&!state->levels.contains(it->author)&&(idle==rulings.end()||it->time<idle->time))idle=it;}
   const auto gone=idle!=rulings.end()?idle:oldest;if(gone==rulings.end())break;decisions.remove(gone.key());rulings.erase(gone);}
  if(newPicture)recordsSincePicture=0;
  pictureTime=seen;governance=std::move(state);newsDirty=true;saveDecisions();
  if(facesRead&&purgeFaces())facesChanged();
  purgeArchive();
  changed();
  if(resolveAgain){resolveAgain=false;resolveDecisions();}
  settleFaces();
 }
 // A message of the decisions' channel whose signature was checked. True when it adds to what is known.
 bool admitDecision(const QByteArray& message,const QString& signature,const QJsonObject& body){
  const auto id=body.value("event_id").toString();
  if(rulings.contains(id))return false;
  const auto event=gov::decode(id,body.value("sender_script").toString(),body.value("created_ms").toInteger(),QString::fromUtf8(QByteArray::fromBase64(body.value("bbcode_b64").toString().toLatin1())));
  if(event&&archiveNewsRuling(*event,message,signature,body)&&governance->snapshotAt>0)decisionsDirty=true;
  // Not a decision this version reads, a picture not signed by an owner, or something the current picture already replaced.
  // (A picture signed by a code that is not an owner today is kept: its author may be one whose code was renewed
  //  and whose heir has spoken; the rules decide.)
  // A vote about an owner is read whatever its age; the rules keep the latest word of each owner and drop the rest.
  if(!event
     ||(!(gov::carriesVote(*event)&&owners.contains(event->author))&&!gov::carriesLink(*event)&&(event->snapParts>0?event->snapAt<governance->snapshotAt:event->time<=governance->snapshotAt))){decisions.remove(id);return false;}
  rulings.insert(id,*event);decisions.insert(id,{message,signature,true});return true;
 }
 void saveDecisions(){
  if(decisionsPath.isEmpty())return;
  if(!decisionsRead){decisionsUnsaved=true;return;}   // never write over a file that was not read yet: written once it is
  QJsonArray named;QJsonObject grouped;if(!context.ownerMiners.isEmpty()){for(const auto& code:owners)named.append(code);for(auto it=ownerGroups.cbegin();it!=ownerGroups.cend();++it)grouped.insert(it.key(),*it);}
  worker.start([file=decisionsPath,genesis=context.identity.genesis,rows=decisions,named,grouped]{
   QJsonArray list;for(const auto& row:rows)list.append(QJsonObject{{"message",QString::fromUtf8(row.message)},{"signature",row.signature}});
   const auto bytes=QJsonDocument(QJsonObject{{"schema",1},{"genesis",genesis},{"decisions",list},{"owners",named},{"owner_miners",grouped}}).toJson(QJsonDocument::Compact);
   QDir().mkpath(QFileInfo(file).absolutePath());QSaveFile f(file);if(f.open(QIODevice::WriteOnly)&&f.write(bytes)==bytes.size())f.commit();
  });
 }
 void readDecisions(){
  if(decisionsPath.isEmpty()){decisionsRead=true;return;}
  aside([file=decisionsPath,genesis=context.identity.genesis,now=QDateTime::currentMSecsSinceEpoch()]{
   Saved saved;auto& rows=saved.rows;QFile f(file);
   if(!f.open(QIODevice::ReadOnly)||f.size()>48*1024*1024)return saved;
   const auto root=QJsonDocument::fromJson(f.readAll()).object();
   if(root.value("schema").toInt()!=1||root.value("genesis").toString()!=genesis)return saved;
   for(const auto code:root.value("owners").toArray())if(saved.owners.size()<64&&gov::memberText(code.toString()))saved.owners.insert(code.toString());
   {const auto grouped=root.value("owner_miners").toObject();for(auto it=grouped.constBegin();it!=grouped.constEnd();++it)if(saved.owners.contains(it.key())&&gov::memberText(it.value().toString()))saved.groups.insert(it.key(),it.value().toString());}
   for(const auto entry:root.value("decisions").toArray()){
    if(rows.size()>=gov::MaxEvents)break;
    const auto message=entry.toObject().value("message").toString().toUtf8();const auto signature=entry.toObject().value("signature").toString();const auto body=fields(message);
    // Kept only what has the exact shape of a signed message of the decisions' channel; its signature is checked next.
    if(message.startsWith("PGN/SOCIAL/EVENT/1\n")&&body.value("channel").toString()==gov::channelId()&&!signature.isEmpty()&&signature.size()<=512
       &&signingRequestError({genesis,body.value("sender_script").toString(),body.value("signing_address").toString()},message,now,EnvelopeUse::StoredVerification).isEmpty())rows.append({message,signature});
   }
   return saved;
  },[](Impl& p,Saved saved,bool current){
   if(!current)return;const auto& rows=saved.rows;
   // Until the chain speaks again, the owner miners' codes are those it named last time.
   if(!p.context.ownerMiners.isEmpty()&&!saved.owners.isEmpty()&&p.owners==p.context.owners){
    // Only the miners written in this Horizon are owners: a file cannot name another one.
    for(const auto& code:saved.owners){const auto miner=saved.groups.value(code);if(!p.context.ownerMiners.contains(miner))continue;p.owners.insert(code);p.ownerGroups.insert(code,miner);}
    p.resolveDecisions();}
   for(const auto& row:rows){const auto id=fields(row.first).value("event_id").toString();if(!p.decisions.contains(id))p.decisions.insert(id,{row.first,row.second,false});}
   p.decisionsRead=true;if(p.decisionsUnsaved){p.decisionsUnsaved=false;p.saveDecisions();}   // what arrived while the file was being read
   p.checkSavedDecision();
  });
 }
 // What the disk says is checked like what the relay says: its signature goes to the wallet, one at a time.
 void checkSavedDecision(){
  if(checkingSaved||!running||!decisionsRead)return;
  const auto now=QDateTime::currentMSecsSinceEpoch();
  auto next=decisions.end();for(auto it=decisions.begin();it!=decisions.end();++it)if(!it->verified&&it->tries<5&&it->retryAt<=now){next=it;break;}
  if(next==decisions.end()){if(decisionsDirty){decisionsDirty=false;resolveDecisions();}return;}
  checkingSaved=true;const auto id=next.key();const auto message=next->message;const auto signature=next->signature;const auto body=fields(message);
  const QPointer<CoreSocialService> weak(owner);const auto e=epoch;
  crypto.verify(body.value("sender_script").toString(),message,signature,[weak,e,id,message,signature,body](bool valid,QString){
   if(!weak||!weak->impl_->running||weak->impl_->epoch!=e)return;auto& p=*weak->impl_;p.checkingSaved=false;
   const auto row=p.decisions.find(id);
   if(row!=p.decisions.end()&&!row->verified){
    if(valid){if(p.admitDecision(message,signature,body))p.decisionsDirty=true;}
    else{++row->tries;row->retryAt=QDateTime::currentMSecsSinceEpoch()+30000;}}   // the wallet may only be busy: asked again later, never trusted unchecked
   if(++p.savedChecked%64==0&&p.decisionsDirty){p.decisionsDirty=false;p.resolveDecisions();}   // a long file shows as it is read
   QTimer::singleShot(0,weak,[weak,e]{if(weak&&weak->impl_->running&&weak->impl_->epoch==e)weak->impl_->checkSavedDecision();});
  });
 }
 // What has to be signed for `wanted`: what must be taken over first, then `wanted`; or why this identity may not
 // decide it, judged as every Horizon will judge it. Computed on the worker.
 struct Decided{QString refusal;QJsonArray all;QStringList lost;qint64 at{};};
 static Decided decide(const QVector<gov::Event>& known,const QSet<QString>& owners,const QHash<QString,QString>& groups,const QString& me,const QJsonArray& wanted,qint64 now){
  Decided out;
  if(wanted.isEmpty()||wanted.size()>gov::MaxOps){out.refusal="Nothing to decide.";return out;}
  for(const auto op:wanted)if(!op.isObject()||!gov::opError(op.toObject()).isEmpty()){out.refusal="This decision is not well formed.";return out;}
  const auto before=gov::resolve(known,owners,groups);
  out.at=qMax(now,before.latest+1);
  out.all=gov::preserving(known,owners,me,wanted,out.at,&out.lost,groups);for(const auto op:wanted)out.all.append(op);
  auto probe=known;const QString id(64,'f');probe.append(gov::Event{id,me,out.at,out.all});
  const auto after=gov::resolve(probe,owners,groups);
  for(const auto op:out.all){
   if(gov::isLink(op.toObject())){   // it governs nothing, so nothing is replayed: it holds when it is this code's latest word
    out.refusal=before.muted(me,out.at)?QString("You are timed out."):gov::refusal(before,me,op.toObject(),out.at);
    const auto* word=after.link(me,op.toObject().value("m").toString());
    if(out.refusal.isEmpty()&&word&&word->event==id)continue;
    if(out.refusal.isEmpty())out.refusal="This could not be recorded.";
    break;}
   const auto reg=after.regs.constFind(gov::opKey(op.toObject(),me));
   if(reg!=after.regs.cend()&&reg->event==id)continue;
   out.refusal=before.muted(me,out.at)?QString("You are timed out."):QString("You are not allowed to decide this.");
   for(const auto& line:after.log)if(line.event==id&&!line.applied){out.refusal=line.text.section(QStringLiteral(" \u2014 refused: "),1);break;}
   break;
  }
  return out;
 }
 // Signed messages of the decisions' channel, one after the other: the next leaves once this node has read the
 // previous one back.
 void publish(QVector<QJsonArray> pieces,int index,QString id,QString picture,int pictureParts,qint64 pictureAt,qint64 at,std::function<void(bool,QString)> done){
  if(index>=pieces.size()){done(true,{});return;}
  SendRequest request{context.identity,gov::channelId(),index==0?id:QUuid::createUuid().toString(QUuid::WithoutBraces),gov::encode(pieces[index],picture,pictureParts,index,pictureAt),{}};
  const auto settled=std::make_shared<bool>(false);const QPointer<CoreSocialService> weak(owner);const auto e=epoch;
  send(request,[=](SendResult result){
   if(*settled||result.outcome==SendOutcome::Waiting)return;*settled=true;
   if(!weak||!weak->impl_->running||weak->impl_->epoch!=e){done(false,"The chat connection changed.");return;}
   if(result.outcome==SendOutcome::Accepted||result.outcome==SendOutcome::Posted)weak->impl_->publish(pieces,index+1,id,picture,pictureParts,pictureAt,at+1,done);
   else done(false,result.reason.isEmpty()?QString("The decision could not be sent."):result.reason);
  },true,at);
 }
 void govern(GovernRequest request,std::function<void(GovernResult)> done){
  const auto answer=[done,request](bool ok,QString why,QStringList lost={}){done({request.identity,request.requestId,ok,std::move(why),std::move(lost)});};
  if(!running||!ready||!validContext()||outboxBad||request.identity!=context.identity||!requestId(request.requestId)){answer(false,"The chat is not connected yet.");return;}
  if(!decisionsRead||pendingSaved()){answer(false,"The chat's rules are still being read. Try again in a moment.");return;}
  aside([known=knownRulings(),owners=owners,groups=ownerGroups,me=context.identity.subject,wanted=request.decisions,now=QDateTime::currentMSecsSinceEpoch()]{return decide(known,owners,groups,me,wanted,now);},
        [answer,request](Impl& p,Decided decided,bool current){
   if(!current){answer(false,"The chat connection changed.");return;}
   if(!decided.refusal.isEmpty()){answer(false,decided.refusal,decided.lost);return;}
   if(request.preview){answer(true,{},decided.lost);return;}
   p.publish(gov::parts(decided.all),0,request.requestId,{},0,0,decided.at,[answer,lost=decided.lost](bool ok,QString why){answer(ok,std::move(why),lost);});
  });
 }
 // An owner's Horizon publishes the whole state from time to time: what a newcomer needs when the relays have
 // dropped the old decisions (they keep 2000 records), and what lets every Horizon forget them.
 // The picture says "this is the chat as of ten minutes ago": whatever was decided since then is read after it,
 // so a decision still travelling is not lost, and nobody can hold pictures back by deciding without pause.
 void maybePicture(){
  const auto me=context.identity.subject;
  if(!ready||picturing||resolving||decisionsDirty||!decisionsRead||pendingSaved()||outboxBad||!owners.contains(me))return;
  const auto now=QDateTime::currentMSecsSinceEpoch();const auto& s=*governance;
  if(now<pictureHold||now-startedMs<15*60000){pictureDue=0;return;}   // let the history arrive first
  const qint64 age=now-s.snapshotAt,hour=3600000;
  const bool fresh=s.events>0&&(s.snapshotAt==0||age>=6*hour||(s.events>=200&&age>=hour));
  const bool leaving=s.snapshotAt>0&&recordsSincePicture>=1200;   // the relays are about to drop the picture itself
  // After an owner said which code was theirs, their picture closes the past: nothing dated before a picture is read
  // any more, so a stolen copy of the old code cannot slip in a decision dated "before the renewal".
  bool renewed=false;
  for(auto it=s.formers.cbegin();it!=s.formers.cend();++it){if(it->heir!=me)continue;
   const auto word=s.regs.constFind("heir/"+it.key());if(word!=s.regs.cend()&&word->time>s.snapshotAt&&word->time<=now-600000)renewed=true;}
  // The same after an owner was set aside: one of the two who voted closes the past with a picture.
  for(auto it=s.ousted.cbegin();it!=s.ousted.cend();++it)if(it->voters.contains(s.ownerOf(me))&&it->at>s.snapshotAt&&it->at<=now-600000)renewed=true;
  const auto at=qMax(s.snapshotAt+1,qMin(s.latest,now-600000));
  if((!fresh&&!leaving&&!renewed)||at>now-600000){pictureDue=0;return;}
  if(!pictureDue){pictureDue=now+qint64(QRandomGenerator::global()->bounded(5,600))*1000;return;}   // the owners do not all answer at once
  if(now<pictureDue)return;
  pictureDue=0;picturing=true;
  // The picture holds the chat exactly as it was at its date: computed from what was decided until then, and nothing
  // decided since. What came after is read after it by everyone, once, in its own place.
  aside([known=knownRulings(),owners=owners,groups=ownerGroups,at]{
   QVector<gov::Event> until;until.reserve(known.size());
   for(const auto& e:known)if(e.snapParts>0?e.snapAt<=at:e.time<=at)until.append(e);
   const auto then=gov::resolve(until,owners,groups);
   QVector<QJsonArray> pieces;
   for(int removals=gov::MaxPictureDeletions;;removals/=2){pieces=gov::parts(gov::pictureOps(then,at,removals));if(pieces.size()<=gov::MaxSnapshotParts||removals==0)break;}
   return pieces;
  },[now,at,state=governance](Impl& p,QVector<QJsonArray> pieces,bool current){
   if(!current||p.governance!=state){p.picturing=false;return;}
   if(pieces.isEmpty()||pieces.size()>gov::MaxSnapshotParts){p.picturing=false;p.pictureHold=now+3600000;return;}
   const QPointer<CoreSocialService> weak(p.owner);
   p.publish(pieces,0,QUuid::createUuid().toString(QUuid::WithoutBraces),"p"+QString::number(QRandomGenerator::global()->generate64(),16),pieces.size(),at,at,
             [weak](bool ok,QString){if(!weak)return;weak->impl_->picturing=false;if(!ok)weak->impl_->pictureHold=QDateTime::currentMSecsSinceEpoch()+600000;});
  });
 }
 Impl(CoreSocialService* o,CoreSocialContext c,CoreSocialCrypto k,CoreSocialRpc r,QString p):owner(o),context(std::move(c)),crypto(std::move(k)),rpc(std::move(r)),path(std::move(p)){
  clock.setInterval(2000);QObject::connect(&clock,&QTimer::timeout,owner,[this]{
   const auto before=newsClockGood;checkNewsClock();updateNews();if(before!=newsClockGood&&owner->changed)owner->changed();
   poll();retry();pollNames();checkSavedDecision();maybePicture();maybeVotes();maybeFace();});
  newsBoundary.setSingleShot(true);newsBoundary.setTimerType(Qt::PreciseTimer);
  QObject::connect(&newsBoundary,&QTimer::timeout,owner,[this]{checkNewsClock();changed();});
  worker.setMaxThreadCount(1);owners=context.owners;governance=std::make_shared<gov::State>(gov::resolve({},owners));
  decisionsPath=context.decisionsFile;   // empty: kept in memory only
  if(!decisionsPath.isEmpty()){facesPath=QFileInfo(decisionsPath).absolutePath()+"/chat-pictures.json";archivePath=QFileInfo(decisionsPath).absolutePath()+"/chat-history.jsonl";}
 }

 static constexpr qsizetype newsDiskLimit=64*1024*1024;
 news::Feed newsFeed;
 news::Book newsBook;
 QVector<news::Row> newsRows;
 QMap<QString,Record> newsProofs;
 QMap<QString,Record> newsRoleProofs;
 QMap<QString,gov::Event> newsRulings;
 QSet<QString> qualifiedNews;
 QHash<QString,std::function<void(QString)>> newsPending;
 std::function<void(QString)> newsRefreshing;
 diagnostics::ClockWatch newsClock{2000};
 QElapsedTimer newsSteady;
 QTimer newsBoundary;
 bool newsDirty{},newsLoaded{},newsSave{},newsDiskFailed{},newsClockGood{true},newsPeers{};
 int newsWrites{};

 QString newsPath()const{return decisionsPath.isEmpty()?QString{}:QFileInfo(decisionsPath).absolutePath()+"/news-proofs.json";}
 // A clock that jumps holds News back until it has been steady for a minute: what is signed bears the right hour, and
 // nobody has to reopen Horizon after the computer has set its clock right.
 void checkNewsClock(){
  for(const auto& event:newsClock.observe(diagnostics::readClocks()))if(event.first=="clock_changed"){newsClockGood=false;newsSteady.start();}
  if(!newsClockGood&&newsSteady.hasExpired(60000))newsClockGood=true;
 }
 news::Authority newsRankAt(const QString& actor,qint64 at)const{
  if(actor.isEmpty())return {};
  const auto& rules=*governance;
  if(const auto gaps=rules.newsOwnerGaps.constFind(actor);gaps!=rules.newsOwnerGaps.cend()){
   qint64 since=0;for(const auto& gap:*gaps){if(gap.since<=at&&at<gap.until)return {};if(gap.until<=at)since=qMax(since,gap.until);}
   return {3,since};
  }
  if(rules.owner(actor))return {3,0};
  const auto former=rules.formers.constFind(actor);
  if(former!=rules.formers.cend()&&at<=former->until&&rules.owner(former->heir))return {3,0};
  const auto ousted=rules.ousted.constFind(rules.ownerOf(actor));
  if(ousted!=rules.ousted.cend()&&at<ousted->from)return {3,0};
  const auto it=rules.newsRanks.constFind(actor);
  news::Authority authority;
  if(it==rules.newsRanks.cend())return authority;
  for(const auto& change:*it){
   if(change.at>at)break;
   if(!authority.rank||!change.rank)authority.since=change.at;
   authority.rank=change.rank;
  }
  if(rules.muted(actor,at)||rules.silencedAt(actor,at))authority.rank=0;
  return authority;
 }
 bool newsLost(const news::Row& row,qint64 until)const{
  if(row.author.isEmpty())return false;
  const auto at=qMin(until,row.content.end-1);
  if(at<row.published)return false;
  if(row.rank==3){
   const auto gaps=governance->newsOwnerGaps.constFind(row.author);
   if(gaps!=governance->newsOwnerGaps.cend())for(const auto& gap:*gaps)if(gap.since<=at&&gap.until>row.published)return true;
   return newsRankAt(row.author,at).rank!=3;
  }
  const auto it=governance->newsRanks.constFind(row.author);
  if(it==governance->newsRanks.cend())return true;
  for(const auto& change:*it)if(change.at>row.published&&change.at<=at&&!change.rank)return true;
  return false;
 }
 bool newsReady()const{return running&&ready&&newsPeers&&!behind&&decisionsRead&&!resolving&&!resolveAgain&&!decisionsDirty
  &&!governance->incomplete&&!pendingSaved()&&newsLoaded&&!newsDiskFailed&&newsClockGood;}
 news::View readNews()const{
  const auto now=QDateTime::currentMSecsSinceEpoch();const auto actor=context.identity.subject;
  news::View view;view.rank=governance->newsRank(actor);view.rows=newsRows;
  for(auto& row:view.rows){row.removed=row.removed||newsLost(row,now);row.name=displayName(row.author);row.removalRank=governance->newsRank(row.author);}
  view.writable=view.rank&&newsReady()&&!newsDiskFailed&&!governance->muted(actor,now)&&bool(crypto.sign)&&bool(rpc);
  if(!newsClockGood)view.reason="The clock of this computer has just changed. News opens again once it has been steady for a minute.";
  else if(newsDiskFailed)view.reason="The signed News history could not be saved.";
  else if(!view.rank)view.reason="Your role may no longer post news.";
  else if(governance->muted(actor,now))view.reason="You are timed out.";
  else if(ready&&!newsPeers)view.reason="Offline · Waiting for a Social peer. Your draft is kept here.";
  else if(!view.writable)view.reason="Waiting for verified Social history. Your draft is kept here.";
  return view;
 }
 void finishNews(const QString& id,QString failure){
  auto done=newsPending.take(id);if(done)done(std::move(failure));
 }
 void finishNewsRefresh(QString failure={}){
  if(auto done=std::exchange(newsRefreshing,{}))done(std::move(failure));
 }
 void updateNews(){
  const auto now=QDateTime::currentMSecsSinceEpoch();
  if(newsDirty&&!resolving&&!resolveAgain&&!decisionsDirty){
   newsDirty=false;qualifiedNews.clear();
   newsRows=newsBook.resolve([this](const QString& actor,qint64 at){return newsRankAt(actor,at);},
      [this](const news::Row& row,qint64 at){return newsLost(row,at);},&qualifiedNews);
  }
  if(newsReady())saveNews();
  auto rows=newsRows;
  for(auto& row:rows){row.removed=row.removed||newsLost(row,now);row.name=displayName(row.author);}
  newsBoundary.stop();
  if(newsReady()){
   newsFeed.update(news::active(rows,now));
   qint64 next=std::numeric_limits<qint64>::max();
   for(const auto& row:rows)if(row.open(now))next=qMin(next,row.content.start>now?row.content.start:row.content.end);
   if(next-now<=std::numeric_limits<int>::max())newsBoundary.start(int(next-now));
  }else newsFeed.update({});
  if(newsReady()&&!newsSave&&!newsWrites&&!newsDiskFailed){
   for(const auto& row:rows)if(newsPending.contains(row.proof))finishNews(row.proof,{});
  }
  if(newsRefreshing&&!reading&&!behind&&!resolving&&!resolveAgain&&!decisionsDirty&&ready)finishNewsRefresh();
 }
 bool admitNews(const QByteArray& message,const QString& signature,const QJsonObject& body,qint64 observed){
  if(!body.value("parents").toArray().isEmpty())return false;
  const auto payload=QByteArray::fromBase64(body.value("bbcode_b64").toString().toLatin1());
  const auto object=QJsonDocument::fromJson(payload).object();
  if(canonical(object)!=payload)return false;
  auto event=news::decode(object,body);
  if(!event||newsProofs.contains(event->proof))return false;
  event->observed=observed;
  newsProofs.insert(event->proof,{message,signature,body,event->observed});newsBook.add(*event);newsDirty=true;return true;
 }
 bool archiveNewsRuling(const gov::Event& event,const QByteArray& message,const QString& signature,const QJsonObject& body){
  if(newsRulings.contains(event.id))return false;
  newsRulings.insert(event.id,event);newsRoleProofs.insert(event.id,{message,signature,body});newsSave=true;return true;
 }
 void saveNews(){
  if(!newsSave||!newsLoaded||newsDiskFailed||qualifiedNews.isEmpty()||newsWrites)return;
  const auto file=newsPath();newsSave=false;if(file.isEmpty())return;
  QVector<Record> copies;copies.reserve(qualifiedNews.size()+newsRoleProofs.size());
  for(auto it=newsProofs.cbegin();it!=newsProofs.cend();++it)if(qualifiedNews.contains(it.key()))copies.append(*it);
  for(auto it=newsRoleProofs.cbegin();it!=newsRoleProofs.cend();++it){
   const auto actor=it->object.value("sender_script").toString();
   if(governance->owner(actor)||governance->formers.contains(actor)||governance->newsOwnerGaps.contains(actor)
      ||governance->levels.contains(actor)||governance->newsRanks.contains(actor))copies.append(*it);
  }
  ++newsWrites;aside([file,copies=std::move(copies)]{
   QJsonArray rows;
   for(const auto& proof:copies)rows.append(QJsonArray{QString::fromUtf8(proof.message),proof.signature,proof.observed});
   const auto bytes=QJsonDocument(rows).toJson(QJsonDocument::Compact);
   if(bytes.size()>newsDiskLimit||!QDir().mkpath(QFileInfo(file).absolutePath()))return false;
   QSaveFile out(file);return out.open(QIODevice::WriteOnly)&&out.write(bytes)==bytes.size()&&out.commit();
  },[](Impl& p,bool ok,bool current){if(!current)return;--p.newsWrites;p.newsDiskFailed=!ok;p.changed();});
 }
 void readNewsProofs(QJsonArray rows,qsizetype index){
  if(index>=rows.size()){newsLoaded=true;if(!newsRulings.isEmpty())resolveDecisions();changed();return;}
  const auto proof=rows.at(index).toArray();const auto message=proof.at(0).toString().toUtf8();const auto signature=proof.at(1).toString();
  const auto observed=proof.at(2).toInteger();
  const auto body=fields(message);const auto actor=body.value("sender_script").toString();
  const auto channel=body.value("channel").toString();
  if((channel!=news::channel&&channel!=gov::channelId())||(channel==news::channel&&observed<=0)
     ||!message.startsWith("PGN/SOCIAL/EVENT/1\n")||signature.isEmpty()||signature.size()>512
     ||!signingRequestError({context.identity.genesis,actor,body.value("signing_address").toString()},message,QDateTime::currentMSecsSinceEpoch(),EnvelopeUse::StoredVerification).isEmpty()){
   newsDiskFailed=true;newsLoaded=true;changed();return;
  }
  const QPointer<CoreSocialService> weak(owner);const auto e=epoch;
  crypto.verify(actor,message,signature,[weak,e,rows,index,message,body,signature,channel,observed](bool ok,QString){
   if(!weak||!weak->impl_->running||weak->impl_->epoch!=e)return;auto& p=*weak->impl_;
   if(!ok){p.newsDiskFailed=true;p.newsLoaded=true;p.changed();return;}
   if(channel==news::channel)p.admitNews(message,signature,body,observed);
   else {
    const auto raw=QByteArray::fromBase64(body.value("bbcode_b64").toString().toLatin1());
    const auto event=gov::decode(body.value("event_id").toString(),body.value("sender_script").toString(),body.value("created_ms").toInteger(),QString::fromUtf8(raw));
    if(event)p.archiveNewsRuling(*event,message,signature,body);
   }
   QTimer::singleShot(0,weak,[weak,e,rows,index]{if(weak&&weak->impl_->epoch==e)weak->impl_->readNewsProofs(rows,index+1);});
  });
 }
 void loadNews(){
  const auto file=newsPath();newsLoaded=file.isEmpty();if(newsLoaded)return;
  aside([file]()->std::optional<QJsonArray>{
   QFile in(file);if(!in.exists())return QJsonArray{};
   if(!in.open(QIODevice::ReadOnly)||in.size()>newsDiskLimit)return {};
   const auto doc=QJsonDocument::fromJson(in.readAll());if(!doc.isArray())return {};
   return doc.array();
  },[](Impl& p,std::optional<QJsonArray> rows,bool current){
   if(!current)return;
   if(!rows){p.newsDiskFailed=true;p.newsLoaded=true;p.changed();return;}
   p.readNewsProofs(std::move(*rows),0);
  });
 }
 QString checkNews(const news::Event& event)const{
  const auto view=readNews();if(!view.writable)return view.reason;
  const auto now=QDateTime::currentMSecsSinceEpoch();
  const auto authority=newsRankAt(event.actor,event.created);
  const auto currentAuthority=newsRankAt(event.actor,now);
  if(currentAuthority.since!=event.mandate||authority.since!=event.mandate||!currentAuthority.rank)
   return "Your publishing role changed. The draft is still here.";
  const auto found=std::find_if(newsRows.cbegin(),newsRows.cend(),[&event](const auto& row){return event.id==row.id&&event.author==row.author;});
  const auto previous=found==newsRows.cend()?nullptr:&*found;
  if(previous&&!previous->open(now))return "This announcement has already ended.";
  if(event.action==news::Action::Publish&&event.content.end<=now)return "The end time has already passed.";
  return news::refusal(event,previous,authority.rank,previous?qMax(previous->rank,governance->newsRank(previous->author)):0,
      previous&&!newsLost(*previous,now));
 }
 void writeNews(Identity identity,news::Request request,std::function<void(QString)> done){
  if(identity!=context.identity){done("Wallet connection changed. Your draft is kept here.");return;}
  if(!newsPending.isEmpty()){done("Wait for the previous News confirmation.");return;}
  checkNewsClock();
  const auto found=std::find_if(newsRows.cbegin(),newsRows.cend(),[&request,this](const auto& row){
   return request.id==row.id&&(request.action==news::Action::Publish?row.author==context.identity.subject:row.proof==request.previous);});
  const auto previous=found==newsRows.cend()?nullptr:&*found;
  auto body=common(news::channel,previous?previous->modified+1:0);
  news::Event event;event.action=request.action;event.content=request.content;event.actor=context.identity.subject;
  event.created=body.value("created_ms").toInteger();event.mandate=newsRankAt(event.actor,event.created).since;
  event.id=request.action==news::Action::Publish&&request.id.isEmpty()?nonce():request.id;
  if(!news::idValid(event.id)){done("Invalid announcement reference.");return;}
  event.author=request.action==news::Action::Publish?event.actor:previous?previous->author:QString{};
  event.previous=request.previous;event.revision=previous?previous->revision+1:1;
  if(event.content.start==0)event.content.start=event.created;
  if(const auto problem=checkNews(event);!problem.isEmpty()){done(problem);return;}
  body.insert("kind","chat");body.insert("parents",QJsonArray{});
  body.insert("bbcode_b64",QString::fromLatin1(canonical(news::encode(event)).toBase64()));
  event.proof=hash("PGN/SOCIAL/EVENT-ID/1\n"+canonical(body));body.insert("event_id",event.proof);
  const auto message=envelope("PGN/SOCIAL/EVENT/1",body);
  newsPending.insert(event.proof,std::move(done));
  const QPointer<CoreSocialService> weak(owner);const auto e=epoch;
  QTimer::singleShot(12000,owner,[weak,e,id=event.proof]{if(weak&&weak->impl_->epoch==e)
    weak->impl_->finishNews(id,"The node has not confirmed the announcement. Check the history before trying again.");});
  crypto.sign(message,[weak,e,event,message](QString signature,QString error){
   if(!weak||weak->impl_->epoch!=e)return;auto& p=*weak->impl_;
   if(!p.newsPending.contains(event.proof))return;
   p.checkNewsClock();
   if(error.isEmpty())error=p.checkNews(event);
   if(!error.isEmpty()||signature.isEmpty()){p.finishNews(event.proof,error.isEmpty()?QString("The wallet did not sign the announcement."):error);return;}
   p.rpc(CoreSocialCall::SubmitEvent,{QString::fromUtf8(message),signature},[weak,e,id=event.proof](QJsonValue reply,QString failure){
    if(!weak||weak->impl_->epoch!=e)return;auto& p=*weak->impl_;const auto result=reply.toObject();
    if(!failure.isEmpty()||result.value("genesis").toString()!=p.context.identity.genesis||result.value("state").toString()=="rejected"){
     p.finishNews(id,failure.isEmpty()?result.value("reason").toString("The node refused the announcement."):failure);return;
    }
    p.poll();
   });
  });
 }
 // ---- The archive of the conversations (Alex, 23 Dec 2026: a chat that keeps its history over time). The relays keep
 // the last 2000 messages of all the channels together, and this service the last 1000: a quiet channel loses its
 // history as soon as a busy one fills them. So every message this Horizon has verified is also written on this
 // computer, one line each, and read back from there when a channel has no more to show from memory. The disk is
 // read and written by the worker, never by the interface, and what comes back from it is checked by the wallet
 // like what comes from the relay. What a moderator removed is erased from the file as well. ----
 struct Stored{qint64 time{};QString id,author;qint64 offset{};int length{};bool side{};   // side: a reaction or a preview, kept with its channel
  QString about;};   // a correction or a preview: the message it is about, so that it leaves the file with that message
 // The message a line is about, when it is a correction or a preview of a link.
 static QString aboutOf(const QJsonObject& body){
  const auto text=QString::fromUtf8(QByteArray::fromBase64(body.value("bbcode_b64").toString().toLatin1()));
  return text.startsWith(chatEditMark())||text.startsWith(chatPreviewMark())?body.value("parents").toArray().first().toString():QString{};
 }
 // Does this line hold nothing but reactions to messages that are being erased?
 static bool reactionsOnlyTo(const QJsonObject& body,const QSet<QString>& gone){
  const auto marks=chatReactions(QString::fromUtf8(QByteArray::fromBase64(body.value("bbcode_b64").toString().toLatin1())));
  if(marks.isEmpty())return false;
  for(const auto& mark:marks)if(!gone.contains(mark.message))return false;
  return true;
 }
 struct Shelf{QHash<QString,QVector<Stored>> rooms;qint64 size{};bool refused{};};   // refused: the file could not be written again
 static constexpr int ArchiveLines=30000,ArchiveSideLines=20000,RecallLines=200,RecalledMost=8000,RecallRounds=6,PurgeAgainMs=2000,PurgeAgainMost=60000;
 // purgeWait: how long before the file is tried again after Windows refused to replace it, doubled at each refusal
 // up to a minute; trimNotBefore: no new sorting of the file before this moment, when the last one removed nothing.
 int purgeWait{PurgeAgainMs};qint64 trimNotBefore{};
 QString archivePath;bool archiveRead{},recalling{},purgeHeld{};qint64 archiveSize{};int archivePlain{},archiveBeside{};
 QHash<QString,QVector<Stored>> archive;            // by channel, oldest first: where each message is in the file
 QSet<QString> archived;                            // the messages the file holds
 QVector<Record> archiveWaiting;                    // verified before the file was read
 QMap<QString,Record> recalled;                     // read back from the disk and checked again; keyed like `records`
 QHash<QString,QPair<qint64,QString>> recalledDownTo;   // by channel: everything on disk from there on was read back
 QVector<std::function<void()>> recallQueue;std::function<void()> recallThen;
 static bool before(const Stored& a,const Stored& b){return a.time!=b.time?a.time<b.time:a.id<b.id;}
 // Reads the whole file once, on the worker. `drop`: messages to erase from it. A file with a line cut short, a
 // message twice, something to erase or too many lines is written again without them (its oldest quarter leaves).
 static Shelf shelve(const QString& file,const QString& genesis,const QSet<QString>& drop,qint64 most){
  Shelf out;QFile f(file);if(!f.open(QIODevice::ReadOnly))return out;
  struct Line{Stored s;QString room;};QVector<Line> lines,erased;QSet<QString> seen;bool again=false;qint64 at=0;
  while(!f.atEnd()){
   const auto bytes=f.readLine();const qint64 offset=at;at+=bytes.size();
   if(!bytes.endsWith('\n')){again=true;break;}
   const auto row=QJsonDocument::fromJson(bytes).object();const auto message=row.value("m").toString().toUtf8();const auto body=fields(message);
   const auto id=body.value("event_id").toString(),written=body.value("channel").toString(),room=roomOf(written);const bool side=beside(written);
   if(!message.startsWith("PGN/SOCIAL/EVENT/1\n")||id.size()!=64||room.isEmpty()||room.size()>256||room.startsWith("sys/")||body.value("genesis").toString()!=genesis
      ||row.value("s").toString().isEmpty()||seen.contains(id)){again=true;continue;}
   seen.insert(id);const auto about=aboutOf(body);
   // With a message leave its corrections, its preview, and the reactions that speak of nothing else.
   if(drop.contains(id)||(!about.isEmpty()&&drop.contains(about))||(side&&!drop.isEmpty()&&reactionsOnlyTo(body,drop))){again=true;erased.append({{body.value("created_ms").toInteger(),id,body.value("sender_script").toString(),offset,int(bytes.size()),side,about},room});continue;}
   lines.append({{body.value("created_ms").toInteger(),id,body.value("sender_script").toString(),offset,int(bytes.size()),side,about},room});
  }
  // Messages and what travels beside them are counted apart: reactions never push a message out of the file. What
  // was said about messages that left the file leaves with them.
  {QVector<qint64> plain,beyond;for(const auto& line:lines)(line.s.side?beyond:plain)<<line.s.time;
   if(plain.size()>ArchiveLines||beyond.size()>ArchiveSideLines){
    qint64 from=std::numeric_limits<qint64>::min(),sideFrom=from;
    if(plain.size()>ArchiveLines){std::sort(plain.begin(),plain.end());from=sideFrom=plain[plain.size()-ArchiveLines*3/4];}
    if(beyond.size()>ArchiveSideLines){std::sort(beyond.begin(),beyond.end());sideFrom=qMax(sideFrom,beyond[beyond.size()-ArchiveSideLines*3/4]);}
    QVector<Line> kept;for(const auto& line:lines)if(line.s.time>=(line.s.side?sideFrom:from))kept.append(line);lines=std::move(kept);again=true;
   }}
  // The same in weight: beyond what the file may weigh, the oldest lines leave until a quarter of it is free.
  {qint64 weight=0;for(const auto& line:lines)weight+=line.s.length;
   if(most>0&&weight>most){
    QVector<QPair<qint64,int>> byAge;byAge.reserve(lines.size());for(int i=0;i<lines.size();++i)byAge.append({lines[i].s.time,i});
    std::sort(byAge.begin(),byAge.end());QSet<int> leaving;
    for(const auto& one:byAge){if(weight<=most/4*3)break;weight-=lines[one.second].s.length;leaving.insert(one.second);}
    QVector<Line> kept;kept.reserve(lines.size()-leaving.size());for(int i=0;i<lines.size();++i)if(!leaving.contains(i))kept.append(lines[i]);
    lines=std::move(kept);again=true;}}
  out.size=at;
  if(again){
   QSaveFile fresh(file);bool written=fresh.open(QIODevice::WriteOnly);qint64 next=0;QVector<Line> moved=lines;
   for(auto& line:moved){if(!written)break;written=f.seek(line.s.offset);const auto bytes=written?f.read(line.s.length):QByteArray{};written=written&&bytes.size()==line.s.length&&fresh.write(bytes)==bytes.size();line.s.offset=next;next+=bytes.size();}
   f.close();
   if(written&&fresh.commit()){lines=std::move(moved);out.size=next;}
   // Windows refuses while another program reads the file (an antivirus, a backup): the file stays as it was, what
   // was to be erased stays known, and it is asked again a moment later.
   else{fresh.cancelWriting();if(f.open(QIODevice::ReadOnly)){out.size=f.size();}out.refused=true;lines+=erased;}
  }
  for(const auto& line:lines)out.rooms[line.room].append(line.s);
  for(auto& room:out.rooms)std::sort(room.begin(),room.end(),before);
  return out;
 }
 void readArchive(QSet<QString> drop={}){
  if(archivePath.isEmpty())return;
  archiveRead=false;
  aside([file=archivePath,genesis=context.identity.genesis,drop=std::move(drop),most=context.historyBytes]{return shelve(file,genesis,drop,most);},[](Impl& p,Shelf shelf,bool current){
   if(!current)return;
   p.archive=std::move(shelf.rooms);p.archiveSize=shelf.size;p.archived.clear();p.archivePlain=p.archiveBeside=0;
   for(const auto& room:std::as_const(p.archive))for(const auto& s:room){p.archived.insert(s.id);++(s.side?p.archiveBeside:p.archivePlain);}
   // Sorted, and still over a limit (many messages of the same date): sorting again at each message received would
   // read the whole file each time for nothing. It is tried again a minute later at the earliest. This is judged on
   // what the sorting left, before the messages that arrived meanwhile are added: they may pass the limit again, and
   // that calls for a new sorting at once, not a minute later.
   if(!shelf.refused){p.purgeWait=PurgeAgainMs;p.trimNotBefore=p.overArchive()?QDateTime::currentMSecsSinceEpoch()+PurgeAgainMost:0;}
   p.archiveRead=true;const auto waiting=std::move(p.archiveWaiting);p.archiveWaiting.clear();for(const auto& r:waiting)p.keep(r);
   if(shelf.refused&&!p.purgeHeld){p.purgeHeld=true;const QPointer<CoreSocialService> weak(p.owner);const auto e=p.epoch;
    const int wait=p.purgeWait;p.purgeWait=qMin(wait*2,int(PurgeAgainMost));
    QTimer::singleShot(wait,p.owner,[weak,e]{if(!weak)return;auto& again=*weak->impl_;again.purgeHeld=false;if(again.running&&again.epoch==e){again.purgeArchive();again.trimArchive();}});}
   p.nextRecall();p.purgeArchive();
  });
 }
 // Past the number of lines or the weight the file may reach, it is written again without its oldest part.
 bool overArchive()const{return archivePlain>ArchiveLines||archiveBeside>ArchiveSideLines||(context.historyBytes>0&&archiveSize>context.historyBytes);}
 void trimArchive(){
  if(overArchive()&&archiveRead&&!recalling&&!purgeHeld&&running&&QDateTime::currentMSecsSinceEpoch()>=trimNotBefore)readArchive();}
 // A conversation message that was just verified: one line more in the file.
 void keep(const Record& r){
  if(archivePath.isEmpty()||!r.message.startsWith("PGN/SOCIAL/EVENT/1\n"))return;
  const auto& v=r.object;const auto id=v.value("event_id").toString(),written=v.value("channel").toString(),room=roomOf(written);
  if(id.size()!=64||room.isEmpty()||room.size()>256||room.startsWith("sys/"))return;
  if(!archiveRead){if(archiveWaiting.size()<2*VisibleRecords)archiveWaiting.append(r);return;}
  if(archived.contains(id))return;
  const auto author=v.value("sender_script").toString();const auto time=v.value("created_ms").toInteger();
  const auto about=aboutOf(v);
  if(governance->removed(id,author)||governance->wiped(author,time)||(!about.isEmpty()&&governance->removed(about,author)))return;   // it would be erased at once
  const QByteArray line=QJsonDocument(QJsonObject{{"m",QString::fromUtf8(r.message)},{"s",r.signature}}).toJson(QJsonDocument::Compact)+'\n';
  const Stored s{time,id,author,archiveSize,int(line.size()),beside(written),about};archiveSize+=line.size();archived.insert(id);
  auto& shelf=archive[room];shelf.insert(std::lower_bound(shelf.begin(),shelf.end(),s,before),s);++(s.side?archiveBeside:archivePlain);
  worker.start([file=archivePath,line]{QDir().mkpath(QFileInfo(file).absolutePath());QFile f(file);if(f.open(QIODevice::WriteOnly|QIODevice::Append))f.write(line);});
  // The limits hold at every line added, not only when Horizon starts: past the number of lines or the weight the
  // file may reach, it is written again without its oldest quarter. (Not while a page is being read back from it,
  // nor while the disk refuses: it is then tried again later, as for a removed message.)
  trimArchive();
 }
 // A message that leaves the memory while its channel's history is being read from the disk stays with what was
 // read back, so that the conversation has no hole.
 void retire(const QString& key,const Record& r){
  if(archivePath.isEmpty()||!r.message.startsWith("PGN/SOCIAL/EVENT/1\n"))return;
  const auto room=roomOf(r.object.value("channel").toString());if(!recalledDownTo.contains(room))return;
  recalled.insert(key,r);trimRecalled(room);
 }
 void trimRecalled(const QString& room){
  if(recalled.size()<=RecalledMost)return;
  for(auto it=recalled.begin();it!=recalled.end();)if(roomOf(it->object.value("channel").toString())!=room)it=recalled.erase(it);else ++it;
  for(auto it=recalledDownTo.begin();it!=recalledDownTo.end();)if(it.key()!=room)it=recalledDownTo.erase(it);else ++it;
  if(recalled.size()>RecalledMost){recalled.clear();recalledDownTo.clear();}   // read again from its latest message when asked
 }
 // Does the disk hold messages of this channel older than what was read back so far?
 bool archiveOlder(const QString& room)const{
  if(archivePath.isEmpty())return false;
  if(!archiveRead)return true;                       // not known yet: the answer waits for the file
  // What was read back stays whole, from the oldest message read to the latest one: a correction is always with the
  // message it corrects. A reader who went back eight thousand messages in one sitting has reached the end.
  if(recalled.size()+RecallLines>RecalledMost){bool others=false;for(auto it=recalledDownTo.cbegin();it!=recalledDownTo.cend();++it)others|=it.key()!=room;if(!others)return false;}
  const auto shelf=archive.constFind(room);if(shelf==archive.cend()||shelf->isEmpty())return false;
  const auto down=recalledDownTo.constFind(room);if(down==recalledDownTo.cend())return true;
  return before(shelf->first(),Stored{down->first,down->second,{},0,0});
 }
 // Reads back the two hundred messages of the channel that come before what was read back so far, then `then`.
 void recall(const QString& room,std::function<void()> then){
  if(!running){if(then)then();return;}
  if(recalling||!archiveRead){recallQueue.append([this,room,then=std::move(then)]()mutable{recall(room,std::move(then));});return;}
  const auto shelf=archive.value(room);int end=int(shelf.size());
  if(const auto down=recalledDownTo.constFind(room);down!=recalledDownTo.cend())
   end=int(std::lower_bound(shelf.begin(),shelf.end(),Stored{down->first,down->second,{},0,0},before)-shelf.begin());
  if(end<=0){if(then)then();return;}
  QSet<QString> held;for(const auto& r:records)held.insert(r.object.value("event_id").toString());for(const auto& r:marks)held.insert(r.object.value("event_id").toString());for(const auto& r:recalled)held.insert(r.object.value("event_id").toString());
  // Two hundred lines at a time, going down past what memory already holds, until some are to be read or the
  // channel's first message is reached.
  QVector<Stored> wanted;int begin=end;
  do{end=begin;begin=qMax(0,end-RecallLines);for(int i=begin;i<end;++i)if(!held.contains(shelf[i].id))wanted.append(shelf[i]);}while(wanted.isEmpty()&&begin>0);
  recalledDownTo.insert(room,{shelf[begin].time,shelf[begin].id});
  if(wanted.isEmpty()){if(then)then();return;}
  recalling=true;recallThen=std::move(then);
  aside([file=archivePath,wanted]{
   SavedRows rows;QFile f(file);if(!f.open(QIODevice::ReadOnly))return rows;
   for(const auto& s:wanted){if(!f.seek(s.offset))continue;const auto row=QJsonDocument::fromJson(f.read(s.length)).object();const auto message=row.value("m").toString().toUtf8();
    if(fields(message).value("event_id").toString()==s.id)rows.append({message,row.value("s").toString()});}   // the line is the one expected, or it is left out
   return rows;
  },[room](Impl& p,SavedRows rows,bool current){if(current)p.checkRecalled(room,std::move(rows),0);});
 }
 void checkRecalled(const QString& room,SavedRows rows,int index){
  while(index<rows.size()){
   const auto message=rows[index].first;const auto signature=rows[index].second;const auto body=fields(message);const auto key=hash(message);
   const bool fit=message.startsWith("PGN/SOCIAL/EVENT/1\n")&&roomOf(body.value("channel").toString())==room&&!signature.isEmpty()&&signature.size()<=512&&!records.contains(key)&&!marks.contains(key)&&!recalled.contains(key)
       &&signingRequestError({context.identity.genesis,body.value("sender_script").toString(),body.value("signing_address").toString()},message,QDateTime::currentMSecsSinceEpoch(),EnvelopeUse::StoredVerification).isEmpty();
   if(!fit){++index;continue;}
   const QPointer<CoreSocialService> weak(owner);const auto e=epoch;const auto script=body.value("sender_script").toString();
   crypto.verify(script,message,signature,[weak,e,room,rows,index,message,signature,body,key](bool valid,QString){
    if(!weak||!weak->impl_->running||weak->impl_->epoch!=e)return;auto& p=*weak->impl_;
    if(valid)p.recalled.insert(key,{message,signature,body});
    // Never deeper in the same call: the wallet may answer at once.
    QTimer::singleShot(0,weak,[weak,e,room,rows,index]{if(weak&&weak->impl_->running&&weak->impl_->epoch==e)weak->impl_->checkRecalled(room,rows,index+1);});
   });
   return;
  }
  recalling=false;trimRecalled(room);
  auto then=std::move(recallThen);recallThen=nullptr;if(then)then();
  nextRecall();purgeArchive();
 }
 void nextRecall(){if(!recalling&&archiveRead&&!recallQueue.isEmpty()){auto next=recallQueue.takeFirst();next();}}
 // What a moderator removed, and what a member whose messages were wiped had written, is erased from the disk too.
 void purgeArchive(){
  if(archivePath.isEmpty()||!archiveRead||recalling||purgeHeld||!decisionsRead||pendingSaved())return;
  QSet<QString> drop;const auto& rules=*governance;
  // A correction holds the whole text of the message it corrects: it is erased with it, like the message's preview.
  for(const auto& room:std::as_const(archive))for(const auto& s:room)if(rules.removed(s.id,s.author)||rules.wiped(s.author,s.time)||(!s.about.isEmpty()&&rules.removed(s.about,s.author)))drop.insert(s.id);
  if(drop.isEmpty())return;
  for(auto it=recalled.begin();it!=recalled.end();)if(drop.contains(it->object.value("event_id").toString()))it=recalled.erase(it);else ++it;
  readArchive(std::move(drop));
 }
 // A page of a channel. When memory has no more to show and the disk does, the disk is read first: the answer then
 // comes a moment later, and the interface shows its loading animation meanwhile.
 void page(ReadRequest request,Services::Reply done,int rounds=0){
  auto out=snapshot(request);const auto room=channelOf(request.channel);
  if(out.nextCursor.isEmpty()&&!request.newer&&rounds<RecallRounds&&archiveOlder(room)){
   const QPointer<CoreSocialService> weak(owner);
   recall(room,[weak,request,done=std::move(done),rounds]{
    if(!weak||!weak->impl_->running){done({},"Social connection closed.");return;}
    weak->impl_->page(request,done,rounds+1);});
   return;}
  done(std::move(out),{});
 }
 // ---- Searching the history kept on this computer (external audit, 24 Dec 2026: the search box found only the
 // messages on screen). The lines of the channel are read by the worker, latest first, never by the interface. What
 // the rules hide is left out before its line is even read, and once more when the answer is given, in case a
 // message was removed meanwhile. A corrected message is searched by its latest text, as it is shown: going from the
 // latest line to the oldest, a correction is always met before the message it corrects. ----
 struct Found{Stored s;QString excerpt;};
 struct Search{QVector<Found> hits;bool more{},unread{};};
 // What is shown of a found message: one line of 160 characters at most, around the words found.
 static QString excerptOf(const QString& text,const QString& words){
  const auto flat=text.simplified();if(flat.size()<=160)return flat;
  const int at=qMax(0,int(flat.indexOf(words,0,Qt::CaseInsensitive)));const int from=qBound(0,at-60,int(flat.size())-158);
  auto cut=flat.mid(from,158);
  if(!cut.isEmpty()&&cut.front().isLowSurrogate())cut.remove(0,1);if(!cut.isEmpty()&&cut.back().isHighSurrogate())cut.chop(1);
  return (from>0?QString::fromUtf8("\u2026"):QString{})+cut+(from+158<flat.size()?QString::fromUtf8("\u2026"):QString{});
 }
 void search(ChatSearchRequest request,std::function<void(ChatSearchResult)> done){
  const auto refuse=[&done](const QString& why){ChatSearchResult out;out.error=why;done(std::move(out));};
  if(!running||archivePath.isEmpty()){refuse("The history is not kept on this computer yet.");return;}
  if(!archiveRead){refuse("The history on this computer is still being read.");return;}
  const auto words=request.text.trimmed();if(words.isEmpty()){done({});return;}
  const auto room=channelOf(request.channel);const int limit=qBound(1,request.limit,50);
  aside([file=archivePath,shelf=archive.value(room),rules=governance,room,words,limit]{
   Search out;QFile f(file);if(!f.open(QIODevice::ReadOnly)){out.unread=!shelf.isEmpty();return out;}
   // message and author -> its latest text. A message is corrected by its author alone: the "correction" someone
   // else signs for it, even a later one, takes nobody's place here.
   QHash<QString,QString> corrected;
   for(int i=int(shelf.size())-1;i>=0;--i){
    const auto& s=shelf[i];if(s.side||!rules->shows(s.id,s.author,room,s.time)||!f.seek(s.offset))continue;
    const auto body=fields(QJsonDocument::fromJson(f.read(s.length)).object().value("m").toString().toUtf8());
    if(body.value("event_id").toString()!=s.id)continue;   // the line is the one expected, or it is left out
    auto text=QString::fromUtf8(QByteArray::fromBase64(body.value("bbcode_b64").toString().toLatin1()));
    const auto parents=body.value("parents").toArray();
    if(!parents.isEmpty()&&text.startsWith(chatEditMark())){
     const auto target=parents.first().toString();const auto latest=text.mid(chatEditMark().size()).trimmed();
     if(!latest.isEmpty()&&!corrected.contains(target+"/"+s.author))corrected.insert(target+"/"+s.author,latest);
     continue;}
    if(const auto fixed=corrected.constFind(s.id+"/"+s.author);fixed!=corrected.cend())text=*fixed;
    if(!text.contains(words,Qt::CaseInsensitive))continue;
    if(out.hits.size()>=limit){out.more=true;break;}
    out.hits.append({s,excerptOf(text,words)});}
   return out;
  },[room,done=std::move(done)](Impl& p,Search found,bool current){
   ChatSearchResult out;
   if(!current){out.error="The chat connection changed. Search again.";done(std::move(out));return;}
   if(found.unread){out.error="The history kept on this computer could not be read.";done(std::move(out));return;}
   for(const auto& hit:std::as_const(found.hits)){const auto& s=hit.s;
    if(!p.governance->shows(s.id,s.author,room,s.time))continue;
    out.hits.append({s.id,s.author,p.displayName(s.author),QDateTime::fromMSecsSinceEpoch(s.time,Qt::UTC),hit.excerpt});}
   out.more=found.more;done(std::move(out));
  });
 }
 void changed(){updateNews();if(owner->changed)owner->changed();}
 bool namesFailed(QString reason,bool transient=false){const auto previous=names.revision();
  if(transient)names.abandonRefresh();else names.clear();
  nameReading=false;nextNames=nameClock.elapsed()+5000;
  if(!transient&&!context.ownerMiners.isEmpty())seek.wanted=true;   // the registry cannot name the owners: they are looked for directly
  if(nameError!=reason){nameError=std::move(reason);if(owner->diagnostic)owner->diagnostic("Public names: "+nameError);}return previous!=names.revision();}
 void namePage(QString cursor,quint64 lookup){
  if(!running||!nameReading||lookup!=nameLookup||!owner->leaderboard)return;
  if(names.remaining()<=0){if(namesFailed("Registry exceeds the bounded name lookup; cryptographic IDs retained."))changed();return;}
  const ReadRequest request{Section::Miners,context.identity,Window::AllTime,std::move(cursor),qMin(100,names.remaining())};
  const QPointer<CoreSocialService> weak(owner);const auto e=epoch;const auto completed=std::make_shared<bool>(false);
  owner->leaderboard(request,[weak,e,lookup,request,completed](Snapshot snapshot,QString failure){
   if(!weak||!weak->impl_->running||weak->impl_->epoch!=e||!weak->impl_->nameReading||weak->impl_->nameLookup!=lookup||*completed)return;*completed=true;
   auto& p=*weak->impl_;const auto before=p.names.revision();
   if(!failure.isEmpty()){
    const bool transient=failure.startsWith("Core RPC read failed (1):")||failure.startsWith("Core RPC read failed (2):")||
         failure.startsWith("Core RPC read failed (4):")||failure.startsWith("Core RPC read failed (7):");
    p.namesFailed(std::move(failure),transient);
    if(before!=p.names.revision())p.changed();
    return;
   }
   failure=p.names.append(request,snapshot);
   if(!failure.isEmpty()){p.namesFailed(std::move(failure));if(before!=p.names.revision())p.changed();return;}
   if(p.names.collecting()){const auto next=p.names.nextCursor();QTimer::singleShot(0,weak,[weak,e,lookup,next]{if(weak&&weak->impl_->running&&weak->impl_->epoch==e)weak->impl_->namePage(next,lookup);});}
   else{p.nameReading=false;p.nextNames=p.nameClock.elapsed()+60000;p.nameError.clear();p.followOwnerMiners();if(before!=p.names.revision())p.changed();}
  });
 }
 void pollNames(){
  if(running&&ready&&!seek.reading&&owner->leaderboard&&nameClock.isValid()&&seek.wanted&&nameClock.elapsed()>=seek.next){
   seek=OwnerSeek{};seek.reading=true;seek.wanted=true;seek.lookup=++nameLookup;seekOwners({},seek.lookup);}
  if(!running||!ready||nameReading||!owner->leaderboard||!nameClock.isValid()||nameClock.elapsed()<nextNames)return;
  nameReading=true;names.begin(context.identity);namePage({},++nameLookup);
 }
 // The owners are looked for by the identity written in Horizon, whatever the size of the ranking. The registry of
 // public names reads 500 miners at most, for the names shown on the screen; were the owners found only there, a
 // network of more miners would leave the chat with the owners of the last good day, a renewed or stolen code
 // included. So, whenever that registry cannot say, the ranking is read to its end for the three owners alone:
 // nothing is kept of the other miners but the codes they sign with, to refuse a code that two miners claim.
 struct OwnerSeek{bool reading{},wanted{};quint64 lookup{};qint64 next{};int pages{};decltype(Snapshot{}.leaderboardPeriod) anchor;
  QHash<QString,QString> groups;QSet<QString> found,others,twice;};
 OwnerSeek seek;
 static constexpr int OwnerSeekPages=400;   // 40,000 miners
 void seekOwners(QString cursor,quint64 lookup){
  if(!running||!seek.reading||lookup!=seek.lookup||!owner->leaderboard)return;
  const ReadRequest request{Section::Miners,context.identity,Window::AllTime,std::move(cursor),100};
  const QPointer<CoreSocialService> weak(owner);const auto e=epoch;const auto completed=std::make_shared<bool>(false);
  owner->leaderboard(request,[weak,e,lookup,request,completed](Snapshot page,QString failure){
   if(!weak||!weak->impl_->running||weak->impl_->epoch!=e||!weak->impl_->seek.reading||weak->impl_->seek.lookup!=lookup||*completed)return;*completed=true;
   auto& p=*weak->impl_;auto& s=p.seek;
   // The ranking cannot be read, or moved between two pages: what is known stays, and it is read again shortly.
   if(!failure.isEmpty()||!validate(page,request).isEmpty()||!page.leaderboardPeriod||(s.anchor&&s.anchor!=page.leaderboardPeriod)||++s.pages>OwnerSeekPages){s.reading=false;s.next=p.nameClock.elapsed()+30000;return;}
   s.anchor=page.leaderboardPeriod;
   for(const auto& miner:page.miners){
    if(!miner.publicIdentity)continue;
    const auto& scripts=miner.publicIdentity->signingScripts;QString written;
    for(const auto& script:scripts)if(p.context.ownerMiners.contains(script)){written=script;break;}
    // A miner whose list of codes is not complete stops nothing, unless it is one of the owners: its codes cannot
    // be told then, and the ranking is read again shortly.
    if(!miner.publicIdentity->aliasesComplete&&!written.isEmpty()){s.reading=false;s.next=p.nameClock.elapsed()+30000;return;}
    for(const auto& script:scripts){if(s.others.contains(script))s.twice.insert(script);s.others.insert(script);}
    if(written.isEmpty())continue;
    if(s.found.contains(written)){s.twice.insert(written);continue;}
    s.found.insert(written);for(const auto& script:scripts)s.groups.insert(script,written);}
   if(!page.nextCursor.isEmpty()){const auto next=page.nextCursor;QTimer::singleShot(0,weak,[weak,e,lookup,next]{if(weak&&weak->impl_->running&&weak->impl_->epoch==e)weak->impl_->seekOwners(next,lookup);});return;}
   // The whole ranking was read. A code that two miners claim speaks for nobody.
   s.reading=false;s.wanted=false;s.next=p.nameClock.elapsed()+600000;auto next=p.context.owners;QHash<QString,QString> groups;
   for(auto it=s.groups.cbegin();it!=s.groups.cend();++it)if(!s.twice.contains(it.key())&&!s.twice.contains(it.value())){next.insert(it.key());groups.insert(it.key(),it.value());}
   s.groups.clear();s.others.clear();s.twice.clear();
   p.ownersAre(std::move(next),std::move(groups));
  });
 }
 QString displayName(const QString& script)const{const auto resolved=names.display(context.identity,script);return resolved.isEmpty()?script:resolved;}
 void report(QString e){if(error==e)return;error=std::move(e);if(owner->diagnostic)owner->diagnostic(error);changed();}
// The channel a request means: one Horizon ships, or the one this node was started with.
 bool knownChannel(const QString& id)const{return id==context.channel||governance->rooms.contains(id);}
 QString channelOf(const QString& asked)const{return !asked.isEmpty()&&knownChannel(asked)?asked:context.channel;}
 QJsonObject common(const QString& channel,qint64 atLeast=0)const{return {{"v",1},{"genesis",context.identity.genesis},{"origin","pgn-social://"+context.identity.genesis},{"sender_script",context.identity.subject},{"signing_address",context.address},{"device",context.device},{"channel",channel},{"created_ms",qMax(QDateTime::currentMSecsSinceEpoch(),atLeast)},{"nonce",nonce()}};}
 bool validContext()const{return context.identity.valid()&&hexField(context.identity.subject,44)&&context.identity.subject.startsWith("0014")&&hexField(context.device,32)&&!context.address.isEmpty()&&bool(crypto.sign)&&bool(crypto.verify)&&bool(rpc);}
 // The pending messages are written away from the interface: the disk can be slow, and a write waits for it
 // (Alex: the window never freezes). What is to be written is put together here, in memory; the worker writes,
 // one file at a time and in order; `next` runs back here once this state is on the disk, or with the reason it
 // is not. Until then the message concerned is neither signed nor sent (`unsaved`), as before.
 QSet<QString> unsaved;
 struct Held{SendRequest request;std::function<void(SendResult)> done;bool decision{};qint64 atLeast{};};
 std::vector<Held> starting;
 void saveThen(std::function<void(Impl&,QString)> next){
  QString failed;const auto bytes=outbox(&failed);
  if(!failed.isEmpty()){next(*this,failed);return;}
  aside([file=path,bytes]{return writeOutbox(file,bytes);},[next=std::move(next)](Impl& p,QString error,bool current){if(current)next(p,error);});
 }
 static QString writeOutbox(const QString& path,const QByteArray& bytes){
  if(!QDir(QFileInfo(path).absolutePath()).mkpath("."))return "Pending-message folder is unavailable.";
  QSaveFile f(path);if(!f.open(QIODevice::WriteOnly))return "Pending messages could not be saved.";
  f.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner);
  if(f.write(bytes)!=bytes.size()||!f.commit())return "Pending-message write did not commit.";return {};
 }
 QByteArray outbox(QString* failed){
  if(outboxBad){*failed="Pending messages could not be read; the existing file is preserved.";return {};}
  while(operations.size()>RetainedOperations){auto victim=operations.end();for(auto it=operations.begin();it!=operations.end();++it)if(it->confirmed||it->posted){victim=it;break;}if(victim==operations.end())break;operations.erase(victim);}
  QJsonObject ops;for(auto it=operations.begin();it!=operations.end();++it)ops.insert(it.key(),QJsonObject{{"digest",it->digest},{"message",QString::fromUtf8(it->message)},{"signature",it->signature},{"local",it->local},{"confirmed",it->confirmed},{"receipt",QString::fromUtf8(it->receipt)},{"receipt_signature",it->receiptSignature}});
  const auto bytes=canonical({{"schema",1},{"genesis",context.identity.genesis},{"subject",context.identity.subject},{"operations",ops}});
  if(bytes.size()>OutboxBytes){*failed="Too many pending messages; earlier messages and drafts are preserved.";return {};}
  return bytes;
 }
 // Read and checked by the worker when the chat starts; `next` runs here once the pending messages are known.
 struct Loaded{QMap<QString,Operation> operations;bool bad{};QString report;};
 static Loaded readOutbox(const QString& path,const CoreSocialContext& context){
  Loaded out;const auto refuse=[&](const char* why){out.bad=true;out.operations.clear();out.report=QString::fromLatin1(why);return out;};
  QFile f(path);if(!f.exists())return out;
  if(!f.open(QIODevice::ReadOnly)||f.size()>OutboxBytes)return refuse("Pending-message file is unreadable; it was preserved.");
  QJsonParseError parse;const auto doc=QJsonDocument::fromJson(f.readAll(),&parse);const auto root=doc.object();
  if(parse.error!=QJsonParseError::NoError||root.value("schema").toInt()!=1||root.value("genesis").toString()!=context.identity.genesis||root.value("subject").toString()!=context.identity.subject||!root.value("operations").isObject()||root.value("operations").toObject().size()>RetainedOperations)return refuse("Pending-message identity or format mismatch; file preserved.");
  const auto ops=root.value("operations").toObject();for(auto it=ops.begin();it!=ops.end();++it){const auto v=it.value().toObject();Operation op{v.value("digest").toString(),v.value("message").toString().toUtf8(),v.value("signature").toString(),false,false,v.value("receipt").toString().toUtf8(),v.value("receipt_signature").toString()};const auto body=fields(op.message);
   if(!requestId(it.key())||!hexField(op.digest,64)||body.value("sender_script").toString()!=context.identity.subject||!signingRequestError({context.identity.genesis,context.identity.subject,context.address},op.message,QDateTime::currentMSecsSinceEpoch(),EnvelopeUse::StoredVerification).isEmpty()||hash(QByteArray::fromBase64(body.value("bbcode_b64").toString().toLatin1()))!=op.digest||op.signature.size()>512)return refuse("Pending-message record is invalid; file preserved.");
   out.operations.insert(it.key(),std::move(op));
  }
  return out;
 }
 void loadThen(std::function<void(Impl&)> next){
  aside([file=path,context=context]{return readOutbox(file,context);},[next=std::move(next)](Impl& p,Loaded loaded,bool current){
   if(!current)return;
   // What was asked while the file was being read stays; what the file holds joins it.
   for(auto it=loaded.operations.begin();it!=loaded.operations.end();++it)if(!p.operations.contains(it.key()))p.operations.insert(it.key(),*it);
   if(loaded.bad){p.outboxBad=true;p.report(loaded.report);}
   p.outboxRead=true;next(p);
   auto held=std::move(p.starting);p.starting.clear();for(auto& one:held)p.send(std::move(one.request),std::move(one.done),one.decision,one.atLeast);});
 }
 void checkSaved(QStringList ids,int index,std::function<void()> done){
  if(index>=ids.size()){done();return;}const auto id=ids[index];auto& op=operations[id];const auto receipt=op.receipt;const auto signature=op.receiptSignature;
  if(receipt.isEmpty()||signature.isEmpty()){checkSaved(ids,index+1,std::move(done));return;}
  const auto body=fields(receipt),original=fields(op.message);const auto script=body.value("sender_script").toString();
  if(!receipt.startsWith("PGN/SOCIAL/RECEIPT/1\n")||body.value("recipient_script").toString()!=context.identity.subject||script==context.identity.subject||body.value("event_id")!=original.value("event_id")||body.value("channel")!=original.value("channel")||!signingRequestError({context.identity.genesis,script,body.value("signing_address").toString()},receipt,QDateTime::currentMSecsSinceEpoch(),EnvelopeUse::StoredVerification).isEmpty()){op.receipt.clear();op.receiptSignature.clear();checkSaved(ids,index+1,std::move(done));return;}
  const QPointer<CoreSocialService> weak(owner);const auto e=epoch;
  crypto.verify(script,receipt,signature,[weak,e,ids,index,id,done=std::move(done)](bool valid,QString)mutable{if(!weak||!weak->impl_->running||weak->impl_->epoch!=e)return;auto& p=*weak->impl_;p.operations[id].confirmed=valid;if(!valid){p.operations[id].receipt.clear();p.operations[id].receiptSignature.clear();}p.checkSaved(ids,index+1,std::move(done));});
 }
 void finish(const QString& id,SendOutcome outcome,QString reason){
  const auto list=waiting.take(id);const auto event=fields(operations.value(id).message).value("event_id").toString();
  for(const auto& w:list){if(w.timer){w.timer->stop();w.timer->deleteLater();}w.done({w.request.identity,w.request.channel,w.request.requestId,outcome,event,reason});}
 }
 void submitted(const QString& id){
  if(!operations.contains(id)||operations[id].confirmed||submitting||!running||unsaved.contains(id))return;
  auto& op=operations[id];if(op.signature.isEmpty()){
   submitting=true;const QPointer<CoreSocialService> weak(owner);const auto e=epoch;
   crypto.sign(op.message,[weak,e,id](QString signature,QString failure){if(!weak||!weak->impl_->running||weak->impl_->epoch!=e)return;auto& p=*weak->impl_;p.submitting=false;if(!p.operations.contains(id))return;
    if(!failure.isEmpty()||signature.isEmpty()||signature.size()>512){p.finish(id,SendOutcome::Rejected,failure.isEmpty()?QString("Wallet signature unavailable."):failure);return;}
    p.operations[id].signature=signature;p.unsaved.insert(id);
    p.saveThen([id](Impl& p,QString error){p.unsaved.remove(id);if(!p.operations.contains(id))return;if(!error.isEmpty()){p.finish(id,SendOutcome::Uncertain,error);return;}p.submitted(id);});
   });return;
  }
  submitting=true;const QPointer<CoreSocialService> weak(owner);const auto e=epoch;
  rpc(CoreSocialCall::SubmitEvent,{QString::fromUtf8(op.message),op.signature},[weak,e,id](QJsonValue value,QString failure){if(!weak||!weak->impl_->running||weak->impl_->epoch!=e)return;auto& p=*weak->impl_;p.submitting=false;const auto v=value.toObject();
   if(!p.operations.contains(id))return;
   if(!failure.isEmpty()||v.value("genesis").toString()!=p.context.identity.genesis){p.report(failure.isEmpty()?QString("Social submission network mismatch."):failure);return;}
   const auto state=v.value("state").toString();if(state=="accepted_local"){p.operations[id].local=true;p.saveThen([](Impl& p,QString saved){if(!saved.isEmpty())p.report(saved);});p.poll();}
   else if(state=="rejected"){p.operations[id].rejected=true;p.finish(id,SendOutcome::Rejected,v.value("reason").toString());}
   else if(state!="queued"&&state!="uncertain")p.finish(id,SendOutcome::Uncertain,"Unrecognized Social submission state; draft retained.");
  });
 }
 void retry(){if(!running||submitting||outboxBad)return;for(auto it=operations.begin();it!=operations.end();++it)if(!it->confirmed&&!it->local&&!it->rejected){submitted(it.key());return;}}
 // decision: a message of the decisions' channel, written by govern() or maybePicture() and by nothing else.
 void send(SendRequest request,std::function<void(SendResult)> done,bool decision=false,qint64 atLeast=0){
  const auto reject=[&](QString reason){done({request.identity,request.channel,request.requestId,SendOutcome::Rejected,{},reason});};
  // Asked while the pending messages are still being read from the disk: sent as soon as they are known.
  if(running&&!outboxRead){starting.push_back({std::move(request),std::move(done),decision,atLeast});return;}
  if(!running||!validContext()||outboxBad||request.identity!=context.identity||!(decision?request.channel==gov::channelId()||request.channel==faces::channelId():knownChannel(request.channel))||!requestId(request.requestId)||request.bbcode.trimmed().isEmpty()||request.bbcode.size()>4000||QString::fromUtf8(request.bbcode.toUtf8())!=request.bbcode){reject("Verified Social identity, channel and message required.");return;}
  // Every Horizon hides what a silenced member writes: say so here rather than let the message leave for nothing.
  // Beside a channel: a member's reactions, or the preview of a link of theirs, and nothing else.
  const bool reacting=request.side&&request.parents.isEmpty()&&!chatReactions(request.bbcode).isEmpty();
  if(request.side&&(decision||!(reacting||(request.parents.size()==1&&request.bbcode.startsWith(chatPreviewMark()))))){reject("Only reactions and link previews travel beside a channel.");return;}
  if(!decision&&governance->rooms.contains(request.channel)){const auto now=QDateTime::currentMSecsSinceEpoch();const auto silent=reacting?governance->reactRefusal(context.identity.subject,request.channel,now):governance->sendRefusal(context.identity.subject,request.channel,now);if(!silent.isEmpty()){reject(silent);return;}}
  const auto digest=hash(request.bbcode.toUtf8());auto existing=operations.find(request.requestId);
  if(existing!=operations.end()&&existing->digest!=digest){reject("Retry content differs from the saved message.");return;}
  if(existing!=operations.end()&&existing->confirmed){done({request.identity,request.channel,request.requestId,SendOutcome::Accepted,fields(existing->message).value("event_id").toString(),"Delivered · signed peer receipt verified"});return;}
  if(existing!=operations.end()&&existing->posted){done({request.identity,request.channel,request.requestId,SendOutcome::Posted,fields(existing->message).value("event_id").toString(),"Posted on this node · recipient delivery not confirmed"});return;}
  bool fresh=false;
  if(existing==operations.end()){
   if(operations.size()>=RetainedOperations){auto victim=operations.end();for(auto it=operations.begin();it!=operations.end();++it)if(it->confirmed||it->posted||it->rejected){victim=it;break;}if(victim==operations.end()){reject("Unpublished messages must settle before adding more messages.");return;}operations.erase(victim);}
   auto body=common(request.side?chatSideChannel(request.channel):request.channel,atLeast);body.insert("kind","chat");body.insert("bbcode_b64",QString::fromLatin1(request.bbcode.toUtf8().toBase64()));body.insert("parents",QJsonArray::fromStringList(request.parents));body.insert("event_id",hash("PGN/SOCIAL/EVENT-ID/1\n"+canonical(body)));
   const auto message=envelope("PGN/SOCIAL/EVENT/1",body);const auto invalid=signingRequestError({context.identity.genesis,context.identity.subject,context.address},message);
   if(!invalid.isEmpty()){reject(invalid);return;}operations.insert(request.requestId,{digest,message,{},{},false});fresh=true;
  }
  // A definitive native rejection ends automatic retries. An explicit user
  // retry may recheck it. This flag is deliberately not trusted/persisted in
  // the outbox: restart revalidates the operation against the current Core.
  operations[request.requestId].rejected=false;
  auto* timer=new QTimer(owner);timer->setSingleShot(true);waiting[request.requestId].append({request,std::move(done),timer});
  QObject::connect(timer,&QTimer::timeout,owner,[this,id=request.requestId,timer]{
   // A node that answers late cancels nothing: retry() keeps sending the same signed message, and finish() answers again
   // once it is read back (Alex, 22 Dec 2026).
   for(const auto& w:waiting.value(id))if(w.timer==timer){const auto done=w.done;const auto r=w.request;done({r.identity,r.channel,r.requestId,SendOutcome::Waiting,{},"Your node is busy: Horizon keeps sending it."});break;}});timer->start(12000);
  if(!fresh){submitted(request.requestId);return;}
  // A new message is on the disk before it is signed and sent: a restart then sends this one again, never a twin.
  unsaved.insert(request.requestId);
  saveThen([id=request.requestId](Impl& p,QString error){
   p.unsaved.remove(id);if(!p.operations.contains(id))return;
   if(!error.isEmpty()){p.finish(id,SendOutcome::Rejected,error);p.operations.remove(id);return;}
   p.submitted(id);});
 }
 void receiptFor(const Record& record){
  const auto& v=record.object;if(v.value("kind").toString()!="chat"||v.value("sender_script").toString()==context.identity.subject)return;
  if(v.value("channel").toString().startsWith("sys/"))return;   // a decision or a picture is read by all: its author waits for no reader's receipt
  const auto id=v.value("event_id").toString();if(receipting.contains(id))return;
  // One receipt per message is enough to tell its author "a reader has it". With N readers, one
  // receipt each (N-1 per message) pushed the conversation out of the bounded history (9 Dec 2026):
  // a reader that sees any receipt for this message, from anyone, publishes none.
  for(const auto& old:records)if(old.message.startsWith("PGN/SOCIAL/RECEIPT/1\n")&&old.object.value("recipient_script")==v.value("sender_script")&&old.object.value("event_id")==v.value("event_id"))return;
  // The receipt names the message's own channel: its author checks that they match.
  receipting.insert(id);auto body=common(v.value("channel").toString());body.insert("event_id",id);body.insert("recipient_script",v.value("sender_script"));const auto message=envelope("PGN/SOCIAL/RECEIPT/1",body);const QPointer<CoreSocialService> weak(owner);const auto e=epoch;
  crypto.sign(message,[weak,e,id,message](QString signature,QString failure){if(!weak||!weak->impl_->running||weak->impl_->epoch!=e)return;auto& p=*weak->impl_;if(!failure.isEmpty()||signature.isEmpty()){p.receipting.remove(id);return;}
   p.rpc(CoreSocialCall::SubmitEvent,{QString::fromUtf8(message),signature},[weak,e,id](QJsonValue value,QString error){if(!weak||!weak->impl_->running||weak->impl_->epoch!=e)return;auto& p=*weak->impl_;const auto v=value.toObject();if(!error.isEmpty()||v.value("genesis").toString()!=p.context.identity.genesis||v.value("state").toString()=="rejected")p.receipting.remove(id);});
  });
 }
 // A successful RPC reply is not a delivery receipt. Clear the composer only
 // after the exact signed event is read back from authenticated native history.
 // posted is intentionally not loaded from a disk boolean; restart rechecks it.
 void observePosted(const Record& record){
  if(!record.message.startsWith("PGN/SOCIAL/EVENT/1\n")||record.object.value("sender_script").toString()!=context.identity.subject)return;
  for(auto it=operations.begin();it!=operations.end();++it){
   if(it->message!=record.message||it->signature!=record.signature||it->confirmed||it->posted)continue;
   it->posted=true;it->local=true;finish(it.key(),SendOutcome::Posted,"Posted on this node · recipient delivery not confirmed");break;
  }
 }
 void receive(QJsonArray rows,int index,std::function<void(QString)> done){
  if(index>=rows.size()){if(decisionsDirty){decisionsDirty=false;resolveDecisions();}done({});return;}
  const auto row=rows[index].toObject();const auto message=row.value("canonical_message").toString().toUtf8();const auto signature=row.value("signature").toString();const auto body=fields(message);const auto script=body.value("sender_script").toString();
  const auto invalid=signingRequestError({context.identity.genesis,script,body.value("signing_address").toString()},message,QDateTime::currentMSecsSinceEpoch(),EnvelopeUse::StoredVerification);
  if(!invalid.isEmpty()||signature.isEmpty()||signature.size()>512){done("Social page contains a malformed proof.");return;}
  // A decision about the chat: kept apart from the conversations, so that it never pushes a message out of them.
  const bool decision=message.startsWith("PGN/SOCIAL/EVENT/1\n")&&body.value("channel").toString()==gov::channelId();
  // A profile picture: kept apart too, on its own shelf.
  const bool face=message.startsWith("PGN/SOCIAL/EVENT/1\n")&&body.value("channel").toString()==faces::channelId();
  const bool announcement=message.startsWith("PGN/SOCIAL/EVENT/1\n")&&body.value("channel").toString()==news::channel;
  if(decision){const auto known=decisions.constFind(body.value("event_id").toString());
   if(known!=decisions.cend()&&known->verified){observePosted({message,signature,body});receive(rows,index+1,std::move(done));return;}}
  const auto key=hash(message);
  if(announcement){const auto saved=newsProofs.constFind(body.value("event_id").toString());
   if(saved!=newsProofs.cend()&&saved->message==message&&saved->signature==signature){receive(rows,index+1,std::move(done));return;}}
  if(face&&faceSeen.contains(key)){observePosted({message,signature,body});receive(rows,index+1,std::move(done));return;}
  if(records.contains(key)){if(records[key].signature!=signature){done("Conflicting Social proof bytes.");return;}observePosted(records[key]);receive(rows,index+1,std::move(done));return;}
  if(marks.contains(key)){observePosted(marks[key]);receive(rows,index+1,std::move(done));return;}
  const QPointer<CoreSocialService> weak(owner);const auto e=epoch;
  crypto.verify(script,message,signature,[weak,e,rows,index,message,signature,body,key,decision,face,announcement,done=std::move(done)](bool valid,QString reason)mutable{
   if(!weak||!weak->impl_->running||weak->impl_->epoch!=e)return;auto& p=*weak->impl_;
   if(announcement){if(valid&&p.admitNews(message,signature,body,QDateTime::currentMSecsSinceEpoch()))p.newsSave=true;p.receive(rows,index+1,std::move(done));return;}
   if(!valid){done(reason.isEmpty()?QString("Social signature refused."):reason);return;}
   if(body.value("created_ms").toInteger()>p.pictureTime)++p.recordsSincePicture;
   if(p.voteTime>0&&body.value("created_ms").toInteger()>p.voteTime)++p.voteRecords;
   if(const auto mine=p.faces.constFind(p.context.identity.subject);mine!=p.faces.cend()&&body.value("created_ms").toInteger()>mine->time)++p.faceRecords;
   if(face){if(p.faceSeen.size()>8000)p.faceSeen.clear();p.faceSeen.insert(key);p.observePosted({message,signature,body});p.admitFace(body);p.receive(rows,index+1,std::move(done));return;}
   if(decision){p.observePosted({message,signature,body});if(p.admitDecision(message,signature,body))p.decisionsDirty=true;p.receive(rows,index+1,std::move(done));return;}
   // A receipt for a decision (older Horizons send one) settles the pending decision below and is not kept: only
   // conversations fill the bounded history.
   // What travels beside a channel goes to its own shelf, bounded apart: reactions in number push no message out.
   // Only what reads as reactions or as a preview is kept there.
   if(beside(body.value("channel").toString())){
    const Record mark{message,signature,body};p.observePosted(mark);
    const auto text=QString::fromUtf8(QByteArray::fromBase64(body.value("bbcode_b64").toString().toLatin1()));
    if(message.startsWith("PGN/SOCIAL/EVENT/1\n")&&(!chatReactions(text).isEmpty()||(body.value("parents").toArray().size()==1&&preview::decode(text)))){
     p.marks.insert(key,mark);p.keep(mark);
     while(p.marks.size()>MarkRecords){auto oldest=p.marks.begin();for(auto it=p.marks.begin();it!=p.marks.end();++it)if(it->object.value("created_ms").toInteger()<oldest->object.value("created_ms").toInteger())oldest=it;p.retire(oldest.key(),*oldest);p.marks.erase(oldest);}}
    p.receive(rows,index+1,std::move(done));return;}
   const bool kept=!body.value("channel").toString().startsWith("sys/");
   if(kept){p.records.insert(key,{message,signature,body});p.observePosted(p.records[key]);p.keep(p.records[key]);}
   if(message.startsWith("PGN/SOCIAL/RECEIPT/1\n")&&body.value("recipient_script").toString()==p.context.identity.subject&&body.value("sender_script").toString()!=p.context.identity.subject){
    for(auto it=p.operations.begin();it!=p.operations.end();++it)if(fields(it->message).value("event_id")==body.value("event_id")&&fields(it->message).value("channel")==body.value("channel")){it->confirmed=true;it->receipt=message;it->receiptSignature=signature;const auto id=it.key();
     p.saveThen([id](Impl& p,QString saved){if(saved.isEmpty())p.finish(id,SendOutcome::Accepted,"Delivered · signed peer receipt verified");else p.report(saved);});break;}
   }
   while(p.records.size()>VisibleRecords){auto oldest=p.records.begin();for(auto it=p.records.begin();it!=p.records.end();++it)if(it->object.value("created_ms").toInteger()<oldest->object.value("created_ms").toInteger())oldest=it;p.retire(oldest.key(),*oldest);p.records.erase(oldest);}p.receive(rows,index+1,std::move(done));
  });
 }
 void poll(){
  if(!running||reading||!rpc)return;reading=true;const QPointer<CoreSocialService> weak(owner);const auto e=epoch;
  rpc(CoreSocialCall::ReadEvents,{generation,cursor,50},[weak,e](QJsonValue value,QString failure){if(!weak||!weak->impl_->running||weak->impl_->epoch!=e)return;auto& p=*weak->impl_;const auto v=value.toObject();
   if(failure.isEmpty()&&v.value("genesis").toString()==p.context.identity.genesis&&v.value("loading").toBool()){
    p.reading=false;p.ready=false;p.report("Loading verified Social history…");p.finishNewsRefresh(p.error);return;
   }
   if(!failure.isEmpty()||v.value("genesis").toString()!=p.context.identity.genesis||!v.value("records").isArray()||v.value("records").toArray().size()>50||!hexField(v.value("generation").toString(),64)||v.value("next_cursor").toInteger(-1)<0){p.reading=false;p.ready=false;p.report(failure.isEmpty()?QString("Social history response is invalid."):failure);p.finishNewsRefresh(p.error);return;}
   const auto gen=v.value("generation").toString();if(!p.generation.isEmpty()&&p.generation!=gen){p.records.clear();p.marks.clear();p.receipting.clear();for(auto& op:p.operations)if(!op.confirmed){op.local=false;op.posted=false;}p.historyNotice="History source restarted with a new generation.";}
   if(v.value("reset").toBool())p.historyNotice="Earlier history is outside this relay's retained window.";
   p.receive(v.value("records").toArray(),0,[weak,e,v,gen](QString error){if(!weak||!weak->impl_->running||weak->impl_->epoch!=e)return;auto& p=*weak->impl_;p.reading=false;if(!error.isEmpty()){p.ready=false;p.report(error);p.finishNewsRefresh(error);return;}
    const auto next=v.value("next_cursor").toInteger();const bool more=v.value("more").toBool();const bool notify=!p.ready||p.generation!=gen||p.cursor!=next||!p.error.isEmpty()||p.behind!=more;p.generation=gen;p.cursor=next;p.ready=true;p.error.clear();p.behind=more;
    p.settleFaces();if(notify)p.changed();
    if(v.value("more").toBool())QTimer::singleShot(0,weak,[weak]{if(weak)weak->impl_->poll();});
    else{if(p.newsRefreshing)p.updateNews();for(const auto& r:p.records){const auto count=p.receipting.size();p.receiptFor(r);if(p.receipting.size()>count)break;}}
   });
  });
  rpc(CoreSocialCall::ReadPeers,{},[weak,e](QJsonValue value,QString failure){
   if(!weak||!weak->impl_->running||weak->impl_->epoch!=e)return;
   auto& p=*weak->impl_;const auto v=value.toObject();
   if(!failure.isEmpty()||v.value("genesis").toString()!=p.context.identity.genesis||!v.value("relay_peers").isArray()
      ||v.value("relay_peers").toArray().size()>1024){if(p.newsPeers){p.newsPeers=false;p.changed();}return;}
   const auto links=v.value("relay_peers").toArray();
   QSet<qint64> peers;for(const auto& entry:links){const auto link=entry.toObject();const auto id=link.value("node_id").toInteger(-1);if(id>=0&&link.value("matching_capability").toBool())peers.insert(id);}
   const bool hasPeer=!peers.isEmpty();if(p.peers!=peers.size()||p.newsPeers!=hasPeer){p.newsPeers=hasPeer;p.peers=peers.size();p.changed();}
  });
 }
 Snapshot snapshot(ReadRequest request)const{
  // Carry the existing authenticated native continuity token to the UI. A
  // refresh returns the latest page, not a deletion of earlier loaded pages.
  Snapshot out;out.identity=context.identity;out.section=request.section;out.authenticated=ready;out.source="PGN native relay · wallet signatures verified";out.observedUtc=QDateTime::currentDateTimeUtc();const auto channel=channelOf(request.channel);out.channel=channel;out.connection=ConnectionSummary{context.networkLabel,peers};
  // Every channel is listed with what waits there: messages from others that
  // are newer than the reader's mark. A channel never opened has no mark and counts nothing.
  // The rail, and what is shown, follow the decisions read so far; without any, the channels Horizon ships with.
  const auto& rules=*governance;
  const auto shown=[&rules](const Record& r){const auto& v=r.object;return rules.shows(v.value("event_id").toString(),v.value("sender_script").toString(),v.value("channel").toString(),v.value("created_ms").toInteger());};
  const auto rolesOf=[&rules](const QString& script){QStringList ids;for(const auto& role:rules.rolesOf(script)){if(ids.size()>=32)break;ids<<role.id;}return ids;};
  const auto textOf=[](const Record& r){return QString::fromUtf8(QByteArray::fromBase64(r.object.value("bbcode_b64").toString().toLatin1()));};
  // A correction: an ordinary message that answers one of its author's and starts with the mark.
  const auto correction=[&textOf](const Record& r){return !r.object.value("parents").toArray().isEmpty()&&textOf(r).startsWith(chatEditMark());};
  QVector<Channel> directory;for(const auto& room:rules.directory())directory.append({room.id,room.name,room.topic,0,room.category.isEmpty()?QString{}:rules.categories.value(room.category).name});
  if(!rules.rooms.contains(context.channel))directory.prepend({context.channel,context.channel,{}});
  for(const auto& r:records){if(!r.message.startsWith("PGN/SOCIAL/EVENT/1\n")||r.object.value("sender_script").toString()==context.identity.subject)continue;
   const auto mark=request.readMarks.constFind(r.object.value("channel").toString());if(mark==request.readMarks.cend()||r.object.value("created_ms").toInteger()<=*mark||!shown(r)||correction(r))continue;
   for(auto& entry:directory)if(entry.id==mark.key()){if(entry.unread<100000)++entry.unread;break;}}
  const auto silent=rules.rooms.contains(channel)?rules.sendRefusal(context.identity.subject,channel,QDateTime::currentMSecsSinceEpoch()):QString{};
  {const auto quiet=rules.rooms.contains(channel)?rules.reactRefusal(context.identity.subject,channel,QDateTime::currentMSecsSinceEpoch()):QString{};
   out.chatReact=SendAvailability{ready&&!outboxBad&&quiet.isEmpty(),outboxBad?QString("Pending-message file needs attention; existing file preserved."):quiet};}
  out.channels=directory;out.chatSend=SendAvailability{ready&&!outboxBad&&silent.isEmpty(),outboxBad?QString("Pending-message file needs attention; existing file preserved."):!silent.isEmpty()?silent:QString("Wallet-signed publication; recipient delivery is confirmed separately.")};
  out.chatHistoryGeneration=generation;QVector<Record> visible;QMap<QString,QDateTime> authors;
  // Memory first, then what was read back from the disk and is not in memory.
  QVector<Record> held;held.reserve(records.size()+recalled.size());for(const auto& r:records)held.append(r);for(auto it=recalled.cbegin();it!=recalled.cend();++it)if(!records.contains(it.key()))held.append(*it);
  for(const auto& r:held)if(r.message.startsWith("PGN/SOCIAL/EVENT/1\n")&&r.object.value("channel").toString()==channel&&shown(r)){visible.append(r);const auto script=r.object.value("sender_script").toString();const auto time=QDateTime::fromMSecsSinceEpoch(r.object.value("created_ms").toInteger(),Qt::UTC);if(!authors.contains(script)||authors[script]<time)authors[script]=time;}
  // The latest correction by a message's own author replaces its text and leaves the list. One that corrects a
  // message which is hidden here stays hidden with it; one whose message this node never read shows as it is.
  // What was written beside this channel. Reactions are counted under their message: for each member and each
  // emoji, their latest word. Not the word of a member who was hidden then (banned, timed out), nor of one the channel
  // does not let react, nor a reaction a moderator took down. Previews: for each message, the latest one its own
  // author sent, in the minutes that follow the message; one sent by anyone else counts for nothing, so nobody can put
  // words or a picture under another member's message.
  struct Said{qint64 time{};QString id;bool on{};int place{};};QHash<QString,QMap<QString,QHash<QString,Said>>> reacted;   // place: its rank in the signed message that carried it
  struct Carried{qint64 time{};QString id,text;};QHash<QString,Carried> previews;
  {const auto sideChannel=chatSideChannel(channel);
   QHash<QString,QPair<QString,qint64>> writer;for(const auto& r:visible)writer.insert(r.object.value("event_id").toString(),{r.object.value("sender_script").toString(),r.object.value("created_ms").toInteger()});
   const auto read=[&](const Record& r){
    const auto& v=r.object;if(v.value("channel").toString()!=sideChannel)return;
    const auto who=v.value("sender_script").toString();const auto time=v.value("created_ms").toInteger();const auto id=v.value("event_id").toString();const auto text=textOf(r);
    if(text.startsWith(chatPreviewMark())){
     const auto target=writer.constFind(v.value("parents").toArray().first().toString());
     if(target!=writer.cend()&&target->first==who&&time>=target->second&&time<=target->second+PreviewLateMs&&rules.shows(id,who,channel,time)){
      auto& slot=previews[target.key()];if(slot.id.isEmpty()||time>slot.time||(time==slot.time&&id>slot.id))slot={time,id,text};}
     return;}
    if(!rules.reacts(who,channel,time))return;
    int place=0;
    for(const auto& mark:chatReactions(text)){
     const int rank=place++;const auto target=writer.constFind(mark.message);
     if(target==writer.cend()||time<target->second-ReactionEarlyMs||rules.reactionRemoved(mark.message,who,mark.emoji,time))continue;
     auto& said=reacted[mark.message][mark.emoji][who];
     if(said.id.isEmpty()||time>said.time||(time==said.time&&id>=said.id))said={time,id,mark.on,rank};}};   // in one message, the last word wins
   for(const auto& r:marks)read(r);
   for(auto it=recalled.cbegin();it!=recalled.cend();++it)if(!marks.contains(it.key()))read(*it);}
  struct Edit{qint64 time{};QString id,text;};QHash<QString,Edit> edits;QSet<QString> unfolded;
  {QHash<QString,QString> authorOf,everyone;for(const auto& r:visible)authorOf.insert(r.object.value("event_id").toString(),r.object.value("sender_script").toString());
   for(const auto& r:held)if(r.message.startsWith("PGN/SOCIAL/EVENT/1\n"))everyone.insert(r.object.value("event_id").toString(),r.object.value("sender_script").toString());
   QVector<Record> kept;kept.reserve(visible.size());
   for(const auto& r:visible){
    if(!correction(r)){kept.append(r);continue;}
    const auto& v=r.object;const auto target=v.value("parents").toArray().first().toString(),who=v.value("sender_script").toString(),id=v.value("event_id").toString();
    const auto text=textOf(r).mid(chatEditMark().size()).trimmed();const auto time=v.value("created_ms").toInteger();
    if(authorOf.value(target)==who&&!text.isEmpty()){auto& edit=edits[target];if(edit.id.isEmpty()||time>edit.time||(time==edit.time&&id>edit.id))edit={time,id,text};continue;}
    if(everyone.value(target)==who||rules.removed(target,who))continue;   // its message was removed or is hidden (removed: even when this computer no longer holds it)
    if(!everyone.contains(target))unfolded.insert(id); // its message is older than what this node holds
    kept.append(r);}
   visible=std::move(kept);}
  std::sort(visible.begin(),visible.end(),[](const Record& a,const Record& b){const auto x=a.object.value("created_ms").toInteger(),y=b.object.value("created_ms").toInteger();return x==y?a.object.value("event_id").toString()<b.object.value("event_id").toString():x<y;});
  int end=visible.size();if(!request.cursor.isEmpty()){end=-1;for(int i=0;i<visible.size();++i)if(visible[i].object.value("event_id").toString()==request.cursor){end=i;break;}if(end<0)end=0;}
   int begin=qMax(0,end-qBound(1,request.limit,100));
   // The page after the cursor: for a reader coming down again from far back. A cursor this node no longer holds
   // gives an empty page, and the reader goes back to the latest messages.
   const bool after=request.newer&&!request.cursor.isEmpty();
   if(after){bool found=false;for(const auto& r:visible)if(r.object.value("event_id").toString()==request.cursor){found=true;break;}
    begin=found?end+1:int(visible.size());end=int(qMin(qsizetype(begin)+qBound(1,request.limit,100),visible.size()));out.newerRemain=end<visible.size();}
   for(int i=begin;i<end;++i){const auto& v=visible[i].object;Entry entry;entry.id=v.value("event_id").toString();entry.authorId=v.value("sender_script").toString();entry.author=displayName(entry.authorId);entry.createdUtc=QDateTime::fromMSecsSinceEpoch(v.value("created_ms").toInteger(),Qt::UTC);entry.body=QString::fromUtf8(QByteArray::fromBase64(v.value("bbcode_b64").toString().toLatin1()));entry.bbcode=true;for(const auto parent:v.value("parents").toArray())entry.parents.append(parent.toString());entry.nameColor=rules.nameColor(entry.authorId);entry.pinned=rules.pinned(channel,entry.id);
    if(const auto edit=edits.constFind(entry.id);edit!=edits.cend()){entry.body=edit->text;entry.edited=true;}
    else if(unfolded.contains(entry.id)){entry.body=entry.body.mid(chatEditMark().size()).trimmed();entry.edited=true;entry.parents.clear();}
    if(const auto under=reacted.constFind(entry.id);under!=reacted.cend()){
     struct Shown{qint64 first{};Reaction r;};QVector<Shown> list;
     for(auto emoji=under->cbegin();emoji!=under->cend();++emoji){
      // Several reactions signed together bear one time: among them, the order in which they were clicked.
      QVector<QPair<qint64,QString>> members;for(auto member=emoji->cbegin();member!=emoji->cend();++member)if(member->on)members.append({member->time*64+qBound(0,member->place,63),member.key()});
      if(members.isEmpty())continue;std::sort(members.begin(),members.end());
      Reaction r;r.id=emoji.key();r.count=QString::number(members.size());QStringList names;
      // A member without a public name is told as the interface tells them everywhere ("Miner 1a2b…9f0e"), never by the letters of their code.
      const auto told=[this](const QString& script){const auto name=displayName(script);return name!=script||script.size()<12?name:QString("Miner ")+script.mid(script.startsWith(QLatin1String("0014"))&&script.size()==44?4:0,4)+QString::fromUtf8("\u2026")+script.right(4);};
      for(const auto& member:members){if(member.second==context.identity.subject)r.selected=true;if(names.size()<10)names<<(member.second==context.identity.subject?QString("You"):told(member.second).left(40));if(r.who.size()<50){r.who<<member.second;r.names<<displayName(member.second);}}
      r.label=(names.join(", ")+(members.size()>names.size()?QString(" and %1 more").arg(members.size()-names.size()):QString{})).left(ChatReactionLabel);
      list.append({members.first().first,r});}
     std::sort(list.begin(),list.end(),[](const Shown& a,const Shown& b){return a.first!=b.first?a.first<b.first:a.r.id<b.r.id;});
     if(!list.isEmpty()){QVector<Reaction> cells;for(const auto& one:list){if(cells.size()>=ChatReactionKinds)break;cells.append(one.r);}entry.reactions=cells;}}
    // The preview holds only if the message, as it reads now, still shows the link.
    if(const auto carried=previews.constFind(entry.id);carried!=previews.cend())if(auto told=preview::decode(carried->text);told&&preview::holds(entry.body,told->url)){told->id=carried->id;entry.preview=*told;}
    out.entries.append(entry);}if(begin>0&&!after)out.nextCursor=visible[begin].object.value("event_id").toString();
   QVector<Participant> members{{context.identity.subject,displayName(context.identity.subject),"You",rolesOf(context.identity.subject)}};for(auto it=authors.begin();it!=authors.end()&&members.size()<200;++it)if(it.key()!=context.identity.subject)members.append({it.key(),displayName(it.key()),"Last message "+it.value().toLocalTime().toString("HH:mm"),rolesOf(it.key()),it.value().toMSecsSinceEpoch()});out.participants=members;
   // Everyone the settings window may name: the owners, whoever holds a role or a sanction, whoever wrote anywhere.
   // With, for each, when they last wrote in any channel this node still holds.
   QHash<QString,qint64> lastAny;for(const auto& r:records)if(r.message.startsWith("PGN/SOCIAL/EVENT/1\n")&&!r.object.value("channel").toString().startsWith("sys/")){
    const auto who=r.object.value("sender_script").toString();const auto at=r.object.value("created_ms").toInteger();if(at>lastAny.value(who))lastAny.insert(who,at);}
   const auto seen=[&lastAny](const QString& script){const auto at=lastAny.value(script);if(at<=0)return QString{};
    const auto when=QDateTime::fromMSecsSinceEpoch(at).toLocalTime();return "Last message "+when.toString(when.date()==QDate::currentDate()?"HH:mm":"d MMM");};
   QSet<QString> listed;const auto person=[&](const QString& script){if(!gov::memberText(script)||listed.contains(script)||out.people.size()>=500)return;listed.insert(script);out.people.append({script,displayName(script),seen(script),rolesOf(script)});};
   person(context.identity.subject);for(const auto& root:rules.owners)person(root);
   for(auto it=rules.grants.cbegin();it!=rules.grants.cend();++it)person(it.key());
   for(auto it=rules.bans.cbegin();it!=rules.bans.cend();++it)person(it.key());
   for(auto it=rules.mutes.cbegin();it!=rules.mutes.cend();++it)person(it.key());
   for(auto it=rules.wipes.cbegin();it!=rules.wipes.cend();++it)person(it.key());
   for(const auto& r:records)if(r.message.startsWith("PGN/SOCIAL/EVENT/1\n"))person(r.object.value("sender_script").toString());
   out.governance=governance;out.faces=facesShown;out.verifiedNativePeople=names.presentation(context.identity);return out;
 }
};
CoreSocialService::CoreSocialService(CoreSocialContext c,CoreSocialCrypto k,CoreSocialRpc r,QString path,QObject* parent):QObject(parent),impl_(std::make_unique<Impl>(this,std::move(c),std::move(k),std::move(r),std::move(path))){}
CoreSocialService::~CoreSocialService(){stop();}
const Identity& CoreSocialService::identity()const{return impl_->context.identity;}
const news::Feed* CoreSocialService::newsFeed()const{return &impl_->newsFeed;}
void CoreSocialService::start(){auto& p=*impl_;if(p.running)return;if(!p.validContext()){p.report("Verified Social wallet context is unavailable.");return;}p.running=true;++p.epoch;p.behind=true;p.facesWaiting.clear();p.startedMs=QDateTime::currentMSecsSinceEpoch();p.decisionsRead=p.checkingSaved=p.picturing=p.resolving=p.resolveAgain=false;p.pictureDue=p.pictureHold=0;p.readDecisions();p.voting=false;p.voteRecords=0;p.faceSending=false;p.faceParts.clear();p.faceSeen.clear();p.faceRecords=0;p.faceResend=900+int(QRandomGenerator::global()->bounded(300));p.readFaces();p.recalling=false;p.recallQueue.clear();p.recallThen=nullptr;p.recalled.clear();p.recalledDownTo.clear();p.archiveWaiting.clear();p.readArchive();p.nameClock.start();p.nextNames=0;p.nameReading=false;p.outboxRead=false;p.unsaved.clear();p.starting.clear();const QPointer<CoreSocialService> weak(this);const auto e=p.epoch;
 // The pending messages are read by the worker; the chat starts reading the node once they are known.
 p.newsWrites=0;p.newsPeers=false;p.checkNewsClock();p.loadNews();
 p.loadThen([weak,e](Impl& p){p.checkSaved(p.operations.keys(),0,[weak,e]{if(!weak||!weak->impl_->running||weak->impl_->epoch!=e)return;auto& p=*weak->impl_;p.clock.start();p.poll();p.retry();p.pollNames();});});}
void CoreSocialService::stop(){auto& p=*impl_;if(!p.running)return;p.running=false;++p.epoch;p.clock.stop();
 p.newsBoundary.stop();p.newsFeed.update({});p.finishNewsRefresh("Social connection changed.");for(const auto& id:p.newsPending.keys())p.finishNews(id,"Social connection changed. Your draft is kept here.");
 // The pages that were waiting for the disk are answered: the connection is closed.
 {p.recalling=false;auto then=std::move(p.recallThen);p.recallThen=nullptr;auto queue=std::move(p.recallQueue);p.recallQueue.clear();if(then)then();for(auto& one:queue)one();}
 p.nameReading=false;++p.nameLookup;p.names.clear();const auto ids=p.waiting.keys();for(const auto& id:ids)p.finish(id,SendOutcome::Uncertain,"Social connection changed; pending message preserved.");
 auto held=std::move(p.starting);p.starting.clear();for(auto& one:held)if(one.done)one.done({one.request.identity,one.request.channel,one.request.requestId,SendOutcome::Uncertain,{},"Social connection changed; draft retained."});}
Services CoreSocialService::services(){Services out;const QPointer<CoreSocialService> weak(this);
 out.readNews=[weak](Identity identity){return weak&&identity==weak->impl_->context.identity?weak->impl_->readNews():news::View{};};
 out.writeNews=[weak](Identity identity,news::Request request,std::function<void(QString)> done){
  if(weak)weak->impl_->writeNews(std::move(identity),std::move(request),std::move(done));else done("Social connection closed. Your draft is kept here.");};
 out.refreshNews=[weak](Identity identity,std::function<void(QString)> done){
  if(!weak||identity!=weak->identity()||!weak->impl_->running||!weak->impl_->rpc){done("Waiting for the verified Social connection.");return;}
  auto& p=*weak->impl_;if(p.newsRefreshing){done("News is already refreshing.");return;}
  p.newsRefreshing=std::move(done);p.poll();};
 out.read=[weak](ReadRequest request,Services::Reply done){if(!weak){done({},"Social connection closed.");return;}auto& p=*weak->impl_;if(request.identity!=p.context.identity||request.limit<1||request.limit>100){done({},"Social identity or page mismatch.");return;}if(request.section==Section::Miners){if(weak->leaderboard)weak->leaderboard(request,std::move(done));else done({},"Authenticated per-miner counters are not available yet.");return;}if(request.section!=Section::Chat){done({},"This section is deferred.");return;}if(!p.ready){done({},p.error.isEmpty()?QString("Connecting to the native Social relay…"):p.error);return;}p.page(std::move(request),std::move(done));};
 out.setFace=[weak](FaceRequest request,std::function<void(FaceResult)> done){if(weak)weak->impl_->setFace(std::move(request),std::move(done));else done({request.identity,request.requestId,false,"The chat connection closed."});};
 out.searchChat=[weak](ChatSearchRequest request,std::function<void(ChatSearchResult)> done){if(weak)weak->impl_->search(std::move(request),std::move(done));else{ChatSearchResult closed;closed.error="The chat connection closed.";done(std::move(closed));}};
 out.govern=[weak](GovernRequest request,std::function<void(GovernResult)> done){if(weak)weak->impl_->govern(std::move(request),std::move(done));else done({request.identity,request.requestId,false,"The chat connection closed.",{}});};
 out.sendChat=[weak](SendRequest request,std::function<void(SendResult)> done){if(weak)weak->impl_->send(std::move(request),std::move(done));else done({request.identity,request.channel,request.requestId,SendOutcome::Uncertain,{},"Social connection closed; draft preserved."});};return out;
}
} // namespace pgn::social
