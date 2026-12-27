#pragma once
#include "ui/component_versions_dialog.h"
#include "ui/render/update_button.h"
#include "update/component_update_service.h"
#include <QHBoxLayout>
#include <QJsonArray>
#include <QLabel>
#include <QFileInfo>
#include <QPointer>
#include <QPushButton>
#include <QToolButton>
#include <QStyle>
#include <QTimer>
#include <QDateTime>
#include <QtConcurrent/QtConcurrentRun>
#include <functional>
#include <stdexcept>

namespace pgn::ui {
// A compact view of the verified files in the installed update package.
// Unknown remote metadata is deliberately never rendered as "up to date".
class ComponentStatusStrip final:public QWidget {
public:
 explicit ComponentStatusStrip(ComponentVersionsContext context,QWidget* parent=nullptr)
  :QWidget(parent),context_(std::move(context)){
  setObjectName("pgn-component-status-strip");
  auto* layout=new QHBoxLayout(this);layout->setContentsMargins(0,0,0,0);layout->setSpacing(3);
  updates_=new UpdateButton(this);updates_->setObjectName("pgn-component-update-status");updates_->setText("Updates · not checked");updates_->setAccessibleName("Software updates and installed versions");updates_->setCursor(Qt::PointingHandCursor);layout->addWidget(updates_);
  connect(updates_,&QToolButton::clicked,this,[this]{openComponents();});
  setStyleSheet("QToolButton{font-family:'Segoe UI';font-size:12px;color:#a6c1c8;background:#0c2028;border:1px solid #20414d;border-radius:5px;padding:4px 7px;}QToolButton:hover{color:#efffff;border-color:#46cbb5;background:#12323a;}QToolButton:focus{border-color:#f1c572;}QToolButton[state=current]{color:#9de1d1;}QToolButton[state=unidentified],QToolButton[state=update],QToolButton[state=stale],QToolButton[state=unknown],QToolButton[state=ahead]{color:#edc17c;}"
   "QToolButton[state=download]{color:#e8fffb;}QToolButton[state=ready]{color:#69efc5;}QToolButton[state=update]:!hover:!focus{border-color:#ffad4a;}QToolButton[state=ready]:!hover:!focus{border-color:#69efc5;}");
  refreshTooltip();
  profileIdentity_=componentProfileIdentity(context_);refreshLocal();
  if(!context_.coreProfilePath.isEmpty()){
   auto* profileClock=new QTimer(this);profileClock->setInterval(1000);profileClock->setTimerType(Qt::CoarseTimer);
   connect(profileClock,&QTimer::timeout,this,[this]{
    // Only a profile file whose time or size moved is read and hashed again; one stat a second is cheap.
    const QFileInfo file(context_.coreProfilePath);const auto stamp=qMakePair(file.exists()?file.lastModified().toMSecsSinceEpoch():-1,file.exists()?file.size():-1);
    if(stamp==profileStamp_)return;profileStamp_=stamp;
    const auto identity=componentProfileIdentity(context_);if(identity==profileIdentity_)return;
    profileIdentity_=identity;++profileRevision_;
    const auto previousGenesis=context_.genesisHash;context_=refreshComponentVersionsContext(context_);
    if(previousGenesis!=context_.genesisHash){
     remoteFresh_=false;lastFailure_.clear();
     setProperty("pgn_component_authenticated_catalog",QVariant{});
     setProperty("pgn_component_last_checked_utc",QVariant{});
    }
    resetUpdateRetries();refreshLocal();if(dialog_)dialog_->refreshLocal();
   });profileClock->start();
  }
  // A running client must discover a later release without reopening the menu.
  // Signed metadata only: optional installation is never triggered by this clock.
  if(context_.fetchOnOpen){
   retry_=new QTimer(this);retry_->setObjectName("pgn-component-update-retry");
   retry_->setSingleShot(true);
   connect(retry_,&QTimer::timeout,this,[this]{checkSignedUpdates();});
   auto* refresh=new QTimer(this);refresh->setObjectName("pgn-component-update-refresh");
   refresh->setTimerType(Qt::CoarseTimer);refresh->setInterval(10*60*1000);
   connect(refresh,&QTimer::timeout,this,[this]{
    if(dialog_||checkInProgress())return;
    resetUpdateRetries();checkSignedUpdates();
   });
   refresh->start();
   QTimer::singleShot(0,this,[this]{checkSignedUpdates();});
  }
 }
 void refreshLocal(){
  if(localBusy_){localAgain_=true;return;}
  localBusy_=true;context_=refreshComponentVersionsContext(context_);const auto revision=profileRevision_;
  auto* watcher=new QFutureWatcher<QJsonObject>(this);
  connect(watcher,&QFutureWatcher<QJsonObject>::finished,this,[this,watcher,revision]{
   localBusy_=false;const auto value=watcher->result();watcher->deleteLater();
   if(revision==profileRevision_)presentLocal(value);
   if(localAgain_||revision!=profileRevision_){localAgain_=false;refreshLocal();return;}
   if(context_.fetchOnOpen&&!remoteFresh_&&!(retry_&&retry_->isActive()))checkSignedUpdates();
  });
  watcher->setFuture(QtConcurrent::run([context=context_]{return inspectInstalledPackageComponentVersions(context);}));
 }
 void presentLocal(const QJsonObject& snapshot){
  setProperty("pgn_component_local_snapshot",snapshot);
  if(remoteFresh_)presentPublished(property("pgn_component_authenticated_catalog").toJsonObject());
  else refreshTooltip();
 }
 void presentPublished(const QJsonObject& catalog){
  setProperty("pgn_component_release_catalog",catalog);
  if(catalog.value("schema")=="PGN_AUTHENTICATED_COMPONENT_VIEW_V1"&&catalog.value("publisher_authenticated").toBool()){
   remoteFresh_=true;
   resetUpdateRetries();lastFailure_.clear();
   setProperty("pgn_component_authenticated_catalog",catalog);
   setProperty("pgn_component_last_checked_utc",catalog.value("checked_at_utc").toString());
   QMap<QString,QString> available;
   for(const auto& value:catalog.value("components").toArray()){
    const auto row=value.toObject();
    available.insert(row.value("id").toString(),row.value("version").toString());
   }
   int changes=0,unknown=0,ahead=0;
   for(const auto& id:componentIds()){
    const auto row=installed(id);
    const auto comparison=row.value("state")=="matched_local_manifest"?
        pgn::update::componentVersionComparison(row.value("version").toString(),available.value(id)):std::optional<int>{};
    if(!comparison)++unknown;
    else if(*comparison<0)++changes;
    else if(*comparison>0)++ahead;
   }
   if(changes)presentUpdateStatus(QString("Updates · %1 available").arg(changes),"update");
   else if(unknown)presentUpdateStatus("Updates · partially verified","unknown");
   else if(ahead)presentUpdateStatus("Updates · newer installed","current");
   else presentUpdateStatus("Updates · up to date","current");
   return;
  }
  if(property("pgn_component_authenticated_catalog").isValid())return;
  const bool available=catalog.value("component_versions_available").toBool();
  presentUpdateStatus(available?"Updates · review":"Updates · versions unavailable","unknown",
     available?QString{}:QString("No verified component version catalogue is available."));
 }
 void presentUpdateChecking(){
  remoteFresh_=false;
  presentUpdateStatus("Updates · checking","checking","Checking signed published versions."+checkDateHint());
 }
 void presentUpdateFailure(const QString& error){
  lastFailure_=error;remoteFresh_=false;
  const bool github=pgn::update::componentUpdateGithubUnavailable(error);
  const bool offline=pgn::update::componentUpdateServerUnreachable(error);
  if(!github&&!offline)resetUpdateRetries();
  scheduleRetry();
  presentUpdateStatus(github?"Updates · GitHub unavailable":offline?"Updates · connection failed":"Updates · check failed",
      "stale",error+checkDateHint()+(retry_&&retry_->isActive()?"\nA background retry is scheduled.":""));
 }
 void checkSignedUpdates(){
  if(dialog_||checkInProgress())return;
  if(retry_)retry_->stop();
  preparingCheck_=true;const auto revision=profileRevision_;
  presentUpdateChecking();
  auto* watcher=new QFutureWatcher<PreparedCheck>(this);
  connect(watcher,&QFutureWatcher<PreparedCheck>::finished,this,[this,watcher,revision]{
   auto check=watcher->result();watcher->deleteLater();preparingCheck_=false;
   if(revision!=profileRevision_){if(!localBusy_)checkSignedUpdates();return;}
   if(dialog_)return;
   if(!check.error.isEmpty()){presentUpdateFailure(check.error);return;}
   if(updateService_)updateService_->deleteLater();
   updateService_=new pgn::update::ComponentUpdateService(std::move(check.deployment),this);
   updateService_->onResult=[this,revision](const QJsonObject& value){
    if(revision==profileRevision_&&!dialog_)presentPublished(value);
    else if(revision!=profileRevision_&&!localBusy_)checkSignedUpdates();
   };
   updateService_->onError=[this,revision](const QString& error){
    if(revision==profileRevision_&&!dialog_)presentUpdateFailure(error);
    else if(revision!=profileRevision_&&!localBusy_)checkSignedUpdates();
   };
   if(!updateService_->start(check.request))presentUpdateFailure("The signed update check could not start.");
  });
  watcher->setFuture(QtConcurrent::run([context=context_,installed=property("pgn_component_local_snapshot").toJsonObject()]{
   PreparedCheck check;
   try{
    const auto root=QFileInfo(context.manifestPath).absolutePath();
    check.deployment=pgn::update::componentUpdateDeployment(root,context.testnet);
    if(!context.genesisHash.isEmpty()&&context.genesisHash!=check.deployment.context.value("genesis_hash").toString())
     throw std::runtime_error("Update deployment differs from the active Core epoch");
    check.request=pgn::update::componentUpdateRequest(check.deployment,installed,root,context.mutableDataRoot,"check",{"ui","core","gpu","cpu"});
    pgn::update::warmComponentUpdateHelper(check.deployment);
   }catch(const std::exception& error){check.error=QString::fromUtf8(error.what());}
   return check;
  }));
 }
 // What the footer says, for a command without a screen. The dialog's own words come first while it works.
 QJsonObject told()const{
  const bool working=!dialogLabel_.isEmpty();
  // The installed files are still being read: what the footer says meanwhile is not the answer yet.
  if(!working&&localBusy_)return {{"state","checking"},{"label","Updates · checking"}};
  auto detail=dialog_?dialog_->statusText():updateDetail_;
  if(detail.isEmpty()&&state_=="unknown"){
   QStringList names;
   for(const auto& id:componentIds())if(installed(id).value("state")!="matched_local_manifest")names<<id.toUpper();
   detail="These installed files are not the published ones: "+names.join(", ")+".";
  }
  return {{"state",working?dialogState_:state_},{"label",working?dialogLabel_:label_},{"detail",detail},{"working",dialog_&&dialog_->installing()}};
 }
 // The dialog does the work, so an update asked by a command passes every check of the buttons.
 bool installAll(){
  if(dialog_?dialog_->installing():state_!="update")return false;
  if(!dialog_)openComponents();
  dialog_->installAll();return true;
 }
 void openComponents(){
  if(dialog_){dialog_->show();dialog_->raise();dialog_->activateWindow();return;}
  if(retry_)retry_->stop();
  dialog_=new ComponentVersionsDialog(context_,this);dialog_->setAttribute(Qt::WA_DeleteOnClose);
  const auto installed=property("pgn_component_local_snapshot").toJsonObject();
  if(!installed.isEmpty())dialog_->presentLocal(installed);
  if(remoteFresh_)dialog_->presentPublished(property("pgn_component_authenticated_catalog").toJsonObject());
  const QPointer<ComponentStatusStrip> guard(this);
  dialog_->onPublishedCatalog=[guard](const QJsonObject& value){if(guard)guard->presentPublished(value);};
  dialog_->onPublishedFailure=[guard](const QString& error){if(guard)guard->presentUpdateFailure(error);};
  dialog_->installEventFilter(this);
  if(auto* install=dialog_->findChild<QPushButton*>("pgn-components-install"))install->installEventFilter(this);
  connect(dialog_,&QObject::destroyed,this,[this]{QTimer::singleShot(0,this,[this]{
   followDialog();
   refreshLocal();
   if(context_.fetchOnOpen&&!remoteFresh_&&lastFailure_.isEmpty())checkSignedUpdates();
   else scheduleRetry();
  });});
  dialog_->show();
 }
protected:
 // The dialog already publishes the bytes its download received, and shows its install button once they are verified.
 bool eventFilter(QObject* watched,QEvent* event)override{
  const auto type=event->type();
  const bool news=type==QEvent::DynamicPropertyChange?static_cast<QDynamicPropertyChangeEvent*>(event)->propertyName()=="pgn_update_progress"
   :watched!=dialog_&&(type==QEvent::ShowToParent||type==QEvent::HideToParent||type==QEvent::EnabledChange);
  // Several of these come together at the end of a download: they are read once, after the last one.
  if(news&&!following_){following_=true;QTimer::singleShot(0,this,[this]{following_=false;followDialog();});}
  return QWidget::eventFilter(watched,event);
 }
private:
 void followDialog(){
  QString label,state,widest;double received=-1;
  if(dialog_){
   const auto progress=dialog_->property("pgn_update_progress").toJsonObject();
   const auto stage=progress.value("stage").toString();
   const auto done=progress.value("completed").toDouble(),total=progress.value("total").toDouble();
   const auto* install=dialog_->findChild<QPushButton*>("pgn-components-install");
   if(stage=="download"&&total>0){
    const auto words=[total](double bytes){return QString("Updates · %1 of %2 MB").arg(bytes/1000000.,0,'f',1).arg(total/1000000.,0,'f',1);};
    label=words(done);state="download";received=done/total;
    // Wide enough for the last figure from the start: the footer does not move while the bytes arrive.
    widest=words(total);
   }else if(stage=="verify"||stage=="prepare"){label="Updates · verifying";state="download";received=1;}
   else if(stage=="drain"||stage=="startup"){label="Updates · installing";state="download";received=1;}
   else if(install&&!install->isHidden()&&install->isEnabledTo(dialog_)){label="Updates · ready to install";state="ready";received=1;}
  }
  dialogLabel_=label;dialogState_=state;received_=received;
  showStatus();
  const auto metrics=updates_->fontMetrics();
  updates_->setMinimumWidth(widest.isEmpty()?0:updates_->sizeHint().width()-metrics.horizontalAdvance(label)+metrics.horizontalAdvance(widest));
 }
 void showStatus(){
  if(dialogLabel_.isEmpty())updates_->say(label_,state_);
  else updates_->say(dialogLabel_,dialogState_,received_);
 }
 static const QStringList& componentIds(){
  static const QStringList ids{"ui","core","gpu","cpu"};
  return ids;
 }
 QJsonObject installed(const QString& id)const{
  const auto components=property("pgn_component_local_snapshot").toJsonObject().value("components").toArray();
  for(const auto& value:components)if(value.toObject().value("id")==id)return value.toObject();
  return {};
 }
 void refreshTooltip(){
  QStringList lines;
  if(!updateDetail_.isEmpty())lines<<updateDetail_;
  for(const auto& id:componentIds()){
   const auto row=installed(id);
   const auto version=row.value("state")=="matched_local_manifest"?row.value("version").toString():
       row.isEmpty()?QString("checking"):row.value("code_root").toString().isEmpty()?QString("not configured"):QString("unverified");
   lines<<id.toUpper()+" · "+version;
  }
  lines<<"Open to manage the installed update package.";
  updates_->setToolTip(lines.join('\n'));
 }
 void presentUpdateStatus(const QString& label,const char* state,const QString& detail={}){
  label_=label;state_=QString::fromLatin1(state);
  showStatus();
  updateDetail_=detail;
  refreshTooltip();
 }
 struct PreparedCheck {pgn::update::ComponentUpdateDeployment deployment;QJsonObject request;QString error;};
 QString checkDateHint()const{
  const auto checked=property("pgn_component_last_checked_utc").toString();
  return checked.isEmpty()?QString("\nNo successful version check yet."):QString("\nLast successful check: ")+checked;
 }
 bool checkInProgress()const{return preparingCheck_||(updateService_&&updateService_->busy());}
 void resetUpdateRetries(){if(retry_)retry_->stop();retryAttempt_=0;}
 void scheduleRetry(){
  static constexpr int delays[]{2000,5000,15000};
  const bool transient=pgn::update::componentUpdateGithubUnavailable(lastFailure_)||
                       pgn::update::componentUpdateServerUnreachable(lastFailure_);
  if(retry_&&!dialog_&&!retry_->isActive()&&transient&&retryAttempt_<3)
   retry_->start(delays[retryAttempt_++]);
 }
 ComponentVersionsContext context_;UpdateButton* updates_{};QPointer<ComponentVersionsDialog> dialog_;
 pgn::update::ComponentUpdateService* updateService_{};QTimer* retry_{};int retryAttempt_{};QString lastFailure_,updateDetail_;
 QString label_="Updates · not checked",state_,dialogLabel_,dialogState_;double received_{-1};bool following_{};
 bool remoteFresh_{},localBusy_{},localAgain_{},preparingCheck_{};QByteArray profileIdentity_;QPair<qint64,qint64> profileStamp_{-2,-2};quint64 profileRevision_{};
};
}
