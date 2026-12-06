#pragma once
#include "social/social_display_verifier.h"
#include "social/social_leaderboard_names.h"
#include <QSet>
#include <QSettings>
#include <algorithm>
#include <memory>
namespace pgn::social {
// Typed consumer of the isolated Native display registry. A name grants no
// permissions; identity remains the complete Social signing script.
class NativeDisplayResolver final:public QObject {
 PublicDisplayRpc rpc_;Identity identity_;QHash<QString,QString> remembered_;quint64 issued_{},applied_{};
 bool revalidatingCached_{};
 QString chatNameCacheKey_;
 QSet<QString> legacyNamesPending_;
 static QString chatLabel(const QString& id,const QString& name){
  return name+QString::fromUtf8(" · ")+id.left(8)+QString::fromUtf8("…")+id.right(6);
 }
 void applyRemembered(Snapshot& snapshot)const{
  for(auto& entry:snapshot.entries)if(remembered_.contains(entry.authorId))entry.author=chatLabel(entry.authorId,remembered_[entry.authorId]);
  if(snapshot.participants)for(auto& member:*snapshot.participants)if(remembered_.contains(member.id))member.name=chatLabel(member.id,remembered_[member.id]);
 }
 void persistChatNames()const{
  if(chatNameCacheKey_.isEmpty())return;
  QSettings settings;
  QVariantMap names;
  for(auto it=remembered_.cbegin();it!=remembered_.cend();++it)
   if(!legacyNamesPending_.contains(it.key()))names.insert(it.key(),it.value());
  settings.setValue(chatNameCacheKey_,names);
 }

