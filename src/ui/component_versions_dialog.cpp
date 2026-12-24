#include "app/horizon_user_paths.h"
#include "ui/component_versions_dialog.h"
#include "ui/loading_outline.h"
#include "wallet/installed_core_binding.h"
#include "update/component_catalog.h"
#ifdef Q_OS_WIN
#include <algorithm>
#endif
#include <QSignalBlocker>
#include <QDateTime>
#include <QCryptographicHash>
#include <QCoreApplication>
#include <QCloseEvent>
#include <QResizeEvent>
#include <QScrollBar>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFutureWatcher>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QMessageBox>
#include <QColor>
#include <QPushButton>
#include <QProgressBar>
#include <QTableWidget>
#include <QTimer>
#include <QFontMetrics>
#include <QScrollArea>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>
namespace pgn::ui {
namespace {
const QStringList ids{"ui","core","gpu","cpu"},names{"Interface","Core","GPU engine (local)","CPU engine (local)"};
QString codeDirectory(const QString& path){const QFileInfo info(path);return info.isDir()?info.canonicalFilePath():QString{};}
QLabel* label(const QString& text={}){auto* value=new QLabel(text);value->setTextFormat(Qt::PlainText);value->setWordWrap(true);return value;}
QTableWidget* table(const QStringList& headers){auto* value=new QTableWidget(0,headers.size());value->setHorizontalHeaderLabels(headers);value->verticalHeader()->hide();value->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);value->horizontalHeader()->setStretchLastSection(true);value->horizontalHeader()->setFixedHeight(32);value->setEditTriggers(QAbstractItemView::NoEditTriggers);value->setSelectionBehavior(QAbstractItemView::SelectRows);value->setSelectionMode(QAbstractItemView::SingleSelection);return value;}
void identifyInstalledCpu(ComponentVersionsContext& context,const QString& app){
 // This dialog inventories the installed local update components, just as for
 // GPU/Core/UI. A remote worker profile describes execution, not local bytes.
 const auto root=QDir(app).filePath("EngineRuntime/cpu");
 context.codeRoots.insert("cpu",codeDirectory(root));
 auto program=QDir(root).filePath("horizon-cpu-controller");
#ifdef Q_OS_WIN
 program+=".exe";
#endif
 const QFileInfo file(program);
 if(file.isAbsolute()&&file.isFile()&&file.isExecutable())context.primaryPrograms.insert("cpu",file.canonicalFilePath());
}
}
ComponentVersionsContext walletComponentVersionsContext(const QString& productRoot,const QString& runtimeDirectory,bool testnet){
 ComponentVersionsContext context;context.testnet=testnet;const auto app=QCoreApplication::applicationDirPath();context.manifestPath=QDir(app).filePath("components.json");context.codeRoots.insert("ui",codeDirectory(app));context.primaryPrograms.insert("ui",QCoreApplication::applicationFilePath());
 context.applicationRoot=pgn::app::cleanApplicationRoot(productRoot);context.mutableDataRoot=pgn::app::mutableDataRoot(productRoot);
 const auto engine=QDir(app).filePath("EngineRuntime");
 context.codeRoots.insert("gpu",codeDirectory(engine));
 auto gpuHost=QDir(engine).filePath("network/horizon-engine-host");
#ifdef Q_OS_WIN
 gpuHost+=".exe";
#endif
 context.primaryPrograms.insert("gpu",gpuHost);
 identifyInstalledCpu(context,app);
 context.coreProfilePath=QDir(runtimeDirectory).filePath("wallet-core.json");
 return refreshComponentVersionsContext(std::move(context));
}
QByteArray componentProfileIdentity(const ComponentVersionsContext& context){
 if(context.coreProfilePath.isEmpty())return {};
 return pgn::wallet::readInstalledCoreProfile(context.coreProfilePath).identity;
}
ComponentVersionsContext refreshComponentVersionsContext(ComponentVersionsContext context){
 if(context.coreProfilePath.isEmpty())return context;
 context.codeRoots.remove("core");context.primaryPrograms.remove("core");context.genesisHash.clear();
 const auto profile=pgn::wallet::readInstalledCoreProfile(context.coreProfilePath);
 context.profileIdentity=profile.identity;
 const auto binding=pgn::wallet::installedCoreBinding(context.applicationRoot,profile,context.testnet);
 if(!binding.program.isEmpty()){
  context.genesisHash=binding.genesis;const QFileInfo executable(binding.program);
  context.codeRoots.insert("core",executable.canonicalPath());context.primaryPrograms.insert("core",executable.canonicalFilePath());
 }
 return context;
}
static QJsonObject inspectResolvedLocalComponentVersions(const ComponentVersionsContext& context,ComponentInventory mode){
 QJsonObject snapshot{{"schema","PGN_LOCAL_COMPONENT_VIEW_V1"},{"manifest_state","absent"},{"components",QJsonArray{}},{"release_version",QJsonValue{}},{"published",QJsonValue{}}};QJsonObject declarations;QString reason="No local component manifest is present.";
 QFile file(context.manifestPath);
 if(file.exists()){
  snapshot.insert("manifest_state","invalid");reason="The local component manifest is unavailable or invalid.";
  if(file.open(QIODevice::ReadOnly)&&file.size()<=2*1024*1024){QJsonParseError parse;const auto doc=QJsonDocument::fromJson(file.readAll(),&parse);const auto manifest=doc.object();const auto components=manifest.value("components").toArray();bool valid=parse.error==QJsonParseError::NoError&&doc.isObject()&&manifest.value("schema")=="PGN_COMPONENT_MANIFEST_V1"&&components.size()<=4&&manifest.value("components").isArray()&&manifest.value("published").isBool()&&(manifest.value("network")=="testnet"||manifest.value("network")=="main");
   for(const auto& value:components){const auto entry=value.toObject();const auto id=entry.value("id").toString();if(!pgn::update::componentId(id)||declarations.contains(id)){valid=false;break;}declarations.insert(id,entry);}
   if(valid){snapshot.insert("manifest_state","valid");snapshot.insert("published",manifest.value("published"));snapshot.insert("network",manifest.value("network"));if(pgn::update::versionText(manifest.value("release_version").toString()))snapshot.insert("release_version",manifest.value("release_version"));reason="Component has no declared matching local version.";}
   else declarations={};
  }
 }
 QJsonArray rows;
 for(const auto& id:ids){QJsonObject observed{{"id",id},{"state","unidentified"},{"version",QJsonValue{}},{"reason",reason}};const auto root=context.codeRoots.value(id);if(!root.isEmpty()&&declarations.contains(id)){
   const auto declaration=declarations.value(id).toObject();
#ifdef Q_OS_WIN
   if(mode==ComponentInventory::Files){
    const QDir package(QFileInfo(context.manifestPath).absolutePath());
    const QMap<QString,QString> prefixes{{"core","Core"},{"gpu","EngineRuntime"},{"cpu","EngineRuntime/cpu"}};
    const auto prefix=prefixes.value(id);
    auto inventoryRoot=root;
    if(!prefix.isEmpty()&&root==codeDirectory(package.filePath(prefix))){
     const auto paths=declaration.value("files").toArray();
     const auto packageRelative=std::all_of(paths.begin(),paths.end(),[&prefix](const QJsonValue& item){
      return item.toObject().value("path").toString().startsWith(prefix+'/');
     });
     if(packageRelative)inventoryRoot=package.absolutePath();
    }
    observed=pgn::update::inspectComponent(inventoryRoot,declaration,context.primaryPrograms.value(id));
   }
#else
   if(mode==ComponentInventory::Files)observed=pgn::update::inspectComponent(root,declaration,context.primaryPrograms.value(id));
#endif
   else {
    const auto program=QFileInfo(context.primaryPrograms.value(id));
    const auto version=declaration.value("version").toString();
    if(program.isFile()&&program.isExecutable()&&!program.canonicalFilePath().isEmpty()&&pgn::update::versionText(version)){
     observed.insert("state","reported_local_manifest");observed.insert("version",version);
     observed.insert("reason","Version declared by the local manifest. Files are checked when preparing an update.");
    }
   }
  }else if(root.isEmpty())observed.insert("reason","The local code root is unknown.");observed.insert("code_root",root);rows.append(observed);}
 snapshot.insert("inventory_mode",mode==ComponentInventory::Manifest?"manifest":"files");
 snapshot.insert("components",rows);return snapshot;
}
QJsonObject inspectLocalComponentVersions(const ComponentVersionsContext& context,ComponentInventory mode){
 return inspectResolvedLocalComponentVersions(refreshComponentVersionsContext(context),mode);
}
QJsonObject inspectInstalledPackageComponentVersions(const ComponentVersionsContext& context,ComponentInventory mode){
 auto package=context;
 package.codeRoots.remove("core");
 package.primaryPrograms.remove("core");
 if(!package.manifestPath.isEmpty()){
  const QDir root(QFileInfo(package.manifestPath).absolutePath());
  const auto core=root.filePath("Core");
  auto program=QDir(core).filePath("pgn-core");
#ifdef Q_OS_WIN
  program+=".exe";
#endif
  package.codeRoots.insert("core",codeDirectory(core));
  package.primaryPrograms.insert("core",program);
 }
 return inspectResolvedLocalComponentVersions(package,mode);
}
static constexpr auto RestartRequiredProperty="pgn_update_restart_required";
static constexpr auto RestartRequiredMessage="Installation completed. Reopen Horizon to use the installed version.";
static bool updateRestartRequired(){
 return QCoreApplication::instance()->property(RestartRequiredProperty).toBool();
}
ComponentVersionsDialog::ComponentVersionsDialog(ComponentVersionsContext context,QWidget* parent):QDialog(parent),context_(std::move(context)){
 setObjectName("pgn-component-versions");setWindowTitle("Software updates");resize(850,400);
 auto font=QFontDatabase::systemFont(QFontDatabase::GeneralFont);
#ifdef Q_OS_WIN
 font.setFamily("Segoe UI");
#endif
 font.setPointSize(10);setFont(font);
 setStyleSheet("QDialog{background:#061219;color:#dcefeb;}QLabel,QTableWidget,QPushButton{color:#dcefeb;}QTableView::indicator{width:14px;height:14px;border:1px solid #5ea596;border-radius:3px;background:#102c35;}QTableView::indicator:checked{background:#71d8bd;}QLabel,QTableWidget,QPushButton,QHeaderView::section{font-family:'"+font.family()+"';font-size:10pt;}QTableWidget{background:#091d25;border:1px solid #28505e;border-radius:8px;gridline-color:#173741;}QHeaderView::section{background:#102c35;color:#9fcacb;border:0;padding:8px;}QPushButton{padding:8px 14px;border:1px solid #2d5c68;border-radius:6px;background:#102c35;}QPushButton:hover{border-color:#5ad9bd;}QPushButton:disabled{color:#65818b;}QPushButton#pgn-components-prepare,QPushButton#pgn-components-install{background:#e5b96b;color:#14202a;font-weight:600;}");
 auto* box=new QVBoxLayout(this);box->setSizeConstraint(QLayout::SetMinimumSize);box->setContentsMargins(20,18,20,18);box->setSpacing(12);
 auto* title=label("Keep Horizon up to date");title->setStyleSheet("font-size:18px;font-weight:600;color:#f2f9f7;");box->addWidget(title);
 box->addWidget(label("Choose individual components or select every available update. Nothing installs automatically."));
 localSummary_=label("Checking installed files…");localSummary_->setObjectName("pgn-components-local-summary");box->addWidget(localSummary_);
 components_=table({"Component","Installed","Available","Status"});components_->setObjectName("pgn-components-table");components_->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);components_->horizontalHeader()->setSectionResizeMode(0,QHeaderView::Fixed);components_->setColumnWidth(0,200);components_->verticalHeader()->setDefaultSectionSize(34);components_->setRowCount(ids.size());
 components_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
 box->addWidget(components_);
 components_->ensurePolished();
 const auto fitTable=[this]{
  const auto* bar=components_->horizontalScrollBar();
  const int horizontal=bar->maximum()>0?bar->sizeHint().height():0;
  components_->setFixedHeight(components_->horizontalHeader()->height()+components_->verticalHeader()->length()+2*components_->frameWidth()+horizontal);
 };
 connect(components_->horizontalScrollBar(),&QScrollBar::rangeChanged,this,[fitTable](int,int){fitTable();});
 fitTable();
 auto* line=new QHBoxLayout;selectAll_=new QPushButton("Select available updates");selectAll_->setObjectName("pgn-components-select-all");refresh_=new QPushButton("Check for updates");refresh_->setObjectName("pgn-components-check");line->addWidget(selectAll_);line->addStretch();line->addWidget(refresh_);box->addLayout(line);
 status_=label("Available versions are checked against signed publisher metadata.");status_->setObjectName("pgn-components-status");status_->setAlignment(Qt::AlignLeft|Qt::AlignTop);
 statusViewport_=new QScrollArea(this);statusViewport_->setObjectName("pgn-components-status-viewport");statusViewport_->setWidget(status_);statusViewport_->setWidgetResizable(true);
 statusViewport_->setFrameShape(QFrame::NoFrame);statusViewport_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
 statusViewport_->viewport()->setStyleSheet("background:#061219;");status_->setStyleSheet("background:#061219;color:#dcefeb;");
 box->addWidget(statusViewport_);updateStatusExtent();
 progress_=new QProgressBar;progress_->setObjectName("pgn-components-progress");progress_->setMinimumHeight(22);progress_->hide();box->addWidget(progress_);
 auto* controls=new QHBoxLayout;auto* close=new QPushButton("Close");close->setObjectName("pgn-components-close");controls->addWidget(close);
 restore_=new QPushButton("Restore previous version");restore_->setObjectName("pgn-components-restore");restore_->hide();controls->addWidget(restore_);
 connect(restore_,&QPushButton::clicked,this,[this]{restorePrevious();});controls->addStretch();cancel_=new QPushButton("Cancel download");cancel_->hide();controls->addWidget(cancel_);
 prepare_=new QPushButton("Download selected");prepare_->setObjectName("pgn-components-prepare");prepare_->setEnabled(false);controls->addWidget(prepare_);install_=new QPushButton("Restart and install");install_->setObjectName("pgn-components-install");install_->hide();controls->addWidget(install_);box->addLayout(controls);
 connect(close,&QPushButton::clicked,this,&QDialog::close);new LoadingOutline(refresh_,[this]{return localBusy_?QStringLiteral("Checking installed files\u2026"):QString{};});connect(refresh_,&QPushButton::clicked,this,[this]{refreshLocal();});
 connect(selectAll_,&QPushButton::clicked,this,[this]{
  for(int row=0;row<components_->rowCount();++row){
   auto* item=components_->item(row,0);
   if(!item||!(item->flags()&Qt::ItemIsUserCheckable))continue;
   if(coreRepairOffered_&&item->data(Qt::UserRole)=="core")continue;
   item->setCheckState(Qt::Checked);
  }
 });
 connect(components_,&QTableWidget::itemChanged,this,[this]{if(!busy_&&!installStarted_&&!updateRestartRequired()){preparedRequest_={};install_->hide();prepare_->show();prepare_->setEnabled(!selected().isEmpty());updateRecovery();}});
 connect(prepare_,&QPushButton::clicked,this,[this]{prepareSelected();});connect(install_,&QPushButton::clicked,this,[this]{installPrepared();});connect(cancel_,&QPushButton::clicked,this,[this]{
  if(preparationInventory_){preparationInventory_.clear();setBusy(false);setStatus("Update cancelled. Installed components are unchanged.");return;}
  if(service_)service_->cancel();
 });
 resultPoll_=new QTimer(this);resultPoll_->setInterval(500);connect(resultPoll_,&QTimer::timeout,this,[this]{
  const bool exited=detachedInstall_.hasExited();
  if(exited&&!installerExitObserved_.isValid())installerExitObserved_.start();
  const auto value=pgn::update::readDetachedComponentInstallResult(property("pgn_update_result_file").toString());
  const bool progress=pgn::update::validComponentUpdateProgress(value);
  const auto schema=value.value("schema").toString();
  // A terminal receipt may be briefly unreadable after the writer exits.
  const bool closedWithoutResult=exited&&installerExitObserved_.hasExpired(1500);
  // If the installer's end cannot be observed, stop waiting after a generous deadline.
  const bool silentTooLong=!closedWithoutResult&&installerStarted_.isValid()&&installerStarted_.hasExpired(installerResultDeadlineMs_);
  const bool missingResult=(closedWithoutResult||silentTooLong)&&(schema.isEmpty()||progress);
  if(progress&&!missingResult){if(!exited)presentProgress(value);return;}
  const bool stopped=schema=="PGN_UPDATE_INSTALL_RESULT_V1"
      &&value.value("publisher_authenticated")==QJsonValue(true)
      &&value.value("installation_committed")==QJsonValue(false)
      &&value.value("installation_performed")==QJsonValue(false)
      &&value.value("process_control_performed")==QJsonValue(true);
  const bool rollback=schema=="PGN_UPDATE_ROLLBACK_RESULT_V1"&&value.value("process_control_performed")==QJsonValue(true);
  const bool rolledBack=rollback&&value.value("installation_committed")==QJsonValue(true);
  const bool rollbackStopped=rollback&&value.value("installation_committed")==QJsonValue(false);
  const bool installed=(schema=="PGN_UPDATE_INSTALL_RESULT_V1"&&value.value("installation_committed")==QJsonValue(true))||rolledBack;
  const bool restored=schema=="PGN_UPDATE_RECOVERY_RESULT_V1"&&value.value("recovery_performed")==QJsonValue(true);
  if(schema=="PGN_UPDATE_HELPER_ERROR_V1"||stopped||rollbackStopped||missingResult){
   const bool installing=preparedRequest_.value("action")=="install";
   resultPoll_->stop();detachedInstall_={};installerStarted_.invalidate();installStarted_=false;setBusy(false);preparedRequest_={};
   install_->hide();prepare_->show();updateRecovery();
   if(installing&&schema=="PGN_UPDATE_HELPER_ERROR_V1"&&offerCoreRepair(value.value("error").toString())){
    if(isHidden())show();
    return;
   }
   if(schema=="PGN_UPDATE_HELPER_ERROR_V1")setStatus(value.value("error").toString("Installation could not finish. The previous version is retained."));
   else if(!recoveryNeeded_)setStatus(rollbackStopped?"The previous version did not start. Horizon kept the current version."
                                     :stopped?"Installation did not complete. Check for updates again."
                                     :silentTooLong?"The installer did not report a result in time. Horizon stopped waiting for it. Check for updates again."
                                     :"The installer closed and its result is unavailable. Check for updates again.");
   if(!recoveryNeeded_){
    if(isHidden()&&testAttribute(Qt::WA_DeleteOnClose))deleteLater();
    else if(inventoryProfileIdentity_!=componentProfileIdentity(context_))refreshLocal();
   }
  }
  else if(installed||restored){
   if(installed)QCoreApplication::instance()->setProperty(RestartRequiredProperty,true);
   resultPoll_->stop();detachedInstall_={};installerStarted_.invalidate();installStarted_=false;preparedRequest_={};setBusy(false);install_->hide();updateRecovery();
   if(isHidden()&&testAttribute(Qt::WA_DeleteOnClose))deleteLater();
   else if(restored)refreshLocal();
   setStatus(restored?"Horizon is ready to check for updates again."
             :rolledBack?"Previous version restored. Reopen Horizon to use it."
             :RestartRequiredMessage);
  }
 });
 QTimer::singleShot(0,this,[this]{refreshLocal();});
}
ComponentVersionsDialog::~ComponentVersionsDialog(){closing_=true;if(service_){service_->onResult={};service_->onError={};service_->onStatus={};service_->onProgress={};if(service_->busy())service_->cancel();}}
void ComponentVersionsDialog::resizeEvent(QResizeEvent* event){
 QDialog::resizeEvent(event);
 if(event->oldSize().width()!=event->size().width())updateStatusExtent();
}
void ComponentVersionsDialog::setStatus(const QString& message){
 status_->setText(message);
 updateStatusExtent();
}
void ComponentVersionsDialog::fitContentHeight(){
 if(!isVisible())return;
 auto* body=layout();
 body->activate();
 const int target=body->hasHeightForWidth()?body->heightForWidth(width()):body->sizeHint().height();
 if(target>0&&target!=height())resize(width(),target);
}
void ComponentVersionsDialog::updateStatusExtent(){
 if(!statusViewport_)return;
 const auto margins=layout()->contentsMargins();
 const int width=qMax(1,this->width()-margins.left()-margins.right());
 const int line=status_->fontMetrics().lineSpacing();
 const int maximum=5*line;
 // QLabel::heightForWidth never returns less than the label's minimum height:
 // clear the one set for the previous message, or the area can never shrink back.
 status_->setMinimumHeight(0);
 int preferred=status_->heightForWidth(width);
 if(preferred>maximum){
  const int scrollbarWidth=statusViewport_->verticalScrollBar()->sizeHint().width();
  preferred=status_->heightForWidth(qMax(1,width-scrollbarWidth));
 }
 status_->setMinimumHeight(qMax(line,preferred));
 statusViewport_->setFixedHeight(qBound(line,preferred,maximum));
 fitContentHeight();
}
bool ComponentVersionsDialog::keepDownloadInBackground(){
 // Closing never silently ends a download: the user chooses.
 const bool inspecting=!preparationInventory_.isNull();
 if(!inspecting&&(!downloading_||!service_||!service_->busy()))return false;
 bool keep=true;
 if(confirmKeepDownloading)keep=confirmKeepDownloading();
 else{
  QMessageBox box(QMessageBox::Question,inspecting?"Verifying installed files":"Download in progress",
   inspecting?"Keep checking installed files and download the selected update in the background?"
             :"The update is still downloading. Keep downloading in the background? Open Software updates again to see it.",
   QMessageBox::NoButton,this);
  auto* stay=box.addButton(inspecting?"Continue in background":"Keep downloading",QMessageBox::AcceptRole);
  auto* stop=box.addButton("Stop download",QMessageBox::DestructiveRole);
  box.setDefaultButton(stay);box.exec();
  keep=box.clickedButton()!=stop;
 }
 if(keep){
  // The verification or download may have finished inside the modal question.
  if(!preparationInventory_&&!downloading_)QTimer::singleShot(0,this,[this]{show();});
  return true;
 }
 if(preparationInventory_){preparationInventory_.clear();setBusy(false);return false;}
 downloading_=false;
 if(service_&&service_->busy())service_->cancel();
 return false;
}
void ComponentVersionsDialog::closeEvent(QCloseEvent* event){
 if(resultPoll_->isActive()||keepDownloadInBackground()){
  hide();
  event->ignore();
  return;
 }
 QDialog::closeEvent(event);
}
void ComponentVersionsDialog::reject(){
 if(resultPoll_->isActive()||keepDownloadInBackground()){
  hide();
  return;
 }
 QDialog::reject();
}
QStringList ComponentVersionsDialog::selected()const{
 QStringList result;for(int row=0;row<components_->rowCount();++row){const auto* item=components_->item(row,0);if(item&&(item->flags()&Qt::ItemIsUserCheckable)&&item->checkState()==Qt::Checked)result.append(item->data(Qt::UserRole).toString());}return result;
}
void ComponentVersionsDialog::setBusy(bool busy){
 busy_=busy;
 if(!busy)downloading_=false;
 components_->setColumnCount(4);
 setProperty("pgn_update_progress",QVariant{});
 progress_->setToolTip({});
 progress_->setFormat(busy?QStringLiteral("Starting…"):QString{});
 progress_->setRange(0,busy?0:1);
 progress_->reset();
 progress_->setVisible(busy);
 const bool actionsEnabled=!busy&&!updateRestartRequired();
 refresh_->setEnabled(actionsEnabled);components_->setEnabled(actionsEnabled);selectAll_->setEnabled(actionsEnabled);
 prepare_->setEnabled(actionsEnabled&&(recoveryNeeded_||!selected().isEmpty()));install_->setEnabled(actionsEnabled&&!preparedRequest_.isEmpty());
 restore_->setEnabled(actionsEnabled&&!localBusy_);
 cancel_->setVisible(busy&&!installStarted_);
 fitContentHeight();
}
void ComponentVersionsDialog::presentProgress(const QJsonObject& value){
 if(!pgn::update::validComponentUpdateProgress(value))return;
 const auto stage=value.value("stage").toString(),component=value.value("component").toString();
 const QMap<QString,QString> labels{{"metadata","Checking signed versions"},{"download","Downloading shared package"},{"verify","Verifying components"},{"prepare","Preparing installation"},{"drain","Saving mining checkpoints and stopping Core"},{"startup","Restarting and checking Horizon"},{"committed","Installation completed"}};
 const auto done=value.value("completed").toInteger(),total=value.value("total").toInteger();
 const auto set=[&](QProgressBar* bar){bar->show();if(total>0){
  // A bar counts up to 2,147,483,647: a larger package keeps its true share, and its exact bytes in the text.
  const qint64 scale=1+(total-1)/2147483647;bar->setRange(0,int(total/scale));bar->setValue(done==total?int(total/scale):int(done/scale));const bool megabytes=stage=="download"||stage=="verify";const auto amount=megabytes?QString("%1 / %2 MB").arg(double(done)/1000000.0,0,'f',1).arg(double(total)/1000000.0,0,'f',1):QString("%1 / %2%3").arg(done).arg(total).arg(stage=="prepare"?" files":"");bar->setFormat(bar==progress_?labels.value(stage)+" · %p% · "+amount:amount);bar->setToolTip(labels.value(stage)+" · "+amount);}else{bar->setRange(0,0);bar->setFormat(labels.value(stage));}};
 if(component.isEmpty()){set(progress_);setStatus(labels.value(stage));}
 else{const int row=ids.indexOf(component);if(row>=0){components_->setColumnCount(5);components_->setHorizontalHeaderItem(4,new QTableWidgetItem("Progress"));auto* cell=components_->cellWidget(row,4);auto* bar=cell?cell->findChild<QProgressBar*>():nullptr;if(!bar){auto* frame=new QWidget;
   auto* inside=new QHBoxLayout(frame);inside->setContentsMargins(8,5,8,5);
   bar=new QProgressBar(frame);bar->setObjectName("pgn-component-row-progress");bar->setMinimumWidth(132);
   bar->setAlignment(Qt::AlignCenter);bar->setStyleSheet("QProgressBar#pgn-component-row-progress{background:#0d303a;"
    "color:#e3ffff;border:1px solid #2b6570;border-radius:5px;text-align:center;font-size:12px;font-weight:600;}"
    "QProgressBar#pgn-component-row-progress::chunk{background:#207d73;border-radius:4px;}");
   inside->addWidget(bar);components_->setCellWidget(row,4,frame);}set(bar);}}
 setProperty("pgn_update_progress",value);
}
void ComponentVersionsDialog::updateRecovery(){
 const auto genesis=context_.genesisHash.isEmpty()?deployment_.context.value("genesis_hash").toString():context_.genesisHash;
 recoveryNeeded_=!updateRestartRequired()&&!genesis.isEmpty()&&pgn::update::componentUpdateNeedsRecovery(genesis);
 prepare_->setText(recoveryNeeded_?QStringLiteral("Retry update"):QStringLiteral("Download selected"));
 prepare_->setEnabled(!busy_&&!installStarted_&&!updateRestartRequired()&&
                      (recoveryNeeded_||(!localBusy_&&!selected().isEmpty())));
 if(recoveryNeeded_){
  prepare_->show();install_->hide();
  setStatus("The last update was interrupted. Retry to restart Horizon before installing the update.");
 }
 previousVersion_=recoveryNeeded_||updateRestartRequired()||genesis.isEmpty()?std::nullopt
  :pgn::update::componentUpdatePreviousVersion(genesis,QFileInfo(context_.manifestPath).absolutePath());
 restore_->setVisible(previousVersion_.has_value());
 restore_->setEnabled(!busy_&&!installStarted_&&!localBusy_);
 restore_->setToolTip(previousVersion_?QString("Go back to %1. Horizon restarts; wallets and results are not changed.")
  .arg(previousVersion_->isEmpty()?QString("the previous version"):"version "+*previousVersion_):QString{});
}
void ComponentVersionsDialog::restorePrevious(){
 if(busy_||localBusy_||installStarted_||updateRestartRequired()||!previousVersion_)return;
 const auto version=previousVersion_->isEmpty()?QString("the previous version"):"version "+*previousVersion_;
 const auto question=QString("Restore %1? Horizon saves mining checkpoints, then restarts with %1. Wallets and results are not changed.").arg(version);
 bool confirmed=false;
 if(confirmRestore)confirmed=confirmRestore(question);
 else{
  QMessageBox box(QMessageBox::Question,"Restore previous version",question,QMessageBox::NoButton,this);
  auto* restore=box.addButton("Restore and restart",QMessageBox::AcceptRole);
  box.addButton(QMessageBox::Cancel);box.setDefaultButton(QMessageBox::Cancel);box.exec();
  confirmed=box.clickedButton()==restore;
 }
 if(!confirmed)return;
 withUpdateService([this]{
  if(busy_||localBusy_||installStarted_||updateRestartRequired()||!previousVersion_)return;
  try{
   preparedRequest_=request("rollback",{});
   preparedRequest_.insert("activation",pgn::update::currentUpdateActivation(context_.applicationRoot,context_.mutableDataRoot));
  }catch(const std::exception& error){preparedRequest_={};setStatus(QString::fromUtf8(error.what()));return;}
  install_->hide();prepare_->show();
  installPrepared();
 });
}
void ComponentVersionsDialog::refreshLocal(){
 if(localBusy_||busy_||installStarted_||closing_)return;
 if(updateRestartRequired()){setBusy(false);setStatus(RestartRequiredMessage);return;}
 coreRepairOffered_=false;
 context_=refreshComponentVersionsContext(context_);
 const auto profile=context_.profileIdentity;
 if(preparedRequest_.value("action")=="install"&&preparedProfileIdentity_!=profile)invalidatePreparedUpdate();
 localBusy_=true;refresh_->setEnabled(false);localSummary_->setText("Checking installed files…");
 auto* watcher=new QFutureWatcher<QJsonObject>(this);localWatcher_=watcher;const QPointer<ComponentVersionsDialog> weak(this);
 connect(watcher,&QFutureWatcher<QJsonObject>::finished,this,[weak,watcher,profile]{
  if(!weak||weak->closing_)return;
  weak->localBusy_=false;weak->localWatcher_=nullptr;
  const auto value=watcher->result();watcher->deleteLater();
  if(componentProfileIdentity(weak->context_)!=profile){weak->invalidatePreparedUpdate();return;}
  weak->inventoryProfileIdentity_=profile;weak->presentLocal(value);weak->refresh_->setEnabled(true);
  if(weak->context_.fetchOnOpen)weak->refreshPublished();
 });
 watcher->setFuture(QtConcurrent::run([context=context_]{return inspectResolvedLocalComponentVersions(context,ComponentInventory::Manifest);}));
}
void ComponentVersionsDialog::presentLocal(const QJsonObject& snapshot){
 localSnapshot_=snapshot;
 if(onLocalSnapshot)onLocalSnapshot(snapshot);
 const auto state=snapshot.value("manifest_state");
 QString summary="Horizon could not validate its local component manifest.";
 if(state=="valid")summary="Installed versions from the local manifest. Files are checked before an update is prepared.";
 else if(state=="absent")summary="This Horizon folder is missing its component manifest.";
 localSummary_->setText(summary);
 updateRows();
 updateRecovery();
 fitContentHeight();
}
void ComponentVersionsDialog::updateRows(){
 const auto chosen=selected();const QSignalBlocker guard(components_);components_->setRowCount(ids.size());
 for(int index=0;index<ids.size();++index){QJsonObject local,available;for(const auto& entry:localSnapshot_.value("components").toArray())if(entry.toObject().value("id")==ids[index])local=entry.toObject();for(const auto& entry:published_.value("components").toArray())if(entry.toObject().value("id")==ids[index])available=entry.toObject();
  const bool known=local.value("state")=="matched_local_manifest"||local.value("state")=="reported_local_manifest";const auto comparison=known&&publishedFresh_?pgn::update::componentVersionComparison(local.value("version").toString(),available.value("version").toString()):std::optional<int>{};
  auto* name=new QTableWidgetItem(names[index]);name->setData(Qt::UserRole,ids[index]);name->setFlags(Qt::ItemIsEnabled|Qt::ItemIsSelectable);const bool update=comparison&&*comparison<0;
  const bool repair=coreRepairOffered_&&ids[index]=="core"&&comparison&&*comparison==0;
  if(update||repair){
   name->setFlags(name->flags()|Qt::ItemIsUserCheckable);
   name->setCheckState((update&&chosen.isEmpty())||chosen.contains(ids[index])?Qt::Checked:Qt::Unchecked);
  }
  components_->setItem(index,0,name);components_->setItem(index,1,new QTableWidgetItem(known?local.value("version").toString():"Unverified"));components_->setItem(index,2,new QTableWidgetItem(available.value("version").toString("—")));
  auto* state=new QTableWidgetItem(!known?"Local version unverified":!publishedFresh_&&!available.isEmpty()?"Last check outdated":!comparison?"Not checked":*comparison<0?"Update available":repair?"Repair required":*comparison==0?"Up to date":"Newer local build");state->setForeground(update||repair?QColor("#e5b96b"):comparison&&*comparison==0?QColor("#70d8bb"):QColor("#a0b7c0"));state->setToolTip(local.value("reason").toString()+"\nLast successful check: "+published_.value("checked_at_utc").toString("not available"));components_->setItem(index,3,state);
 }
 prepare_->setEnabled(!busy_&&!updateRestartRequired()&&!selected().isEmpty());
}
QJsonObject ComponentVersionsDialog::request(const QString& action,const QStringList& selected)const{return pgn::update::componentUpdateRequest(deployment_,localSnapshot_,QFileInfo(context_.manifestPath).absolutePath(),context_.mutableDataRoot,action,selected);}
void ComponentVersionsDialog::withUpdateService(std::function<void()> next){
 if(service_){next();return;}
 serviceWaiters_.push_back(std::move(next));
 if(serviceWatcher_)return; // A verification is already running; it serves this request too.
 // The same preparation as the footer strip's background check: the update
 // deployment is read and its helper hashed on a worker thread.
 const auto previousStatus=status_->text();
 setBusy(true);cancel_->hide();setStatus("Checking the update helper…");
 auto* watcher=new QFutureWatcher<PreparedDeployment>(this);serviceWatcher_=watcher;
 connect(watcher,&QFutureWatcher<PreparedDeployment>::finished,this,[this,watcher,previousStatus]{
  auto prepared=watcher->result();watcher->deleteLater();serviceWatcher_=nullptr;
  auto waiters=std::move(serviceWaiters_);serviceWaiters_.clear();
  if(closing_)return;
  // The wallet profile may have changed meanwhile: compare with the current Core epoch.
  if(prepared.error.isEmpty()&&!context_.genesisHash.isEmpty()&&context_.genesisHash!=prepared.deployment.context.value("genesis_hash").toString())
   prepared.error="These updates are for a different PGN network than the Core installed here.";
  if(!prepared.error.isEmpty()){presentUpdateFailure(prepared.error);return;}
  setBusy(false);setStatus(previousStatus);
  if(!service_)createService(std::move(prepared.deployment));
  const QPointer<ComponentVersionsDialog> alive(this);
  for(auto& next:waiters){if(!alive||closing_)return;next();}
 });
 watcher->setFuture(QtConcurrent::run([root=QFileInfo(context_.manifestPath).absolutePath(),testnet=context_.testnet]{
  PreparedDeployment prepared;
  try{prepared.deployment=pgn::update::componentUpdateDeployment(root,testnet);}
  catch(const std::exception& error){prepared.error=QString::fromUtf8(error.what());}
  return prepared;
 }));
}
void ComponentVersionsDialog::createService(pgn::update::ComponentUpdateDeployment deployment){
  deployment_=std::move(deployment);
  service_=new pgn::update::ComponentUpdateService(deployment_,this);service_->onStatus=[this](const QString& text){setStatus(text);};
  service_->onProgress=[this](const QJsonObject& value){presentProgress(value);};
  // A download kept in the background shows its outcome when it ends.
  service_->onError=[this](const QString& error){
   const bool reopen=downloading_&&isHidden();
   if(!downloading_||!offerCoreRepair(error))presentUpdateFailure(error);
   if(reopen)show();
  };
  service_->onResult=[this](const QJsonObject& value){
   if(value.value("schema")=="PGN_AUTHENTICATED_COMPONENT_VIEW_V1"){presentPublished(value);return;}
   const bool reopen=downloading_&&isHidden();
   if(reopen)QTimer::singleShot(0,this,[this]{show();});
   setBusy(false);if(value.value("schema")=="PGN_UPDATE_INSTALL_PREPARATION_V1"){
   try{preparedRequest_=request("install",selected());preparedRequest_.insert("activation",pgn::update::currentUpdateActivation(context_.applicationRoot,context_.mutableDataRoot));
    // Install exactly this verified download, never a release published later.
    const auto candidate=value.value("candidate").toObject();
    if(candidate.value("cohort").isString()&&candidate.value("inventory_sha256").isString()&&candidate.value("sequence").isDouble())
     preparedRequest_.insert("prepared",QJsonObject{{"cohort",candidate.value("cohort")},{"inventory_sha256",candidate.value("inventory_sha256")},{"sequence",candidate.value("sequence")}});
    prepare_->hide();install_->show();install_->setEnabled(true);setStatus("Download verified. Restart when you are ready; mining will pause during installation. Wallets and results keep their current folders.");}
   catch(const std::exception& error){preparedRequest_={};setStatus(QString::fromUtf8(error.what()));}
  }};
}
bool ComponentVersionsDialog::offerCoreRepair(const QString& error){
 // Only the installer's exact signed-dependency refusal permits a same-version
 // repair. A normal version check neither hashes Core again nor offers it.
 if(error!="Installed Core differs from the signed dependency. Include Core in this update."
    ||!publishedFresh_||recoveryNeeded_||updateRestartRequired()
    ||preparedProfileIdentity_!=componentProfileIdentity(context_))return false;
 const auto row=ids.indexOf("core");
 if(pgn::update::componentVersionComparison(components_->item(row,1)->text(),
                                            components_->item(row,2)->text())!=0)return false;
 coreRepairOffered_=true;
 preparedRequest_={};
 setBusy(false);install_->hide();prepare_->show();
 updateRows();updateRecovery();
 setStatus("The installed Core files differ from the signed files for this version. Select Core, then click Download selected to repair it.");
 status_->setToolTip(error);
 return true;
}
void ComponentVersionsDialog::presentUpdateFailure(const QString& detail){
 coreRepairOffered_=false;publishedFresh_=false;setBusy(false);updateRows();
 const auto message=pgn::update::componentUpdateFailureMessage(detail);const auto checked=published_.value("checked_at_utc").toString();
 const auto summary=message.section(" Details: ",0,0);
 setStatus(summary+(checked.isEmpty()?QString("\nNo successful version check yet."):QString("\nLast successful check: ")+checked));
 status_->setToolTip(message);
 if(onPublishedFailure)onPublishedFailure(message);updateRecovery();
}
void ComponentVersionsDialog::refreshPublished(){if(localBusy_||busy_||installStarted_||updateRestartRequired())return;if(!service_){withUpdateService([this]{refreshPublished();});return;}coreRepairOffered_=false;publishedFresh_=false;preparedRequest_={};install_->hide();prepare_->show();setBusy(true);updateRows();if(!service_->start(request("check",ids)))setBusy(false);}
void ComponentVersionsDialog::presentPublished(const QJsonObject& value,const QString& status){
 if(value.value("schema")!="PGN_AUTHENTICATED_COMPONENT_VIEW_V1"||!value.value("publisher_authenticated").toBool()){presentUpdateFailure("Available component versions could not be authenticated.");return;}
 coreRepairOffered_=false;setBusy(false);published_=value;publishedFresh_=true;if(!published_.contains("checked_at_utc"))published_.insert("checked_at_utc",QDateTime::currentDateTimeUtc().toString(Qt::ISODate));if(onPublishedCatalog)onPublishedCatalog(published_);updateRows();
 QString summary=status;
 if(summary.isEmpty()){
  bool newer=false,unknown=false;
  for(int row=0;row<components_->rowCount();++row){const auto text=components_->item(row,3)->text();newer|=text=="Newer local build";unknown|=text=="Local version unverified"||text=="Not checked"||text=="Last check outdated";}
  summary=!selected().isEmpty()?QString("Updates are available. Select components, download, then choose Restart and install.")
   :newer?QString("No newer update is available for this installation.")
   :unknown?QString("No updates found for verified components. Some local versions could not be verified.")
   :QString("All components are up to date.");
 }
 setStatus(summary);status_->setToolTip({});updateRecovery();
}
void ComponentVersionsDialog::prepareSelected(){
 if(busy_||installStarted_||updateRestartRequired())return;
 if(!recoveryNeeded_&&(localBusy_||!publishedFresh_||selected().isEmpty()))return;
 // The first time, verify the update helper off the UI thread, then check everything again.
 if(!service_){withUpdateService([this]{prepareSelected();});return;}
 if(recoveryNeeded_){
  preparedRequest_=request("recover",{});
  installPrepared();
  return;
 }
 const auto set=selected();
#ifdef Q_OS_WIN
 setBusy(true);startPreparation(set);return;
#endif
 setBusy(true);setStatus("Verifying installed files…");
 auto* inspection=new QFutureWatcher<QJsonObject>(this);preparationInventory_=inspection;
 const QPointer<ComponentVersionsDialog> weak(this);
 connect(inspection,&QFutureWatcher<QJsonObject>::finished,this,[weak,inspection,set]{
  const auto verified=inspection->result();inspection->deleteLater();
  if(!weak||weak->closing_||weak->preparationInventory_!=inspection)return;
  weak->preparationInventory_.clear();
  weak->presentLocal(verified);weak->startPreparation(set);
  if(weak&&!weak->busy_&&weak->isHidden())weak->show();
 });
 inspection->setFuture(QtConcurrent::run([context=context_]{return inspectResolvedLocalComponentVersions(context,ComponentInventory::Files);}));
}
void ComponentVersionsDialog::startPreparation(const QStringList& wanted){
 const auto selectedNow=selected();
 for(const auto& id:wanted)if(!selectedNow.contains(id)){
  presentUpdateFailure("The installed version of a selected component could not be verified. Check again before preparing the update.");
  return;
 }
 if(inventoryProfileIdentity_!=componentProfileIdentity(context_)){invalidatePreparedUpdate();return;}
 preparedProfileIdentity_=inventoryProfileIdentity_;
 setStatus("Preparing the selected update…");
 // FailedToStart can settle this request synchronously inside start().
 // Never overwrite the terminal callback's setBusy(false) on return.
 downloading_=true;
 if(!service_->start(request("prepare_install",wanted)))presentUpdateFailure("The selected download could not start.");
}
void ComponentVersionsDialog::invalidatePreparedUpdate(){
 preparedRequest_={};
 preparedProfileIdentity_.clear();
 install_->hide();
 prepare_->show();
 presentUpdateFailure("The wallet profile changed. Check for updates again.");
}
void ComponentVersionsDialog::followDetachedInstall(pgn::update::DetachedComponentInstall install,bool recovering){
 detachedInstall_=std::move(install);
 installerExitObserved_.invalidate();
 installerStarted_.start();
 setProperty("pgn_update_result_file",detachedInstall_.resultPath);
 installStarted_=true;
 setBusy(true);
 setStatus(recovering?"Completing the interrupted update, then restarting Horizon…"
           :preparedRequest_.value("action")=="rollback"?"Restoring the previous version, then restarting Horizon…"
           :"Verifying the installation, then restarting Horizon…");
 resultPoll_->start();
}
void ComponentVersionsDialog::installPrepared(){
 if(busy_||preparedRequest_.isEmpty()||installStarted_||updateRestartRequired())return;
 if(preparedRequest_.value("action")=="install"&&preparedProfileIdentity_!=componentProfileIdentity(context_)){
  invalidatePreparedUpdate();
  return;
 }
 try{
  followDetachedInstall(pgn::update::startDetachedComponentInstall(deployment_,preparedRequest_),preparedRequest_.value("action")=="recover");
 }
 catch(const std::exception& error){setStatus(QString::fromUtf8(error.what()));}
}
}
