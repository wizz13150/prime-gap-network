#pragma once
#include "social/social_display_verifier.h"
#include "social/social_link_flow.h"
#include <QElapsedTimer>

namespace pgn::social {
// Reuse the configured public mining name and the existing two-key proof.
// The label grants no role, and no withdrawal is replaced. A miner who confirms another name in PROFILE renames the same
// identity: the new consent, signed by the same two keys, follows the one the network shows (Alex, 25 Dec 2026).
class AutomaticPublicName final:public QObject {
 PublicDisplayRpc rpc_;Identity identity_;NameLinkFlow flow_;NameLinkPacketStore store_;
 QElapsedTimer clock_;QString address_,native_,settled_,publicProfileName_;QByteArray saved_;
 // The consent the next one follows: none for a first name, the one shown for a new name.
 const QString none_=QString(64,'0');QString head_=none_;bool checked_{};
 bool busy_{},queued_{},nameRequired_{};qint64 nextAttempt_{},settledUntil_{};quint64 attempt_{};int failures_{};
 void finish(QString state,QString detail={}){
  busy_=false;
  // A submission the network did not take, or a failed step, is tried again
  // after a growing wait: 1, 2, 4... minutes, never more than an hour apart.
  const bool failed=state==QLatin1String("pending")||state==QLatin1String("unavailable");
  nextAttempt_=clock_.elapsed()+(failed?retryDelayMs():60000);
  if(failed&&failures_<62)++failures_;
  if(changed)changed(std::move(state),std::move(detail));
 }
 // A settled association is read again later: a rebuilt chain or a reset
 // display store forgets it, and the saved name must then be sent again.
 void settle(QString state,QString label={}){
  settled_=address_;settledUntil_=clock_.elapsed()+recheckAfterMs;failures_=0;
  if(shown)shown(state==QLatin1String("withdrawn")?QString{}:label);
  finish(std::move(state));
 }
 // The saved consent is reused only while its anchor block is still on the
 // active chain. After a chain reset Core can never admit it again.
 void reuseOrReplace(quint64 attempt,QByteArray saved,QJsonObject opening,qint64 tipHeight,bool reusable=true){
  NameLinkPacket packet;decodeNameLinkPacket(saved,identity_.genesis,packet);
  const auto anchor=packet.statement["anchor_hash"].toString();
  const auto height=packet.statement["anchor_height"].toInteger(-1);
  const QPointer<AutomaticPublicName> weak(this);
  // Here the saved name equals the confirmed one: sign it again on the active
  // chain, after reading once more that the network holds no first certificate.
  const auto replace=[weak,attempt]{
   weak->rpc_("getsocialdisplaylinks",{QJsonValue(QJsonArray{weak->identity_.subject})},[weak,attempt](QJsonValue value,QString error){
    if(!weak||!weak->busy_||weak->attempt_!=attempt)return;
    const auto root=value.toObject();const auto rows=root["results"].toArray();
    const auto row=rows.isEmpty()?QJsonObject{}:rows[0].toObject();
    if(!error.isEmpty()||root["schema"]!="PGN_SOCIAL_CURRENT_DISPLAY_1"||root["genesis"]!=weak->identity_.genesis||rows.size()!=1||
       row["social_script"]!=weak->identity_.subject||row["complete"]!=true||
       (weak->head_==weak->none_?row["state"]!="unlinked":row["state"]!="linked"||row["certificate_id"].toString()!=weak->head_)){
     weak->finish("unavailable","The saved name consent belongs to a replaced chain; the network state is not settled yet.");return;
    }
    weak->saved_.clear();
    weak->flow_.setIntent({weak->identity_,weak->identity_.subject,weak->native_,"bind",weak->head_,
                           weak->publicProfileName_.isEmpty()?QJsonObject{}:newNameOpening(weak->publicProfileName_)});
    weak->flow_.prepare();
   });
  };
  if(height<0||(tipHeight>=0&&height>tipHeight)){replace();return;}
  rpc_("getblockhash",{height},[weak,attempt,saved,opening,anchor,replace,reusable](QJsonValue value,QString error){
   if(!weak||!weak->busy_||weak->attempt_!=attempt)return;
   const auto current=value.toString();
   if(!error.isEmpty()||!QRegularExpression("^[0-9a-f]{64}$").match(current).hasMatch()){
    weak->finish("unavailable","The network could not check the saved name consent.");return;
   }
   if(current!=anchor){replace();return;}
   if(!reusable){weak->finish("checking","The names of this profile are still arriving from the network.");return;}
   weak->saved_=saved;
   weak->flow_.setIntent({weak->identity_,weak->identity_.subject,weak->native_,"bind",weak->head_,opening});
   weak->flow_.importPacket(saved);
  });
 }
 static bool signedByBoth(const NameLinkPacket& packet){return !packet.certificate["social_proof"].toString().isEmpty()&&!packet.certificate["operator_proof"].toString().isEmpty();}
 // Two consents that follow the same one are a lasting conflict for the network. Another computer of this miner may have sent
 // its own since the first reading (Fable audit, 25 Dec 2026): then nothing is completed and the reading starts again.
 void checkedThenSign(){
  if(checked_)return;
  checked_=true;const auto attempt=attempt_;const QPointer<AutomaticPublicName> weak(this);
  rpc_("getsocialdisplaylinks",{QJsonValue(QJsonArray{identity_.subject})},[weak,attempt](QJsonValue value,QString error){
   if(!weak||!weak->busy_||weak->attempt_!=attempt)return;
   const auto root=value.toObject();const auto rows=root["results"].toArray();const auto row=rows.isEmpty()?QJsonObject{}:rows[0].toObject();
   const bool same=error.isEmpty()&&root["schema"]=="PGN_SOCIAL_CURRENT_DISPLAY_1"&&root["genesis"]==weak->identity_.genesis&&rows.size()==1&&
      row["social_script"]==weak->identity_.subject&&row["complete"]==true&&
      (weak->head_==weak->none_?row["state"]=="unlinked":row["state"]=="linked"&&row["certificate_id"].toString()==weak->head_);
   if(!same){weak->finish("checking");weak->nextAttempt_=weak->clock_.elapsed()+3000;return;}
   weak->flow_.sign(NameLinkSide::Social,true);
  });
 }
 void drive(){
  if(!busy_)return;
  const auto phase=flow_.phase();
  switch(phase){
   case NameLinkPhase::NeedsNativeConsent:
   case NameLinkPhase::ReadyForSocialConsent:
   case NameLinkPhase::NativeConsentReady:
    if(flow_.prepared().displayName.isEmpty()){finish("unavailable","The configured mining account has no verified public name.");return;}
    if(phase==NameLinkPhase::NeedsNativeConsent)flow_.sign(NameLinkSide::Native,true);
    // The second signature completes the consent: the network is read again just before, so that it follows the name shown now.
    else if(phase==NameLinkPhase::ReadyForSocialConsent)checkedThenSign();
    else{
     // The date of the saved packet is also the date of its last submission.
     const auto error=store_.save(flow_.packet(),flow_.intent().nameOpening);
     if(!error.isEmpty()){finish("unavailable",error);return;}
     flow_.submit(true);
    }
    break;
   case NameLinkPhase::VerifiedLocal:case NameLinkPhase::Included:
    settle("active",flow_.prepared().displayName);break;
   case NameLinkPhase::Blocked:case NameLinkPhase::Uncertain:
    finish("unavailable",flow_.reason());break;
   case NameLinkPhase::Pending:
    finish("pending");break;
   default:break;
  }
 }
 void flowChanged(){
  if(!busy_)return;
  const auto packet=flow_.packet();
  if(!packet.isEmpty()&&packet!=saved_){const auto error=store_.save(packet,flow_.intent().nameOpening);if(!error.isEmpty()){finish("unavailable",error);return;}saved_=packet;}
  if(queued_)return;queued_=true;
  QTimer::singleShot(0,this,[this]{queued_=false;drive();});
 }
 void currentLink(quint64 attempt){
  const QPointer<AutomaticPublicName> weak(this);
  rpc_("getsocialdisplaylinks",{QJsonValue(QJsonArray{identity_.subject})},[weak,attempt](QJsonValue value,QString error){
   if(!weak||!weak->busy_||weak->attempt_!=attempt)return;
   const auto root=value.toObject();const auto rows=root["results"].toArray();
   if(error.isEmpty()&&root["state"]=="loading"){
    weak->finish("checking");weak->nextAttempt_=weak->clock_.elapsed()+3000;return;
   }
   if(!error.isEmpty()||root["schema"]!="PGN_SOCIAL_CURRENT_DISPLAY_1"||root["genesis"]!=weak->identity_.genesis||rows.size()!=1||!root["current_display_only"].toBool()||root["permissions_granted"]!=false){weak->finish("unavailable",error);return;}
   const auto row=rows[0].toObject();
   if(row["social_script"]!=weak->identity_.subject||row["complete"]!=true){weak->finish("unavailable","The current name association is incomplete.");return;}
   const auto shownName=row["display_name"].toString(),certificate=row["certificate_id"].toString();
   // The name belongs to this profile, whose key signs again. The payment address that signed the name shown may be an older
   // one of the same miner: today's address signs the new name (WIZZ, 25 Dec 2026: named on 17 Dec with an older wallet).
   const bool renames=row["state"]=="linked"&&!weak->publicProfileName_.isEmpty()&&!shownName.isEmpty()&&shownName!=weak->publicProfileName_&&hexField(certificate,64);
   weak->head_=renames?certificate:weak->none_;weak->checked_=false;
   if(!renames&&(row["state"]=="linked"||row["state"]=="withdrawn")){
    weak->settle(row["state"]=="linked"?QString("existing"):QString("withdrawn"),row["display_name"].toString());return;
   }
   if(!renames&&row["state"]!="unlinked"){weak->finish("unavailable","The existing association is preserved.");return;}
   if(!renames&&weak->shown)weak->shown({});
   if(weak->nameRequired_&&weak->publicProfileName_.isEmpty()){
    weak->finish("unnamed");weak->nextAttempt_=weak->clock_.elapsed()+600000;return;
   }
   QByteArray saved;QJsonObject opening;
   const auto invalid=weak->store_.load(saved,&opening);
   if(!invalid.isEmpty()){weak->finish("unavailable",invalid);return;}
   NameLinkPacket kept;
   if(!saved.isEmpty()&&decodeNameLinkPacket(saved,weak->identity_.genesis,kept).isEmpty()&&kept.action=="bind"&&
      kept.socialScript==weak->identity_.subject&&(kept.nativeScript!=weak->native_||kept.previous!=weak->head_)){
    if(!renames){
     // This consent follows a name the registry does not show any more. On a rebuilt chain a first consent is signed again;
     // on the same chain the names are still arriving from the network: a second first name would be a lasting conflict.
     weak->reuseOrReplace(attempt,saved,{},root["height"].toInteger(-1),false);return;
    }
    // This very name already went out from here and another one follows it: another computer of this miner chose it. Each
    // confirmed name is sent once, or two computers would rename each other at every start.
    if(kept.nativeScript==weak->native_&&signedByBoth(kept)&&!opening.isEmpty()&&nameOpeningLabel(kept.statement,opening)==weak->publicProfileName_){weak->settle("existing",shownName);return;}
    // The consent kept here is the one the network took, or an old one for another payment address: the new name needs its own.
    saved.clear();opening={};
   }
   if(!saved.isEmpty()){
    NameLinkPacket packet;const auto error=decodeNameLinkPacket(saved,weak->identity_.genesis,packet);
    if(!error.isEmpty()||packet.action!="bind"||packet.socialScript!=weak->identity_.subject||packet.nativeScript!=weak->native_||packet.previous!=weak->head_){weak->finish("unavailable","A different saved name association is preserved.");return;}
    const auto name=opening.isEmpty()?QString{}:nameOpeningLabel(packet.statement,opening);
    if(name!=weak->publicProfileName_){
     if(weak->publicProfileName_.isEmpty()){weak->finish("unavailable","The saved association belongs to another public profile.");return;}
     // The network has accepted nothing, so another name may replace this one. Two accepted
     // packets would be a lasting conflict: leave the last submission time to show up first.
     const auto wait=signedByBoth(packet)?weak->replaceAfterMs-weak->store_.savedMsAgo():0;
     if(wait>0){weak->finish("checking");weak->nextAttempt_=weak->clock_.elapsed()+wait;return;}
     saved.clear();
     opening=newNameOpening(weak->publicProfileName_);
    }
   }else if(!weak->publicProfileName_.isEmpty()){
    opening=newNameOpening(weak->publicProfileName_);
   }
   if(!saved.isEmpty()){weak->reuseOrReplace(attempt,saved,opening,root["height"].toInteger(-1));return;}
   weak->saved_=saved;
   weak->flow_.setIntent({weak->identity_,weak->identity_.subject,weak->native_,"bind",weak->head_,std::move(opening)});
   if(saved.isEmpty())weak->flow_.prepare();else weak->flow_.importPacket(saved);
  });
 }
public:
 std::function<void(QString,QString)> changed;
 qint64 replaceAfterMs{60000};
 // How long a name the network shows is trusted before it is read again.
 qint64 recheckAfterMs{600000};
 // Wait after the first failure; it doubles with each further one, up to the cap.
 qint64 retryAfterMs{60000},retryCapMs{3600000};
 // The name the network shows for this profile, empty when it shows none.
 std::function<void(QString)> shown;
 qint64 retryDelayMs()const{
  qint64 delay=qMax<qint64>(1,retryAfterMs);
  for(int i=0;i<failures_&&delay<retryCapMs;++i)delay*=2;
  return qMin(delay,qMax(retryAfterMs,retryCapMs));
 }
 int failures()const{return failures_;}
 AutomaticPublicName(PublicDisplayRpc rpc,NameLinkServices services,Identity identity,QString recovery,QObject* parent=nullptr):
  QObject(parent),rpc_(std::move(rpc)),identity_(std::move(identity)),flow_(std::move(services)),store_(std::move(recovery),identity_){
  clock_.start();flow_.changed=[this]{flowChanged();};
 }
 // Only look at the network until the user has confirmed a name.
 void requireName(){nameRequired_=true;}
 void setPublicProfileName(QString name){
  if(publicProfileName_==name)return;
  publicProfileName_=std::move(name);
  // The name just confirmed is sent now, not when the last reading grows old.
  ++attempt_;busy_=false;nextAttempt_=0;failures_=0;settled_.clear();
  flow_.setIntent({});
 }
 void ensure(const QString& configuredAddress){
  if(configuredAddress.isEmpty()||configuredAddress.size()>160||!identity_.valid()||busy_||
     clock_.elapsed()<(settled_==configuredAddress?settledUntil_:nextAttempt_))return;
  address_=configuredAddress;busy_=true;const auto attempt=++attempt_;const QPointer<AutomaticPublicName> weak(this);
  if(changed)changed("checking",{});
  rpc_("validateaddress",{address_},[weak,attempt](QJsonValue value,QString error){
   if(!weak||!weak->busy_||weak->attempt_!=attempt)return;
   const auto address=value.toObject();const auto script=address["scriptPubKey"].toString();
   if(!error.isEmpty()||address["isvalid"]!=true||!QRegularExpression("^0014[0-9a-f]{40}$").match(script).hasMatch()){weak->finish("unavailable","The configured mining address could not be verified.");return;}
   weak->native_=script;weak->currentLink(attempt);
  });
 }
 bool busy()const{return busy_;}
};
}