 static bool script(const QString& value){return QRegularExpression("^0014[0-9a-f]{40}$").match(value).hasMatch();}
 static bool hash(const QString& value){return QRegularExpression("^[0-9a-f]{64}$").match(value).hasMatch();}
 void submitOne(QByteArray source,QString id,QJsonObject opening,int attempts,std::function<void(QJsonObject,QString)> done){
  const QPointer<NativeDisplayResolver> weak(this);
  QJsonArray args{QString::fromUtf8(source)};
  if(!opening.isEmpty())args.append(opening);
  rpc_("submitsocialdisplaylink",args,[weak,source,id,opening,attempts,done](QJsonValue value,QString error){
   if(!weak)return;const auto answer=value.toObject();
   if(!error.isEmpty()){done({},error);return;}
   const auto state=answer["state"].toString();
   if(state=="queued"){
    if(attempts<=0){done({},"Native display admission is still pending; keep the signed packet.");return;}
    QTimer::singleShot(100,weak,[weak,source,id,opening,attempts,done]{if(weak)weak->submitOne(source,id,opening,attempts-1,done);});return;
   }
   if(answer["schema"]!="PGN_SOCIAL_DISPLAY_SUBMIT_2"||answer["genesis"]!=weak->identity_.genesis||answer["event_id"]!=id||!answer["permissions_granted"].isBool()||answer["permissions_granted"].toBool()){
    done({},"Native display response changed identity, content or purpose.");return;
   }
   if(state!="accepted_local"){done(answer,answer["reason"].toString("Display proof not admitted; keep the signed packet."));return;}
   done(answer,{});
  });
 }
 void readSigningOperator(QString address,QString signingScript,std::function<void(QString,QString)> done){
  const QPointer<NativeDisplayResolver> weak(this);
  rpc_("getpgnparticipants",{0,1,address},[weak,signingScript,done](QJsonValue value,QString error){
   if(!weak){done({},"The mining profile changed");return;}
   const auto root=value.toObject();
   const auto rows=root["participants"].toArray();
   if(!error.isEmpty()||root["genesis"]!=weak->identity_.genesis||
      !hash(root["bestblockhash"].toString())||!root["participants"].isArray()||rows.size()>1){
    done({},"Your verified mining profile is temporarily unavailable");return;
   }
   if(rows.isEmpty()){
    const auto bytes=QByteArray::fromHex(signingScript.toLatin1());
    done(QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex()),{});
    return;
   }
   const auto row=rows[0].toObject();
   const auto owner=row["operator_id"].toString();
   if(row["signing_script"]!=signingScript||!hash(owner)){
    done({},"The mining identity did not match your configured signing address");return;
   }
   done(owner,{});
  });
 }
public:
 NativeDisplayResolver(PublicDisplayRpc rpc,Identity identity,QObject* parent=nullptr):QObject(parent),rpc_(std::move(rpc)),identity_(std::move(identity)){}
 void restoreChatNames(){
  if(!hash(identity_.genesis)||!script(identity_.subject))return;
  // A verified public label belongs to its network and author. Switching the
  // local account does not invalidate names of the same authors.
  chatNameCacheKey_="social/verified-chat-names-by-network-v2/"+identity_.genesis;
  QSettings settings;
  const auto load=[this](const QVariantMap& saved){
   if(saved.size()>256)return;
   for(auto it=saved.cbegin();it!=saved.cend();++it)
    if(remembered_.size()<256&&script(it.key())&&publicLabel(it.value().toString()))
     remembered_.insert(it.key(),it.value().toString());
  };
  if(settings.contains(chatNameCacheKey_)){load(settings.value(chatNameCacheKey_).toMap());return;}
  load(settings.value("social/verified-chat-names/"+identity_.genesis+"/"+identity_.subject).toMap());
  for(auto it=remembered_.cbegin();it!=remembered_.cend();++it)legacyNamesPending_.insert(it.key());
 }
 void readOwnOperator(QString address,std::function<void(QString,QString)> done){
  const QPointer<NativeDisplayResolver> weak(this);
  if(!address.isEmpty()){
   rpc_("validateaddress",{address},[weak,address,done](QJsonValue value,QString error){
    if(!weak){done({},"The mining profile changed");return;}
    const auto resolved=value.toObject();
    const auto signingScript=resolved["scriptPubKey"].toString();
    if(!error.isEmpty()||resolved["isvalid"]!=true||!script(signingScript)){
     done({},"Your current mining address could not be verified");return;
    }
    weak->readSigningOperator(address,signingScript,done);
   });
   return;
  }
  rpc_("getsocialdisplaylinks",{QJsonValue(QJsonArray{identity_.subject})},[weak,done](QJsonValue value,QString error){
   if(!weak){done({},"The Social profile changed");return;}
   if(!error.isEmpty()){done({},std::move(error));return;}
   const auto root=value.toObject();
   const auto rows=root["results"].toArray();
   if(root["schema"]!="PGN_SOCIAL_CURRENT_DISPLAY_1"||root["genesis"]!=weak->identity_.genesis||
      !root["permissions_granted"].isBool()||root["permissions_granted"].toBool()||rows.size()!=1){
    done({},"Your verified mining profile is temporarily unavailable");return;
   }
   const auto row=rows[0].toObject();
   const auto owner=row["operator_id"].toString();
   if(row["social_script"]!=weak->identity_.subject||row["state"]!="linked"||row["complete"]!=true||
      !hash(row["certificate_id"].toString())||!hash(owner)){
    done({},"Your Social profile has no verified mining association");return;
   }
   done(owner,{});
  });
 }
 void readLightOwnOperator(QString address,std::function<void(QString,QString)> done,QString signingScript={}){
  if(signingScript.isEmpty())signingScript=identity_.subject;
  if(!script(signingScript)){done({},"The protected Light wallet is unavailable");return;}
  if(address.isEmpty()){done(signingScript,{});return;}
  readSigningOperator(std::move(address),signingScript,[done,signingScript](QString owner,QString error){
   // Older Gold gateways can still locate a verified script shown in a ranking row.
   done(error.isEmpty()?owner:signingScript,{});
  });
 }
 void readActivityOwner(QString actor,std::function<void(QString,QString)> done){
  if(!hash(actor)){done(std::move(actor),{});return;}
  const QPointer<NativeDisplayResolver> weak(this);
  rpc_("getpgnprofilebinding",{actor},[weak,actor,done](QJsonValue value,QString error){
   if(!weak){done({},"The Social profile changed");return;}
   const auto result=value.toObject();
   const auto profile=result["profile_script"].toString();
   if(error.isEmpty()&&result["schema"]=="PGN_SOCIAL_PROFILE_BINDING_1"&&
      result["genesis"]==weak->identity_.genesis&&result["operator_id"]==actor&&
      result["state"]=="linked"&&result["permissions_granted"]==false&&script(profile)){
    done(profile,{});return;
   }
   done(actor,{});
  });
 }
 void readOperatorNames(LeaderboardPeriod period,QStringList operators,LeaderboardNamesReply done,
                        std::function<QString()> readCurrentTip={}){
  QSet<QString> selected;QJsonArray ids;
  for(const auto& id:operators){
   if(!hash(id)||selected.contains(id)){done({},"Invalid public operator scope");return;}
   selected.insert(id);ids.append(id);
  }
  if(ids.isEmpty()||ids.size()>100||!hash(period.anchor)||period.height<0||period.height>2147483647){
   done({},"Invalid public leaderboard anchor");return;
  }
  const auto nameTip=readCurrentTip?readCurrentTip():period.anchor;
  if(!hash(nameTip)){done({},"Current operator names are unavailable");return;}
  const QPointer<NativeDisplayResolver> weak(this);
  rpc_("getsocialdisplaylinks",{ids,nameTip},[weak,period,nameTip,selected,done,readCurrentTip](QJsonValue reply,QString error){
   if(!weak||!error.isEmpty()){done({},"Current operator names are unavailable");return;}
   const auto root=reply.toObject();const auto rows=root["results"].toArray();
   if(root["schema"]!="PGN_SOCIAL_CURRENT_OPERATOR_NAMES_1"||root["genesis"]!=weak->identity_.genesis||
      root["bestblockhash"]!=nameTip||root["current_display_only"]!=true||root["permissions_granted"]!=false||
      !root["results"].isArray()||rows.size()>selected.size()){
    done({},"Current operator response belongs to a different snapshot");return;
   }
   QHash<QString,QString> names;
   for(const auto& item:rows){
    const auto row=item.toObject();const auto id=row["operator_id"].toString(),name=row["display_name"].toString();
    if(!selected.contains(id)||names.contains(id)||!publicLabel(name)||name.toUtf8().size()>192){
     done({},"Current operator response contains an invalid name");return;
    }
    names.insert(id,name);
   }
   // The current name is independent of the displayed snapshot, whose block must still be canonical.
   weak->rpc_("getblockhash",{period.height},[weak,period,nameTip,names,done,readCurrentTip](QJsonValue tip,QString error){
    if(!weak||!error.isEmpty()||!hash(tip.toString())||
       (readCurrentTip&&readCurrentTip()!=nameTip)){done({},"Current operator names are unavailable");return;}
    if(tip.toString()!=period.anchor){done({},leaderboardNameAnchorChanged);return;}
    done(names,{});
   });
  });
 }
 void submit(QByteArray source,std::function<void(QJsonObject,QString)> done,const QJsonObject& opening={}){
  NameLinkPacket packet;const auto error=decodeNameLinkPacket(source,identity_.genesis,packet);
  if(!error.isEmpty()){done({},error);return;}
  if(!opening.isEmpty()&&nameOpeningLabel(packet.statement,opening).isEmpty()){done({},"The name differs from the signed consent.");return;}
  submitOne(std::move(source),packet.id,opening,40,std::move(done));
 }
 void decorate(Snapshot snapshot,std::function<void(Snapshot,QString)> done){
  if(snapshot.identity!=identity_||snapshot.section!=Section::Chat){done(std::move(snapshot),{});return;}
  QJsonArray targets;QSet<QString> selected;
  const auto add=[&](const QString& value){if(script(value)&&!selected.contains(value)&&targets.size()<100){targets.append(value);selected.insert(value);}};
  for(const auto& entry:snapshot.entries)add(entry.authorId);
  if(snapshot.participants)for(const auto& member:*snapshot.participants)add(member.id);
  if(targets.isEmpty()){done(std::move(snapshot),{});return;}
  const bool fullyRemembered=std::all_of(selected.cbegin(),selected.cend(),[this](const QString& id){return remembered_.contains(id);});
  Snapshot cached;
  if(fullyRemembered){
   if(revalidatingCached_){applyRemembered(snapshot);done(std::move(snapshot),{});return;}
   cached=snapshot;
   revalidatingCached_=true;
  }
  const QPointer<NativeDisplayResolver> weak(this);
  const auto generation=++issued_;
  auto reply=std::make_shared<std::function<void(Snapshot,QString)>>(std::move(done));
  const auto complete=[reply](Snapshot page,QString error){if(*reply){auto deliver=std::move(*reply);*reply={};deliver(std::move(page),error);}};
  const auto finish=[weak,complete,fullyRemembered](Snapshot page,QString error){
   if(weak&&fullyRemembered)weak->revalidatingCached_=false;
   complete(std::move(page),error);
  };
  rpc_("getsocialdisplaylinks",{QJsonValue(targets)},[weak,generation,selected,snapshot=std::move(snapshot),done=finish](QJsonValue value,QString error)mutable{
   if(!weak)return;const auto root=value.toObject();const auto anchor=root["bestblockhash"].toString();const auto rawHeight=root["height"].toDouble(-1);
   // Older Core remains a fully usable Chat backend; absence/loading of this
   // independent capability leaves its honest script fallback in place.
   // A loading index or busy local RPC is not a verified withdrawal. Keep
   // bounded display labels until a canonical answer replaces
   // them; these labels never enter account/permission decisions.
   if(!error.isEmpty()||root["state"]=="loading"){weak->applyRemembered(snapshot);done(std::move(snapshot),{});return;}
   if(root["schema"]!="PGN_SOCIAL_CURRENT_DISPLAY_1"||root["genesis"]!=weak->identity_.genesis||!root["current_display_only"].toBool()||!root["permissions_granted"].isBool()||root["permissions_granted"].toBool()||!hash(anchor)||rawHeight<0||rawHeight>2147483647||rawHeight!=int(rawHeight)){
    done(std::move(snapshot),{});return;
   }
   const int height=int(rawHeight);const auto rows=root["results"].toArray();QHash<QString,QString> names;QSet<QString> seen,clear;
   if(rows.size()>100){done(std::move(snapshot),{});return;}
   for(const auto& value:rows){
    const auto row=value.toObject();const auto social=row["social_script"].toString(),label=row["display_name"].toString();
    if(!selected.contains(social))continue;
    if(seen.contains(social)){names.remove(social);clear.insert(social);continue;}seen.insert(social);
    if(row["complete"]!=true)continue;
    const auto state=row["state"].toString();
    if(state=="linked"&&hash(row["certificate_id"].toString())&&hash(row["operator_id"].toString())&&script(row["operator_script"].toString())&&publicLabel(label))
     names.insert(social,label);
    else if(state=="withdrawn"||state=="unlinked"||state=="conflict")clear.insert(social);
   }
   weak->rpc_("getblockhash",{height},[weak,generation,selected,anchor,names,clear,snapshot=std::move(snapshot),done](QJsonValue current,QString error)mutable{
    if(!weak)return;
    if(error.isEmpty()&&current.toString()==anchor){
     if(generation>=weak->applied_){
      weak->applied_=generation;
      bool changed=false;
      for(const auto& key:clear){
       weak->legacyNamesPending_.remove(key);
       changed=weak->remembered_.remove(key)>0||changed;
      }
      for(auto it=names.cbegin();it!=names.cend();++it){
       changed=weak->legacyNamesPending_.remove(it.key())||changed;
       if(weak->remembered_.value(it.key())==it.value())continue;
       if(!weak->remembered_.contains(it.key())&&weak->remembered_.size()>=256){
        const auto oldest=weak->remembered_.begin();
        weak->legacyNamesPending_.remove(oldest.key());
        weak->remembered_.erase(oldest);
       }
       weak->remembered_.insert(it.key(),it.value());
       changed=true;
      }
      if(changed)weak->persistChatNames();
     }
     weak->applyRemembered(snapshot);
    }else if(!error.isEmpty())weak->applyRemembered(snapshot);
    else if(generation>=weak->applied_){
     weak->applied_=generation;
     bool changed=false;
     for(const auto& key:selected){
      weak->legacyNamesPending_.remove(key);
      changed=weak->remembered_.remove(key)>0||changed;
     }
     if(changed)weak->persistChatNames();
    }
    done(std::move(snapshot),{});
   });
  });
  if(weak&&fullyRemembered&&*reply){weak->applyRemembered(cached);complete(std::move(cached),{});}
 }
};
}
