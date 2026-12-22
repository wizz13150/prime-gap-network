#include "social/social_core_service.h"
#include "social/social_channels.h"
#include "social/social_governance.h"
#include "social/social_signing_contract.h"
#include "social/social_public_names.h"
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
#include <algorithm>
#include <cstring>

namespace pgn::social {
namespace {
constexpr int OutboxBytes=2*1024*1024,RetainedOperations=128,VisibleRecords=1000;
QString hash(const QByteArray& bytes){return QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex());}
QString nonce(){QByteArray b(32,Qt::Uninitialized);for(int i=0;i<32;i+=4){auto n=QRandomGenerator::system()->generate();memcpy(b.data()+i,&n,4);}return QString::fromLatin1(b.toHex());}
QByteArray envelope(const QByteArray& domain,const QJsonObject& object){return domain+'\n'+canonical(object);}
QJsonObject fields(const QByteArray& message){return QJsonDocument::fromJson(message.mid(message.indexOf('\n')+1)).object();}
bool requestId(const QString& s){return QRegularExpression("^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$").match(s).hasMatch();}
}
struct CoreSocialService::Impl {
 CoreSocialService* owner;CoreSocialContext context;CoreSocialCrypto crypto;CoreSocialRpc rpc;QString path;
 QTimer clock;bool running{},reading{},submitting{},ready{},outboxBad{};quint64 epoch{};
 QString generation,error,historyNotice; qint64 cursor{};int peers{};
  PublicNames names;QElapsedTimer nameClock;bool nameReading{};quint64 nameLookup{};qint64 nextNames{};QString nameError;
 struct Record{QByteArray message;QString signature;QJsonObject object;};
 struct Operation{QString digest;QByteArray message;QString signature;bool local{},confirmed{};QByteArray receipt;QString receiptSignature;bool rejected{},posted{};};
 struct Waiting{SendRequest request;std::function<void(SendResult)> done;QPointer<QTimer> timer;};
 QMap<QString,Record> records;QMap<QString,Operation> operations;QMap<QString,QVector<Waiting>> waiting;
 QSet<QString> receipting;
 // ---- Roles, channels, sanctions, removed messages: signed decisions read from the relay like any message, kept on
 // disk, and resolved the same way by every Horizon (social_governance.h). Nothing here trusts the interface. ----
 struct Decision{QByteArray message;QString signature;bool verified{};int tries{};qint64 retryAt{};};
 QMap<QString,Decision> decisions;QMap<QString,gov::Event> rulings;std::shared_ptr<const gov::State> governance;
 QString decisionsPath;QThreadPool worker;bool decisionsRead{},decisionsDirty{},checkingSaved{},picturing{},resolving{},resolveAgain{};
 qint64 startedMs{},pictureDue{},pictureHold{},pictureTime{},recordsSincePicture{};int savedChecked{};
 using SavedRows=QVector<QPair<QByteArray,QString>>;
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
 QVector<gov::Event> knownRulings()const{QVector<gov::Event> out;out.reserve(rulings.size());for(const auto& e:rulings)out<<e;return out;}
 bool pendingSaved()const{for(const auto& row:decisions)if(!row.verified&&row.tries<5)return true;return false;}
 // The state is computed again from everything known, away from the interface; one computation at a time.
 void resolveDecisions(){
  if(resolving){resolveAgain=true;return;}
  resolving=true;
  aside([events=knownRulings(),owners=context.owners]{return std::make_shared<const gov::State>(gov::resolve(events,owners));},
        [](Impl& p,std::shared_ptr<const gov::State> state,bool current){if(current)p.resolved(std::move(state));});
 }
 void resolved(std::shared_ptr<const gov::State> state){
  resolving=false;
  const bool newPicture=state->snapshotId!=governance->snapshotId||state->snapshotAt!=governance->snapshotAt;
  // An owner's picture replaces what came before it: the older decisions are forgotten, here and on disk.
  qint64 seen=0;
  for(auto it=rulings.begin();it!=rulings.end();){
   const bool part=it->snapParts>0&&state->snapshotAt>0&&it->snapAt==state->snapshotAt&&it->snapId==state->snapshotId&&context.owners.contains(it->author);
   if(part)seen=qMax(seen,it->time);
   const bool old=state->snapshotAt>0&&!part&&(it->snapParts>0?it->snapAt<state->snapshotAt:it->time<=state->snapshotAt);
   if(old){decisions.remove(it.key());it=rulings.erase(it);}else ++it;}
  while(rulings.size()>gov::MaxEvents){auto oldest=rulings.begin();for(auto it=rulings.begin();it!=rulings.end();++it)if(it->time<oldest->time)oldest=it;decisions.remove(oldest.key());rulings.erase(oldest);}
  if(newPicture)recordsSincePicture=0;
  pictureTime=seen;governance=std::move(state);saveDecisions();changed();
  if(resolveAgain){resolveAgain=false;resolveDecisions();}
 }
 // A message of the decisions' channel whose signature was checked. True when it adds to what is known.
 bool admitDecision(const QByteArray& message,const QString& signature,const QJsonObject& body){
  const auto id=body.value("event_id").toString();
  if(rulings.contains(id))return false;
  const auto event=gov::decode(id,body.value("sender_script").toString(),body.value("created_ms").toInteger(),QString::fromUtf8(QByteArray::fromBase64(body.value("bbcode_b64").toString().toLatin1())));
  // Not a decision this version reads, a picture not signed by an owner, or something the current picture already replaced.
  if(!event||(event->snapParts>0&&!context.owners.contains(event->author))
     ||(event->snapParts>0?event->snapAt<governance->snapshotAt:event->time<=governance->snapshotAt)){decisions.remove(id);return false;}
  rulings.insert(id,*event);decisions.insert(id,{message,signature,true});return true;
 }
 void saveDecisions(){
  if(decisionsPath.isEmpty()||!decisionsRead)return;   // never write over a file that was not read yet
  worker.start([file=decisionsPath,genesis=context.identity.genesis,rows=decisions]{
   QJsonArray list;for(const auto& row:rows)list.append(QJsonObject{{"message",QString::fromUtf8(row.message)},{"signature",row.signature}});
   const auto bytes=QJsonDocument(QJsonObject{{"schema",1},{"genesis",genesis},{"decisions",list}}).toJson(QJsonDocument::Compact);
   QDir().mkpath(QFileInfo(file).absolutePath());QSaveFile f(file);if(f.open(QIODevice::WriteOnly)&&f.write(bytes)==bytes.size())f.commit();
  });
 }
 void readDecisions(){
  if(decisionsPath.isEmpty()){decisionsRead=true;return;}
  aside([file=decisionsPath,genesis=context.identity.genesis,now=QDateTime::currentMSecsSinceEpoch()]{
   SavedRows rows;QFile f(file);
   if(!f.open(QIODevice::ReadOnly)||f.size()>48*1024*1024)return rows;
   const auto root=QJsonDocument::fromJson(f.readAll()).object();
   if(root.value("schema").toInt()!=1||root.value("genesis").toString()!=genesis)return rows;
   for(const auto entry:root.value("decisions").toArray()){
    if(rows.size()>=gov::MaxEvents)break;
    const auto message=entry.toObject().value("message").toString().toUtf8();const auto signature=entry.toObject().value("signature").toString();const auto body=fields(message);
    // Kept only what has the exact shape of a signed message of the decisions' channel; its signature is checked next.
    if(message.startsWith("PGN/SOCIAL/EVENT/1\n")&&body.value("channel").toString()==gov::channelId()&&!signature.isEmpty()&&signature.size()<=512
       &&signingRequestError({genesis,body.value("sender_script").toString(),body.value("signing_address").toString()},message,now,EnvelopeUse::StoredVerification).isEmpty())rows.append({message,signature});
   }
   return rows;
  },[](Impl& p,SavedRows rows,bool current){
   if(!current)return;
   for(const auto& row:rows){const auto id=fields(row.first).value("event_id").toString();if(!p.decisions.contains(id))p.decisions.insert(id,{row.first,row.second,false});}
   p.decisionsRead=true;p.checkSavedDecision();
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
 static Decided decide(const QVector<gov::Event>& known,const QSet<QString>& owners,const QString& me,const QJsonArray& wanted,qint64 now){
  Decided out;
  if(wanted.isEmpty()||wanted.size()>gov::MaxOps){out.refusal="Nothing to decide.";return out;}
  for(const auto op:wanted)if(!op.isObject()||!gov::opError(op.toObject()).isEmpty()){out.refusal="This decision is not well formed.";return out;}
  const auto before=gov::resolve(known,owners);
  out.at=qMax(now,before.latest+1);
  out.all=gov::preserving(known,owners,me,wanted,out.at,&out.lost);for(const auto op:wanted)out.all.append(op);
  auto probe=known;const QString id(64,'f');probe.append(gov::Event{id,me,out.at,out.all});
  const auto after=gov::resolve(probe,owners);
  for(const auto op:out.all){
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
  aside([known=knownRulings(),owners=context.owners,me=context.identity.subject,wanted=request.decisions,now=QDateTime::currentMSecsSinceEpoch()]{return decide(known,owners,me,wanted,now);},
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
  if(!ready||picturing||resolving||decisionsDirty||!decisionsRead||pendingSaved()||outboxBad||!context.owners.contains(me))return;
  const auto now=QDateTime::currentMSecsSinceEpoch();const auto& s=*governance;
  if(now<pictureHold||now-startedMs<15*60000){pictureDue=0;return;}   // let the history arrive first
  const qint64 age=now-s.snapshotAt,hour=3600000;
  const bool fresh=s.events>0&&(s.snapshotAt==0||age>=6*hour||(s.events>=200&&age>=hour));
  const bool leaving=s.snapshotAt>0&&recordsSincePicture>=1200;   // the relays are about to drop the picture itself
  const auto at=qMax(s.snapshotAt+1,qMin(s.latest,now-600000));
  if((!fresh&&!leaving)||at>now-600000){pictureDue=0;return;}
  if(!pictureDue){pictureDue=now+qint64(QRandomGenerator::global()->bounded(5,600))*1000;return;}   // the owners do not all answer at once
  if(now<pictureDue)return;
  pictureDue=0;picturing=true;
  aside([state=governance,now]{
   QVector<QJsonArray> pieces;
   for(int removals=gov::MaxPictureDeletions;;removals/=2){pieces=gov::parts(gov::pictureOps(*state,now,removals));if(pieces.size()<=gov::MaxSnapshotParts||removals==0)break;}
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
  clock.setInterval(2000);QObject::connect(&clock,&QTimer::timeout,owner,[this]{poll();retry();pollNames();checkSavedDecision();maybePicture();});
  worker.setMaxThreadCount(1);governance=std::make_shared<gov::State>(gov::resolve({},context.owners));
  decisionsPath=context.decisionsFile;   // empty: kept in memory only
 }
 void changed(){if(owner->changed)owner->changed();}
 bool namesFailed(QString reason,bool transient=false){const auto previous=names.revision();
  if(transient)names.abandonRefresh();else names.clear();
  nameReading=false;nextNames=nameClock.elapsed()+5000;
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
   else{p.nameReading=false;p.nextNames=p.nameClock.elapsed()+60000;p.nameError.clear();if(before!=p.names.revision())p.changed();}
  });
 }
 void pollNames(){
  if(!running||!ready||nameReading||!owner->leaderboard||!nameClock.isValid()||nameClock.elapsed()<nextNames)return;
  nameReading=true;names.begin(context.identity);namePage({},++nameLookup);
 }
 QString displayName(const QString& script)const{const auto resolved=names.display(context.identity,script);return resolved.isEmpty()?script:resolved;}
 void report(QString e){if(error==e)return;error=std::move(e);if(owner->diagnostic)owner->diagnostic(error);changed();}
// The channel a request means: one Horizon ships, or the one this node was started with.
 bool knownChannel(const QString& id)const{return id==context.channel||governance->rooms.contains(id);}
 QString channelOf(const QString& asked)const{return !asked.isEmpty()&&knownChannel(asked)?asked:context.channel;}
 QJsonObject common(const QString& channel,qint64 atLeast=0)const{return {{"v",1},{"genesis",context.identity.genesis},{"origin","pgn-social://"+context.identity.genesis},{"sender_script",context.identity.subject},{"signing_address",context.address},{"device",context.device},{"channel",channel},{"created_ms",qMax(QDateTime::currentMSecsSinceEpoch(),atLeast)},{"nonce",nonce()}};}
 bool validContext()const{return context.identity.valid()&&hexField(context.identity.subject,44)&&context.identity.subject.startsWith("0014")&&hexField(context.device,32)&&!context.address.isEmpty()&&bool(crypto.sign)&&bool(crypto.verify)&&bool(rpc);}
 QString save(){
  if(outboxBad)return "Pending messages could not be read; the existing file is preserved.";
  while(operations.size()>RetainedOperations){auto victim=operations.end();for(auto it=operations.begin();it!=operations.end();++it)if(it->confirmed||it->posted){victim=it;break;}if(victim==operations.end())break;operations.erase(victim);}
  QJsonObject ops;for(auto it=operations.begin();it!=operations.end();++it)ops.insert(it.key(),QJsonObject{{"digest",it->digest},{"message",QString::fromUtf8(it->message)},{"signature",it->signature},{"local",it->local},{"confirmed",it->confirmed},{"receipt",QString::fromUtf8(it->receipt)},{"receipt_signature",it->receiptSignature}});
  const auto bytes=canonical({{"schema",1},{"genesis",context.identity.genesis},{"subject",context.identity.subject},{"operations",ops}});
  if(bytes.size()>OutboxBytes)return "Too many pending messages; earlier messages and drafts are preserved.";
  if(!QDir(QFileInfo(path).absolutePath()).mkpath("."))return "Pending-message folder is unavailable.";
  QSaveFile f(path);if(!f.open(QIODevice::WriteOnly))return "Pending messages could not be saved.";
  f.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner);
  if(f.write(bytes)!=bytes.size()||!f.commit())return "Pending-message write did not commit.";return {};
 }
 void load(){
  QFile f(path);if(!f.exists())return;
  if(!f.open(QIODevice::ReadOnly)||f.size()>OutboxBytes){outboxBad=true;report("Pending-message file is unreadable; it was preserved.");return;}
  QJsonParseError parse;const auto doc=QJsonDocument::fromJson(f.readAll(),&parse);const auto root=doc.object();
  if(parse.error!=QJsonParseError::NoError||root.value("schema").toInt()!=1||root.value("genesis").toString()!=context.identity.genesis||root.value("subject").toString()!=context.identity.subject||!root.value("operations").isObject()||root.value("operations").toObject().size()>RetainedOperations){outboxBad=true;report("Pending-message identity or format mismatch; file preserved.");return;}
  const auto ops=root.value("operations").toObject();for(auto it=ops.begin();it!=ops.end();++it){const auto v=it.value().toObject();Operation op{v.value("digest").toString(),v.value("message").toString().toUtf8(),v.value("signature").toString(),false,false,v.value("receipt").toString().toUtf8(),v.value("receipt_signature").toString()};const auto body=fields(op.message);
   if(!requestId(it.key())||!hexField(op.digest,64)||body.value("sender_script").toString()!=context.identity.subject||!signingRequestError({context.identity.genesis,context.identity.subject,context.address},op.message,QDateTime::currentMSecsSinceEpoch(),EnvelopeUse::StoredVerification).isEmpty()||hash(QByteArray::fromBase64(body.value("bbcode_b64").toString().toLatin1()))!=op.digest||op.signature.size()>512){outboxBad=true;operations.clear();report("Pending-message record is invalid; file preserved.");return;}operations.insert(it.key(),std::move(op));
  }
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
  if(!operations.contains(id)||operations[id].confirmed||submitting||!running)return;
  auto& op=operations[id];if(op.signature.isEmpty()){
   submitting=true;const QPointer<CoreSocialService> weak(owner);const auto e=epoch;
   crypto.sign(op.message,[weak,e,id](QString signature,QString failure){if(!weak||!weak->impl_->running||weak->impl_->epoch!=e)return;auto& p=*weak->impl_;p.submitting=false;if(!p.operations.contains(id))return;
    if(!failure.isEmpty()||signature.isEmpty()||signature.size()>512){p.finish(id,SendOutcome::Rejected,failure.isEmpty()?QString("Wallet signature unavailable."):failure);return;}
    p.operations[id].signature=signature;const auto error=p.save();if(!error.isEmpty()){p.finish(id,SendOutcome::Uncertain,error);return;}p.submitted(id);
   });return;
  }
  submitting=true;const QPointer<CoreSocialService> weak(owner);const auto e=epoch;
  rpc(CoreSocialCall::SubmitEvent,{QString::fromUtf8(op.message),op.signature},[weak,e,id](QJsonValue value,QString failure){if(!weak||!weak->impl_->running||weak->impl_->epoch!=e)return;auto& p=*weak->impl_;p.submitting=false;const auto v=value.toObject();
   if(!p.operations.contains(id))return;
   if(!failure.isEmpty()||v.value("genesis").toString()!=p.context.identity.genesis){p.report(failure.isEmpty()?QString("Social submission network mismatch."):failure);return;}
   const auto state=v.value("state").toString();if(state=="accepted_local"){p.operations[id].local=true;const auto saved=p.save();if(!saved.isEmpty())p.report(saved);p.poll();}
   else if(state=="rejected"){p.operations[id].rejected=true;p.finish(id,SendOutcome::Rejected,v.value("reason").toString());}
   else if(state!="queued"&&state!="uncertain")p.finish(id,SendOutcome::Uncertain,"Unrecognized Social submission state; draft retained.");
  });
 }
 void retry(){if(!running||submitting||outboxBad)return;for(auto it=operations.begin();it!=operations.end();++it)if(!it->confirmed&&!it->local&&!it->rejected){submitted(it.key());return;}}
 // decision: a message of the decisions' channel, written by govern() or maybePicture() and by nothing else.
 void send(SendRequest request,std::function<void(SendResult)> done,bool decision=false,qint64 atLeast=0){
  const auto reject=[&](QString reason){done({request.identity,request.channel,request.requestId,SendOutcome::Rejected,{},reason});};
  if(!running||!validContext()||outboxBad||request.identity!=context.identity||!(decision?request.channel==gov::channelId():knownChannel(request.channel))||!requestId(request.requestId)||request.bbcode.trimmed().isEmpty()||request.bbcode.size()>4000||QString::fromUtf8(request.bbcode.toUtf8())!=request.bbcode){reject("Verified Social identity, channel and message required.");return;}
  // Every Horizon hides what a silenced member writes: say so here rather than let the message leave for nothing.
  if(!decision&&governance->rooms.contains(request.channel)){const auto silent=governance->sendRefusal(context.identity.subject,request.channel,QDateTime::currentMSecsSinceEpoch());if(!silent.isEmpty()){reject(silent);return;}}
  const auto digest=hash(request.bbcode.toUtf8());auto existing=operations.find(request.requestId);
  if(existing!=operations.end()&&existing->digest!=digest){reject("Retry content differs from the saved message.");return;}
  if(existing!=operations.end()&&existing->confirmed){done({request.identity,request.channel,request.requestId,SendOutcome::Accepted,fields(existing->message).value("event_id").toString(),"Delivered · signed peer receipt verified"});return;}
  if(existing!=operations.end()&&existing->posted){done({request.identity,request.channel,request.requestId,SendOutcome::Posted,fields(existing->message).value("event_id").toString(),"Posted on this node · recipient delivery not confirmed"});return;}
  if(existing==operations.end()){
   if(operations.size()>=RetainedOperations){auto victim=operations.end();for(auto it=operations.begin();it!=operations.end();++it)if(it->confirmed||it->posted||it->rejected){victim=it;break;}if(victim==operations.end()){reject("Unpublished messages must settle before adding more messages.");return;}operations.erase(victim);}
   auto body=common(request.channel,atLeast);body.insert("kind","chat");body.insert("bbcode_b64",QString::fromLatin1(request.bbcode.toUtf8().toBase64()));body.insert("parents",QJsonArray::fromStringList(request.parents));body.insert("event_id",hash("PGN/SOCIAL/EVENT-ID/1\n"+canonical(body)));
   const auto message=envelope("PGN/SOCIAL/EVENT/1",body);const auto invalid=signingRequestError({context.identity.genesis,context.identity.subject,context.address},message);
   if(!invalid.isEmpty()){reject(invalid);return;}operations.insert(request.requestId,{digest,message,{},{},false});const auto saved=save();if(!saved.isEmpty()){operations.remove(request.requestId);reject(saved);return;}
  }
  // A definitive native rejection ends automatic retries. An explicit user
  // retry may recheck it. This flag is deliberately not trusted/persisted in
  // the outbox: restart revalidates the operation against the current Core.
  operations[request.requestId].rejected=false;
  auto* timer=new QTimer(owner);timer->setSingleShot(true);waiting[request.requestId].append({request,std::move(done),timer});
  QObject::connect(timer,&QTimer::timeout,owner,[this,id=request.requestId,timer]{
   // A node that answers late cancels nothing: retry() keeps sending the same signed message, and finish() answers again
   // once it is read back (Alex, 22 Dec 2026).
   for(const auto& w:waiting.value(id))if(w.timer==timer){const auto done=w.done;const auto r=w.request;done({r.identity,r.channel,r.requestId,SendOutcome::Waiting,{},"Your node is busy: Horizon keeps sending it."});break;}});timer->start(12000);submitted(request.requestId);
 }
 void receiptFor(const Record& record){
  const auto& v=record.object;if(v.value("kind").toString()!="chat"||v.value("sender_script").toString()==context.identity.subject)return;
  if(v.value("channel").toString()==gov::channelId())return;   // a decision is read by all: its author waits for no reader's receipt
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
  if(decision){const auto known=decisions.constFind(body.value("event_id").toString());
   if(known!=decisions.cend()&&known->verified){observePosted({message,signature,body});receive(rows,index+1,std::move(done));return;}}
  const auto key=hash(message);if(records.contains(key)){if(records[key].signature!=signature){done("Conflicting Social proof bytes.");return;}observePosted(records[key]);receive(rows,index+1,std::move(done));return;}
  const QPointer<CoreSocialService> weak(owner);const auto e=epoch;
  crypto.verify(script,message,signature,[weak,e,rows,index,message,signature,body,key,decision,done=std::move(done)](bool valid,QString reason)mutable{
   if(!weak||!weak->impl_->running||weak->impl_->epoch!=e)return;auto& p=*weak->impl_;if(!valid){done(reason.isEmpty()?QString("Social signature refused."):reason);return;}
   if(body.value("created_ms").toInteger()>p.pictureTime)++p.recordsSincePicture;
   if(decision){p.observePosted({message,signature,body});if(p.admitDecision(message,signature,body))p.decisionsDirty=true;p.receive(rows,index+1,std::move(done));return;}
   // A receipt for a decision (older Horizons send one) settles the pending decision below and is not kept: only
   // conversations fill the bounded history.
   const bool kept=body.value("channel").toString()!=gov::channelId();
   if(kept){p.records.insert(key,{message,signature,body});p.observePosted(p.records[key]);}
   if(message.startsWith("PGN/SOCIAL/RECEIPT/1\n")&&body.value("recipient_script").toString()==p.context.identity.subject&&body.value("sender_script").toString()!=p.context.identity.subject){
    for(auto it=p.operations.begin();it!=p.operations.end();++it)if(fields(it->message).value("event_id")==body.value("event_id")&&fields(it->message).value("channel")==body.value("channel")){it->confirmed=true;it->receipt=message;it->receiptSignature=signature;const auto id=it.key();const auto saved=p.save();if(saved.isEmpty())p.finish(id,SendOutcome::Accepted,"Delivered · signed peer receipt verified");else p.report(saved);break;}
   }
   while(p.records.size()>VisibleRecords){auto oldest=p.records.begin();for(auto it=p.records.begin();it!=p.records.end();++it)if(it->object.value("created_ms").toInteger()<oldest->object.value("created_ms").toInteger())oldest=it;p.records.erase(oldest);}p.receive(rows,index+1,std::move(done));
  });
 }
 void poll(){
  if(!running||reading||!rpc)return;reading=true;const QPointer<CoreSocialService> weak(owner);const auto e=epoch;
  rpc(CoreSocialCall::ReadEvents,{generation,cursor,50},[weak,e](QJsonValue value,QString failure){if(!weak||!weak->impl_->running||weak->impl_->epoch!=e)return;auto& p=*weak->impl_;const auto v=value.toObject();
   if(failure.isEmpty()&&v.value("genesis").toString()==p.context.identity.genesis&&v.value("loading").toBool()){
    p.reading=false;p.ready=false;p.report("Loading verified Social history…");return;
   }
   if(!failure.isEmpty()||v.value("genesis").toString()!=p.context.identity.genesis||!v.value("records").isArray()||v.value("records").toArray().size()>50||!hexField(v.value("generation").toString(),64)||v.value("next_cursor").toInteger(-1)<0){p.reading=false;p.ready=false;p.report(failure.isEmpty()?QString("Social history response is invalid."):failure);return;}
   const auto gen=v.value("generation").toString();if(!p.generation.isEmpty()&&p.generation!=gen){p.records.clear();p.receipting.clear();for(auto& op:p.operations)if(!op.confirmed){op.local=false;op.posted=false;}p.historyNotice="History source restarted with a new generation.";}
   if(v.value("reset").toBool())p.historyNotice="Earlier history is outside this relay's retained window.";
   p.receive(v.value("records").toArray(),0,[weak,e,v,gen](QString error){if(!weak||!weak->impl_->running||weak->impl_->epoch!=e)return;auto& p=*weak->impl_;p.reading=false;if(!error.isEmpty()){p.ready=false;p.report(error);return;}
    const auto next=v.value("next_cursor").toInteger();const bool notify=!p.ready||p.generation!=gen||p.cursor!=next||!p.error.isEmpty();p.generation=gen;p.cursor=next;p.ready=true;p.error.clear();if(notify)p.changed();
    if(v.value("more").toBool())QTimer::singleShot(0,weak,[weak]{if(weak)weak->impl_->poll();});
    else{for(const auto& r:p.records){const auto count=p.receipting.size();p.receiptFor(r);if(p.receipting.size()>count)break;}}
   });
  });
  rpc(CoreSocialCall::ReadPeers,{},[weak,e](QJsonValue value,QString failure){
   if(!weak||!weak->impl_->running||weak->impl_->epoch!=e)return;
   auto& p=*weak->impl_;const auto v=value.toObject();
   if(!failure.isEmpty()||v.value("genesis").toString()!=p.context.identity.genesis||!v.value("relay_peers").isArray())return;
   const auto links=v.value("relay_peers").toArray();if(links.size()>1024)return;
   QSet<qint64> peers;for(const auto& entry:links){const auto link=entry.toObject();const auto id=link.value("node_id").toInteger(-1);if(id>=0&&link.value("matching_capability").toBool())peers.insert(id);}
   if(p.peers!=peers.size()){p.peers=peers.size();p.changed();}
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
  out.channels=directory;out.chatSend=SendAvailability{ready&&!outboxBad&&silent.isEmpty(),outboxBad?QString("Pending-message file needs attention; existing file preserved."):!silent.isEmpty()?silent:QString("Wallet-signed publication; recipient delivery is confirmed separately.")};
  out.chatHistoryGeneration=generation;QVector<Record> visible;QMap<QString,QDateTime> authors;
  for(const auto& r:records)if(r.message.startsWith("PGN/SOCIAL/EVENT/1\n")&&r.object.value("channel").toString()==channel&&shown(r)){visible.append(r);const auto script=r.object.value("sender_script").toString();const auto time=QDateTime::fromMSecsSinceEpoch(r.object.value("created_ms").toInteger(),Qt::UTC);if(!authors.contains(script)||authors[script]<time)authors[script]=time;}
  // The latest correction by a message's own author replaces its text and leaves the list. One that corrects a
  // message which is hidden here stays hidden with it; one whose message this node never read shows as it is.
  struct Edit{qint64 time{};QString id,text;};QHash<QString,Edit> edits;QSet<QString> unfolded;
  {QHash<QString,QString> authorOf,everyone;for(const auto& r:visible)authorOf.insert(r.object.value("event_id").toString(),r.object.value("sender_script").toString());
   for(const auto& r:records)if(r.message.startsWith("PGN/SOCIAL/EVENT/1\n"))everyone.insert(r.object.value("event_id").toString(),r.object.value("sender_script").toString());
   QVector<Record> kept;kept.reserve(visible.size());
   for(const auto& r:visible){
    if(!correction(r)){kept.append(r);continue;}
    const auto& v=r.object;const auto target=v.value("parents").toArray().first().toString(),who=v.value("sender_script").toString(),id=v.value("event_id").toString();
    const auto text=textOf(r).mid(chatEditMark().size()).trimmed();const auto time=v.value("created_ms").toInteger();
    if(authorOf.value(target)==who&&!text.isEmpty()){auto& edit=edits[target];if(edit.id.isEmpty()||time>edit.time||(time==edit.time&&id>edit.id))edit={time,id,text};continue;}
    if(everyone.value(target)==who)continue;          // its message was removed or is hidden
    if(!everyone.contains(target))unfolded.insert(id); // its message is older than what this node holds
    kept.append(r);}
   visible=std::move(kept);}
  std::sort(visible.begin(),visible.end(),[](const Record& a,const Record& b){const auto x=a.object.value("created_ms").toInteger(),y=b.object.value("created_ms").toInteger();return x==y?a.object.value("event_id").toString()<b.object.value("event_id").toString():x<y;});
  int end=visible.size();if(!request.cursor.isEmpty()){end=-1;for(int i=0;i<visible.size();++i)if(visible[i].object.value("event_id").toString()==request.cursor){end=i;break;}if(end<0)end=0;}
   const int begin=qMax(0,end-qBound(1,request.limit,100));for(int i=begin;i<end;++i){const auto& v=visible[i].object;Entry entry;entry.id=v.value("event_id").toString();entry.authorId=v.value("sender_script").toString();entry.author=displayName(entry.authorId);entry.createdUtc=QDateTime::fromMSecsSinceEpoch(v.value("created_ms").toInteger(),Qt::UTC);entry.body=QString::fromUtf8(QByteArray::fromBase64(v.value("bbcode_b64").toString().toLatin1()));entry.bbcode=true;for(const auto parent:v.value("parents").toArray())entry.parents.append(parent.toString());entry.nameColor=rules.nameColor(entry.authorId);entry.pinned=rules.pinned(channel,entry.id);
    if(const auto edit=edits.constFind(entry.id);edit!=edits.cend()){entry.body=edit->text;entry.edited=true;}
    else if(unfolded.contains(entry.id)){entry.body=entry.body.mid(chatEditMark().size()).trimmed();entry.edited=true;entry.parents.clear();}
    out.entries.append(entry);}if(begin>0)out.nextCursor=visible[begin].object.value("event_id").toString();
   QVector<Participant> members{{context.identity.subject,displayName(context.identity.subject),"You",rolesOf(context.identity.subject)}};for(auto it=authors.begin();it!=authors.end()&&members.size()<200;++it)if(it.key()!=context.identity.subject)members.append({it.key(),displayName(it.key()),"Last message "+it.value().toLocalTime().toString("HH:mm"),rolesOf(it.key())});out.participants=members;
   // Everyone the settings window may name: the owners, whoever holds a role or a sanction, whoever wrote anywhere.
   QSet<QString> listed;const auto person=[&](const QString& script){if(!gov::memberText(script)||listed.contains(script)||out.people.size()>=500)return;listed.insert(script);out.people.append({script,displayName(script),{},rolesOf(script)});};
   person(context.identity.subject);for(const auto& root:rules.owners)person(root);
   for(auto it=rules.grants.cbegin();it!=rules.grants.cend();++it)person(it.key());
   for(auto it=rules.bans.cbegin();it!=rules.bans.cend();++it)person(it.key());
   for(auto it=rules.mutes.cbegin();it!=rules.mutes.cend();++it)person(it.key());
   for(auto it=rules.wipes.cbegin();it!=rules.wipes.cend();++it)person(it.key());
   for(const auto& r:records)if(r.message.startsWith("PGN/SOCIAL/EVENT/1\n"))person(r.object.value("sender_script").toString());
   out.governance=governance;return out;
 }
};
CoreSocialService::CoreSocialService(CoreSocialContext c,CoreSocialCrypto k,CoreSocialRpc r,QString path,QObject* parent):QObject(parent),impl_(std::make_unique<Impl>(this,std::move(c),std::move(k),std::move(r),std::move(path))){}
CoreSocialService::~CoreSocialService(){stop();}
const Identity& CoreSocialService::identity()const{return impl_->context.identity;}
void CoreSocialService::start(){auto& p=*impl_;if(p.running)return;if(!p.validContext()){p.report("Verified Social wallet context is unavailable.");return;}p.running=true;++p.epoch;p.startedMs=QDateTime::currentMSecsSinceEpoch();p.decisionsRead=p.checkingSaved=p.picturing=p.resolving=p.resolveAgain=false;p.pictureDue=p.pictureHold=0;p.readDecisions();p.nameClock.start();p.nextNames=0;p.nameReading=false;p.load();const QPointer<CoreSocialService> weak(this);const auto e=p.epoch;p.checkSaved(p.operations.keys(),0,[weak,e]{if(!weak||!weak->impl_->running||weak->impl_->epoch!=e)return;auto& p=*weak->impl_;p.clock.start();p.poll();p.retry();p.pollNames();});}
void CoreSocialService::stop(){auto& p=*impl_;if(!p.running)return;p.running=false;++p.epoch;p.clock.stop();p.nameReading=false;++p.nameLookup;p.names.clear();const auto ids=p.waiting.keys();for(const auto& id:ids)p.finish(id,SendOutcome::Uncertain,"Social connection changed; pending message preserved.");}
Services CoreSocialService::services(){Services out;const QPointer<CoreSocialService> weak(this);
 out.read=[weak](ReadRequest request,Services::Reply done){if(!weak){done({},"Social connection closed.");return;}auto& p=*weak->impl_;if(request.identity!=p.context.identity||request.limit<1||request.limit>100){done({},"Social identity or page mismatch.");return;}if(request.section==Section::Miners){if(weak->leaderboard)weak->leaderboard(request,std::move(done));else done({},"Authenticated per-miner counters are not available yet.");return;}if(request.section!=Section::Chat){done({},"This section is deferred.");return;}if(!p.ready){done({},p.error.isEmpty()?QString("Connecting to the native Social relay…"):p.error);return;}done(p.snapshot(request),{});};
 out.govern=[weak](GovernRequest request,std::function<void(GovernResult)> done){if(weak)weak->impl_->govern(std::move(request),std::move(done));else done({request.identity,request.requestId,false,"The chat connection closed.",{}});};
 out.sendChat=[weak](SendRequest request,std::function<void(SendResult)> done){if(weak)weak->impl_->send(std::move(request),std::move(done));else done({request.identity,request.channel,request.requestId,SendOutcome::Uncertain,{},"Social connection closed; draft preserved."});};return out;
}
} // namespace pgn::social
