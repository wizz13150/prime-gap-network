#pragma once
#include "social/social_display_consent.h"
#include "social/social_automatic_name.h"
#include "social/social_name_availability.h"
#include "ui/social_name_link_dialog.h"
#include "ui/social_view.h"
#include <QMessageBox>
#include <QTabWidget>
#include <QCursor>
namespace pgn::ui {
// One session per verified wallet binding, owned by its CoreSocialService.
// The Native index is authoritative; only a recoverable public packet is local.
class SocialDisplaySession final:public QObject {
 social::PublicDisplayRpc rpc_;social::Identity identity_;QString recovery_;
 QPointer<SocialView> view_;social::NativeDisplayResolver resolver_;
 social::CurrentDisplayConsent consent_,automaticConsent_;social::AutomaticPublicName automaticName_;QPointer<SocialNameLinkDialog> dialog_;
 QTimer refresh_{this};quint64 openGeneration_{};bool opening_{};QString pendingKey_,miningAddress_;
 social::PublicNameAvailability* availability_{};
 // The automatic publication asks, just before sending a first name, whether a ranked
 // miner already shows it. Without guardNames nothing is compared.
 social::NameLinkServices guarded(social::NameLinkServices services){
  const QPointer<SocialDisplaySession> weak(this);
  return social::guardNameSubmission(std::move(services),
   [weak](QString name,QSet<QString> own,std::function<void(social::NameVerdict)> done){
    if(weak&&weak->availability_)weak->availability_->check(name,own,std::move(done));
    else done({social::NameAvailability::Free,{},0,false});
   },
   [weak](QString name){if(weak&&weak->nameTaken)weak->nameTaken(std::move(name));});
 }
 void finishOpen(){opening_=false;pendingKey_.clear();if(view_)view_->unsetCursor();}
 void requestOpen(QString key,quint64 generation,int remaining){
  if(!view_||!view_->isVisible()){finishOpen();return;}
  const QPointer<SocialDisplaySession> weak(this);
  rpc_("getsocialdisplaylinks",{QJsonValue(QJsonArray{identity_.subject})},[weak,key,generation,remaining](QJsonValue value,QString error){
   if(!weak||generation!=weak->openGeneration_||!weak->opening_||!weak->view_)return;
   if(!weak->view_->isVisible()){weak->finishOpen();return;}
   const auto root=value.toObject();const auto rows=root["results"].toArray();
   const bool context=root["schema"]=="PGN_SOCIAL_CURRENT_DISPLAY_1"&&root["genesis"]==weak->identity_.genesis;
   // NativeContext builds asynchronously. Loading deliberately has no rows or
   // anchor yet; it is neither an absent capability nor an unlinked identity.
   if(error.isEmpty()&&context&&root["state"]=="loading"){
    if(remaining>0)QTimer::singleShot(250,weak.data(),[weak,key,generation,remaining]{if(weak&&generation==weak->openGeneration_&&weak->opening_)weak->requestOpen(key,generation,remaining-1);});
    else{weak->finishOpen();QMessageBox::information(weak->view_,"Public name association","The Native name registry is still loading. Please retry this action. No name was published.");}
    return;
   }
   if(!error.isEmpty()||!context||rows.size()!=1||rows[0].toObject()["social_script"]!=weak->identity_.subject){weak->finishOpen();QMessageBox::information(weak->view_,"Public name association",error.isEmpty()?QString("This Core cannot currently resolve public display links. Chat remains available; no name was published."):error);return;}
   const auto row=rows[0].toObject();const auto state=row["state"].toString();
   const auto anchor=root["bestblockhash"].toString();const auto height=root["height"].toDouble(-1);
   if((state!="unlinked"&&state!="linked"&&state!="withdrawn")||row["complete"]!=true||!social::hexField(anchor,64)||height<0||height>2147483647||height!=int(height)){weak->finishOpen();QMessageBox::information(weak->view_,"Public name association","The current proof state is incomplete or conflicting. The script fallback is retained; no new head is chosen automatically.");return;}
   const QString previous=state=="unlinked"?QString(64,'0'):row["certificate_id"].toString();
   if(!social::hexField(previous,64)){weak->finishOpen();return;}
   weak->rpc_("getblockhash",{int(height)},[weak,key,generation,row,anchor,previous](QJsonValue current,QString error){
    if(!weak||generation!=weak->openGeneration_||!weak->opening_||!weak->view_)return;
    if(!weak->view_->isVisible()){weak->finishOpen();return;}
    weak->finishOpen();
    if(!error.isEmpty()||current.toString()!=anchor){QMessageBox::information(weak->view_,"Public name association","The Native snapshot changed. Please retry this action; no name was published.");return;}
    const auto native=key.isEmpty()?row["operator_script"].toString():key;
    const auto show=[weak,generation,previous](const QString& script){
     if(!weak||generation!=weak->openGeneration_||!weak->view_||!weak->view_->isVisible())return;
     if(weak->dialog_)delete weak->dialog_;
     weak->dialog_=new SocialNameLinkDialog(weak->consent_.services(),{weak->identity_,weak->identity_.subject,script,"bind",previous},weak->recovery_,weak->view_);
     weak->dialog_->restorePublicPacket();weak->dialog_->show();weak->dialog_->raise();
    };
    if(!native.isEmpty()||weak->miningAddress_.isEmpty()){show(native);return;}
    weak->rpc_("validateaddress",{weak->miningAddress_},[show](QJsonValue value,QString error){
     const auto address=value.toObject();const auto script=address["scriptPubKey"].toString();
     show(error.isEmpty()&&address["isvalid"]==true&&QRegularExpression("^0014[0-9a-f]{40}$").match(script).hasMatch()?script:QString{});
    });
   });
  });
 }
public:
 SocialDisplaySession(social::PublicDisplayRpc rpc,social::NameLinkWalletSigner signer,social::Identity identity,QString recovery,SocialView* view,QObject* parent):
 QObject(parent),rpc_(std::move(rpc)),identity_(std::move(identity)),recovery_(std::move(recovery)),view_(view),resolver_(rpc_,identity_,this),consent_(rpc_,signer,identity_,this),automaticConsent_(rpc_,std::move(signer),identity_,this),automaticName_(rpc_,guarded(automaticConsent_.services()),identity_,recovery_+".automatic",this){
  resolver_.restoreChatNames();
  consent_.changed=[this]{if(view_)view_->refreshPublicNames();};
  automaticConsent_.changed=[this]{if(view_)view_->refreshPublicNames();};
  automaticName_.requireName();
  automaticName_.changed=[this](QString state,QString error){
   if(view_){view_->setProperty("pgn_social_name_state",state);view_->setProperty("pgn_social_name_error",error);}
   if(nameStatus)nameStatus(state,error);
  };
  automaticName_.shown=[this](QString label){if(nameShown)nameShown(std::move(label));};
  // Display-link events have their own stream, not the Chat history cursor.
  // Refresh the visible Chat only; this reads local Core, never whole history.
  refresh_.setInterval(5000);connect(&refresh_,&QTimer::timeout,this,[this]{if(!view_||!view_->isVisible())return;auto* tabs=view_->findChild<QTabWidget*>("pgn-social-sections");if(tabs&&tabs->currentIndex()==0)view_->refresh();});refresh_.start();
 }
 ~SocialDisplaySession()override{finishOpen();if(dialog_)delete dialog_;}
 void decorate(social::Snapshot snapshot,social::Services::Reply done){resolver_.decorate(std::move(snapshot),std::move(done));}
 void readOwnOperator(QString address,std::function<void(QString,QString)> done){resolver_.readOwnOperator(std::move(address),std::move(done));}
 void readActivityOwner(QString actor,std::function<void(QString,QString)> done){resolver_.readActivityOwner(std::move(actor),std::move(done));}
 void readOperatorNames(social::LeaderboardPeriod period,QStringList operators,social::LeaderboardNamesReply done,
                        std::function<QString()> readCurrentTip={}){
  resolver_.readOperatorNames(std::move(period),std::move(operators),std::move(done),std::move(readCurrentTip));
 }
 std::function<void(QString)> linkActivity;
 // pages: the all-time leaderboard of this node. From then on a name already shown by a
 // ranked miner is not sent, and nameTaken is told so the agreement can be withdrawn.
 void guardNames(social::LeaderboardPageReader pages){
  if(availability_)availability_->deleteLater();
  availability_=new social::PublicNameAvailability(identity_,std::move(pages),
   [this](social::LeaderboardPeriod period,QStringList operators,social::LeaderboardNamesReply done){
    resolver_.readOperatorNames(std::move(period),std::move(operators),std::move(done));
   },this);
 }
 std::function<void(QString)> nameTaken;
 // Every outcome of the automatic public name, "checking" included.
 std::function<void(QString,QString)> nameStatus;
 // The name the network shows for this profile, empty when it shows none.
 std::function<void(QString)> nameShown;
 void ensureMiningName(const QString& address){
  miningAddress_=address;
  if(linkActivity)linkActivity(address);
  const QSettings profile;
  automaticName_.setPublicProfileName(confirmedSocialProfileName(profile));
  automaticName_.ensure(address);
 }
 // A Full Node that does not mine: its own wallet address carries the public name; no mining activity is linked.
 void ensureNodeName(const QString& address){
  const QSettings profile;
  automaticName_.setPublicProfileName(confirmedSocialProfileName(profile));
  automaticName_.ensure(address);
 }
 void open(QString key={}){
  if(!view_||!view_->isVisible()||(opening_&&pendingKey_==key))return;
  opening_=true;pendingKey_=key;view_->setCursor(Qt::BusyCursor);
  // At most one request in flight per explicit opening, 10 seconds of loading
  // retries, and no signing/submission. A changed intent invalidates old work.
  const auto generation=++openGeneration_;const QPointer<SocialDisplaySession> weak(this);
  QTimer::singleShot(10000,this,[weak,generation]{if(!weak||generation!=weak->openGeneration_||!weak->opening_)return;weak->finishOpen();if(weak->view_&&weak->view_->isVisible())QMessageBox::information(weak->view_,"Public name association","The Native name registry is still loading. Please retry this action. No name was published.");});
  requestOpen(std::move(key),generation,40);
 }
};
}
