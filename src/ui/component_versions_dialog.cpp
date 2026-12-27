#include "app/horizon_user_paths.h"
#include "ui/component_versions_dialog.h"
#include "ui/dialog_style.h"
#include "ui/loading_outline.h"
#include "ui/refresh_button.h"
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
#include <QLineEdit>
#include <QLocale>
#include <QPainterPath>
#include <QMessageBox>
#include <QColor>
#include <QPushButton>
#include <QShortcut>
#include <QStyledItemDelegate>
#include <QTextBrowser>
#include <QProgressBar>
#include <QDate>
#include <QRegularExpression>
#include <QTableWidget>
#include <QTimer>
#include <QFontMetrics>
#include <QScrollArea>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>
#include <utility>
namespace pgn::ui {
namespace {
const QStringList ids{"ui","core","gpu","cpu"},names{"Interface","Core","GPU engine (local)","CPU engine (local)"};
QString codeDirectory(const QString& path){const QFileInfo info(path);return info.isDir()?info.canonicalFilePath():QString{};}
QLabel* label(const QString& text={}){auto* value=new QLabel(text);value->setTextFormat(Qt::PlainText);value->setWordWrap(true);return value;}
constexpr int ItemPresentation = Qt::UserRole + 1;
QString megabytes(qint64 bytes)
{
 return bytes < 10000 && bytes > 0 ? QStringLiteral("<0.01 MB")
    : QLocale::c().toString(double(bytes) / 1000000.0, 'f', 2) + QStringLiteral(" MB");
}
// The notes of this version and of the ones before it, inside the application (assets/pgn.qrc), newest first.
const QJsonArray& runningNotes()
{
 static const auto notes=[]{
  QFile file(QStringLiteral(":/frontier/release-notes.json"));
  return file.open(QIODevice::ReadOnly)?QJsonDocument::fromJson(file.readAll()).array():QJsonArray{};
 }();
 return notes;
}
QString notesKey(const QString& version, qint64 sequence)
{
 return version + '/' + QString::number(sequence);
}
bool matchesNotesChain(const QString& genesis,const QJsonValue& candidate)
{
 return genesis.isEmpty()||!candidate.isString()||candidate==genesis;
}
QString componentDownloadSize(const QJsonObject& component)
{
 const auto compressed=component.value("compressed_bytes").toInteger();
 if(compressed>0)return QStringLiteral("%1 ZIP").arg(megabytes(compressed));
 const auto unpacked=component.value("payload_bytes").toInteger();
 return unpacked>0?QStringLiteral("%1 unpacked").arg(megabytes(unpacked)):QString{};
}
class ComponentLineDelegate final : public QStyledItemDelegate
{
public:
 using QStyledItemDelegate::QStyledItemDelegate;

 void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override
 {
  if(index.column()==0){
   QStyledItemDelegate::paint(painter,option,index);
   if(index.data(Qt::CheckStateRole)==Qt::Checked){
    auto item=option;
    initStyleOption(&item,index);
    const auto indicator=item.widget->style()->subElementRect(QStyle::SE_ItemViewItemCheckIndicator,&item,item.widget);
    const auto center=indicator.center();
    QPainterPath check;
    check.moveTo(center.x()-3.5,center.y()+0.1);
    check.lineTo(center.x()-0.7,center.y()+2.8);
    check.lineTo(center.x()+4.3,center.y()-3.2);
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing);
    painter->setPen(QPen(QColor(panelColor::Surface),1.6,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
    painter->drawPath(check);
    painter->restore();
   }
   return;
  }
  if(index.column()>=4){
   QStyledItemDelegate::paint(painter,option,index);
   return;
  }
  auto row=option;
  initStyleOption(&row,index);
  row.text.clear();
  row.features &= ~QStyleOptionViewItem::HasDisplay;
  row.widget->style()->drawControl(QStyle::CE_ItemViewItem,&row,painter,row.widget);
  const bool badge=index.column()==3;
  const auto content=badge?index.data().toString():index.data(ItemPresentation).toString();
  auto area=option.rect.adjusted(8,0,-8,0);
  painter->save();
  painter->setClipRect(option.rect);
  auto font=option.font;
  font.setPixelSize(badge?12:13);
  font.setWeight(badge?QFont::DemiBold:QFont::Normal);
  painter->setFont(font);
  const QFontMetrics metrics(font);
  if(badge){
   const auto color=index.data(Qt::ForegroundRole).value<QBrush>().color();
   auto shade=color;
   shade.setAlpha(32);
   const int width=qMin(area.width(),metrics.horizontalAdvance(content)+20);
   const QRect pill(area.x(),area.center().y()-10,width,21);
   painter->setRenderHint(QPainter::Antialiasing);
   painter->setPen(Qt::NoPen);
   painter->setBrush(shade);
   painter->drawRoundedRect(pill,10,10);
   painter->setPen(color);
   area=pill.adjusted(9,0,-9,0);
  }else{
   painter->setPen(QColor(index.column()==1?panelColor::Text:panelColor::Secondary));
  }
  painter->drawText(area,Qt::AlignVCenter|Qt::AlignLeft,metrics.elidedText(content,Qt::ElideRight,area.width()));
  painter->restore();
 }
};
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
   if(valid){
    snapshot.insert("manifest_state","valid");
    snapshot.insert("published",manifest.value("published"));
    snapshot.insert("network",manifest.value("network"));
    if(pgn::update::versionText(manifest.value("release_version").toString()))
     snapshot.insert("release_version",manifest.value("release_version"));
    const auto fallback=manifest.value("sequence").toInteger();
    const auto sequence=pgn::update::componentUpdateInstalledSequence(context.genesisHash,
        QFileInfo(context.manifestPath).absolutePath()).value_or(fallback);
    if(sequence>0)snapshot.insert("sequence",sequence);
    reason="Component has no declared matching local version.";
   }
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
 setObjectName("pgn-component-versions");
 setWindowTitle("Software updates");
 resize(850,400);
 auto font=QFontDatabase::systemFont(QFontDatabase::GeneralFont);
#ifdef Q_OS_WIN
 font.setFamily("Segoe UI");
#endif
 font.setPixelSize(13);
 setFont(font);
 setStyleSheet(dialogStyle()+QStringLiteral(
   "QTableWidget#pgn-components-table{gridline-color:transparent;outline:0;}"
   "QTableWidget#pgn-components-table::item{border-bottom:1px solid %1;padding:0 6px;}"
   "QTableWidget#pgn-components-table::indicator{width:13px;height:13px;border:1px solid %2;"
   "border-radius:3px;background:%3;}"
   "QTableWidget#pgn-components-table::indicator:checked{background:%4;border-color:%4;}"
   "QProgressBar{border:1px solid %1;border-radius:5px;text-align:center;color:%5;background:%3;}"
   "QProgressBar::chunk{background:%6;border-radius:4px;}"
   ).arg(panelColor::Line,panelColor::Secondary,panelColor::Raised,panelColor::Accent,panelColor::Text,panelColor::Selected));
 auto* body=new QVBoxLayout(this);
 body->setContentsMargins(22,18,22,18);
 body->setSpacing(0);
 overviewPage_=new QWidget(this);
 body->addWidget(overviewPage_);
 auto* box=new QVBoxLayout(overviewPage_);
 box->setContentsMargins(0,0,0,0);
 box->setSpacing(10);

 auto* headline=new QHBoxLayout;
 versionHeading_=label("Horizon");
 versionHeading_->setObjectName("pgn-components-version-heading");
 versionHeading_->setProperty("horizonDialogText","title");
 headline->addWidget(versionHeading_,1);
 whatsNew_=new QPushButton("What's new");
 whatsNew_->setObjectName("pgn-components-whats-new");
 dressDialogButton(whatsNew_);
 whatsNew_->hide();
 headline->addWidget(whatsNew_);
 installedNotes_=new QPushButton("Changelog");
 installedNotes_->setObjectName("pgn-components-installed-notes");
 installedNotes_->setToolTip("What changed in this version of Horizon and in the ones before it");
 dressDialogButton(installedNotes_);
 headline->addWidget(installedNotes_);
 refresh_=new QPushButton("Check for updates");
 refresh_->setObjectName("pgn-components-check");
 dressRefreshButton(refresh_);
 refresh_->setStyleSheet(refresh_->styleSheet()+QStringLiteral(
     "QPushButton:focus{border-color:%1;}QPushButton:disabled{background:%2;color:%3;border-color:%4;}")
     .arg(panelColor::Focus,panelColor::Raised,panelColor::Secondary,panelColor::Line));
 headline->addWidget(refresh_);
 box->addLayout(headline);

 status_=label("Available versions are checked against signed publisher metadata.");
 status_->setObjectName("pgn-components-status");
 status_->setFont(font);
 status_->setStyleSheet(QStringLiteral("QLabel{font-size:13px;font-weight:500;color:%1;}").arg(panelColor::Text));
 status_->setAlignment(Qt::AlignLeft|Qt::AlignTop);
 statusViewport_=new QScrollArea(this);
 statusViewport_->setObjectName("pgn-components-status-viewport");
 statusViewport_->setWidget(status_);
 statusViewport_->setWidgetResizable(true);
 statusViewport_->setFrameShape(QFrame::NoFrame);
 statusViewport_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
 statusViewport_->viewport()->setStyleSheet(QStringLiteral("background:%1;").arg(panelColor::Surface));
 box->addWidget(statusViewport_);

 auto* componentsHeader=new QHBoxLayout;
 auto* componentsLabel=label("Components");
 componentsLabel->setProperty("horizonDialogText","section");
 componentsHeader->addWidget(componentsLabel);
 componentsHeader->addStretch();
 selectAll_=new QPushButton("Select available updates");
 selectAll_->setObjectName("pgn-components-select-all");
 dressDialogButton(selectAll_);
 componentsHeader->addWidget(selectAll_);
 box->addLayout(componentsHeader);

 components_=new QTableWidget(ids.size(),4);
 components_->setObjectName("pgn-components-table");
 components_->setAccessibleName("Update components and versions");
 components_->setHorizontalHeaderLabels({"Component","Installed → available","Download","Status"});
 components_->horizontalHeader()->hide();
 components_->horizontalHeader()->setSectionResizeMode(QHeaderView::Fixed);
 components_->horizontalHeader()->setStretchLastSection(true);
 components_->verticalHeader()->hide();
 components_->verticalHeader()->setDefaultSectionSize(38);
 components_->setColumnWidth(0,200);
 components_->setColumnWidth(1,250);
 components_->setColumnWidth(2,136);
 components_->setShowGrid(false);
 components_->setEditTriggers(QAbstractItemView::NoEditTriggers);
 // Only read, but for the box of an update: that one is still reached with Tab and ticked with Space.
 components_->setSelectionMode(QAbstractItemView::NoSelection);
 components_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
 components_->setItemDelegate(new ComponentLineDelegate(components_));
 box->addWidget(components_);
 components_->ensurePolished();
 const auto fitTable=[this]{
  const auto* bar=components_->horizontalScrollBar();
  const int horizontal=bar->maximum()>0?bar->sizeHint().height():0;
  components_->setFixedHeight(components_->verticalHeader()->length()+2*components_->frameWidth()+horizontal);
 };
 connect(components_->horizontalScrollBar(),&QScrollBar::rangeChanged,this,[fitTable](int,int){fitTable();});
 fitTable();
 localSummary_=label("Checking installed files…");
 localSummary_->setObjectName("pgn-components-local-summary");
 localSummary_->setProperty("horizonDialogText","secondary");
 box->addWidget(localSummary_);
 downloadTotal_=label();
 downloadTotal_->setObjectName("pgn-components-download-total");
 downloadTotal_->setProperty("horizonDialogText","secondary");
 downloadTotal_->hide();
 box->addWidget(downloadTotal_);

 progressSteps_=label();
 progressSteps_->setTextFormat(Qt::RichText);
 progressSteps_->setObjectName("pgn-components-progress-steps");
 progressSteps_->hide();
 box->addWidget(progressSteps_);
 progress_=new QProgressBar;
 progress_->setObjectName("pgn-components-progress");
 progress_->setFixedHeight(22);
 progress_->hide();
 box->addWidget(progress_);

 auto* controls=new QHBoxLayout;
 auto* close=new QPushButton("Close");
 close->setObjectName("pgn-components-close");
 dressDialogButton(close);
 controls->addWidget(close);
 restore_=new QPushButton("Restore previous version");
 restore_->setObjectName("pgn-components-restore");
 dressDialogButton(restore_,DialogButton::Dangerous);
 restore_->hide();
 controls->addWidget(restore_);
 connect(restore_,&QPushButton::clicked,this,[this]{restorePrevious();});
 controls->addStretch();
 cancel_=new QPushButton("Cancel download");
 cancel_->setObjectName("pgn-components-cancel");
 dressDialogButton(cancel_);
 cancel_->hide();
 controls->addWidget(cancel_);
 prepare_=new QPushButton("Download selected");
 prepare_->setObjectName("pgn-components-prepare");
 dressDialogButton(prepare_,DialogButton::Primary);
 prepare_->setEnabled(false);
 controls->addWidget(prepare_);
 install_=new QPushButton("Restart and install");
 install_->setObjectName("pgn-components-install");
 dressDialogButton(install_,DialogButton::Primary);
 install_->hide();
 controls->addWidget(install_);
 box->addLayout(controls);
 buildNotesPage(body);
 updateStatusExtent();
 connect(close,&QPushButton::clicked,this,&QDialog::close);
 new LoadingOutline(refresh_,[this]{
  if(localBusy_)return QStringLiteral("Checking installed files…");
  if(serviceWatcher_||(service_&&service_->busy()&&!downloading_&&!installStarted_))
   return QStringLiteral("Checking signed versions…");
  return QString{};
 });
 connect(refresh_,&QPushButton::clicked,this,[this]{refreshLocal();});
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
 updateRows();
 QTimer::singleShot(0,this,[this]{refreshLocal();});
}
ComponentVersionsDialog::~ComponentVersionsDialog()
{
 closing_=true;
 if(service_){service_->onResult={};service_->onError={};service_->onStatus={};service_->onProgress={};if(service_->busy())service_->cancel();}
 if(notesService_){notesService_->onResult={};notesService_->onError={};if(notesService_->busy())notesService_->cancel();}
}
void ComponentVersionsDialog::buildNotesPage(QVBoxLayout* body)
{
 notesPage_=new QWidget(this);
 notesPage_->setObjectName("pgn-components-notes-page");
 auto* page=new QVBoxLayout(notesPage_);
 page->setContentsMargins(0,0,0,0);
 page->setSpacing(10);
 auto* header=new QHBoxLayout;
 notesBack_=new QPushButton("Back");
 notesBack_->setObjectName("pgn-components-notes-back");
 dressDialogButton(notesBack_);
 header->addWidget(notesBack_);
 notesHeading_=label();
 notesHeading_->setProperty("horizonDialogText","title");
 header->addWidget(notesHeading_,1);
 page->addLayout(header);

 notesSearch_=new QLineEdit;
 notesSearch_->setObjectName("pgn-components-notes-search");
 notesSearch_->setAccessibleName("Search release notes");
 notesSearch_->setPlaceholderText("Search release notes (Ctrl+F)");
 notesSearch_->setClearButtonEnabled(true);
 page->addWidget(notesSearch_);

 auto* notice=new QHBoxLayout;
 notesState_=label();
 notesState_->setObjectName("pgn-components-notes-status");
 notesState_->setProperty("horizonDialogText","secondary");
 notice->addWidget(notesState_);
 notice->addStretch();
 notesRetry_=new QPushButton("Retry notes");
 notesRetry_->setObjectName("pgn-components-notes-retry");
 dressDialogButton(notesRetry_);
 notice->addWidget(notesRetry_);
 page->addLayout(notice);
 new LoadingOutline(notesRetry_,[this]{
  return notesDeploymentWatcher_||!notesInFlight_.isEmpty()?QStringLiteral("Reading…"):QString{};
 });

 notesText_=new QTextBrowser;
 notesText_->setObjectName("pgn-components-notes-text");
 notesText_->setAccessibleName("Signed release notes");
 notesText_->setOpenLinks(false);
 notesText_->setOpenExternalLinks(false);
 notesText_->setFocusPolicy(Qt::StrongFocus);
 notesText_->setTextInteractionFlags(Qt::TextSelectableByMouse|Qt::TextSelectableByKeyboard);
 notesText_->document()->setDocumentMargin(12);
 page->addWidget(notesText_,1);
 body->addWidget(notesPage_);
 notesPage_->hide();
 connect(whatsNew_,&QPushButton::clicked,this,[this]{openNotes(false);});
 connect(installedNotes_,&QPushButton::clicked,this,[this]{openNotes(true);});
 connect(notesBack_,&QPushButton::clicked,this,&ComponentVersionsDialog::closeNotes);
 connect(notesRetry_,&QPushButton::clicked,this,&ComponentVersionsDialog::fetchNotes);
 connect(notesSearch_,&QLineEdit::textChanged,this,[this]{renderNotes();});
 auto* find=new QShortcut(QKeySequence::Find,notesPage_);
 find->setContext(Qt::WidgetWithChildrenShortcut);
 connect(find,&QShortcut::activated,this,[this]{notesSearch_->setFocus();notesSearch_->selectAll();});
}
void ComponentVersionsDialog::updateNotesControls()
{
 const auto installed=localSnapshot_.value("release_version").toString();
 const auto available=published_.value("release_version").toString();
 const bool ownCatalogue=matchesNotesChain(context_.genesisHash,published_.value("genesis"));
 bool hasUpdate=false;
 for(int row=0;row<components_->rowCount();++row){
  const auto* state=components_->item(row,3);
  if(state&&state->text()=="Update available")hasUpdate=true;
 }
 const auto releaseComparison=pgn::update::componentVersionComparison(installed,available);
 const bool hasOffer=publishedFresh_&&ownCatalogue&&(hasUpdate||(releaseComparison&&*releaseComparison<0));
 versionHeading_->setText(hasOffer&&!available.isEmpty()?
    QStringLiteral("Horizon %1 → %2").arg(installed.isEmpty()?QStringLiteral("—"):installed,available)
    : installed.isEmpty()?QStringLiteral("Horizon"):QStringLiteral("Horizon %1").arg(installed));
 whatsNew_->setText(available.isEmpty()?QStringLiteral("What's new"):QStringLiteral("What's new in %1").arg(available));
 whatsNew_->setVisible(hasOffer);
 const auto bytes=published_.value("bundle_download_bytes").toInteger();
 downloadTotal_->setText(bytes>0?QStringLiteral("Shared package up to %1. Cached files can reduce transfer.").arg(megabytes(bytes)):QString{});
 downloadTotal_->setVisible(hasOffer&&bytes>0);
}
void ComponentVersionsDialog::openNotes(bool installed)
{
 const auto& source=published_;
 notesInstalled_=installed;
 notesOffer_=installed?QJsonObject{}:source;
 if(!installed){
  const auto selection=selected();
  QJsonArray components;
  for(const auto& item:source.value("components").toArray())
   if(selection.contains(item.toObject().value("id").toString()))components.append(item);
  notesOffer_.insert("components",components);
 }
 // The version that runs carries its own notes: they are read with no network and whatever the update server says.
 const auto running=runningNotes().at(0).toObject().value("version").toString();
 notesRelease_=installed?running:source.value("release_version").toString();
 notesSequence_=installed?0:source.value("sequence").toInteger();
 // What is coming: every version after the one installed. What is here: this version and the ones before it.
 notesFrom_=installed?QString{}:localSnapshot_.value("release_version").toString(running);
 // The components still to install of a release already here: its own notes, from the version before it.
 if(!installed&&notesFrom_==notesRelease_)notesFrom_=previousVersion_.value_or(QString{});
 notesError_.clear();
 notesHeading_->setText(installed?QStringLiteral("Changelog · Horizon %1").arg(notesRelease_)
     : notesRelease_.isEmpty()?QStringLiteral("What's new"):QStringLiteral("What's new · Horizon %1").arg(notesRelease_));
 overviewHeight_=height();
 overviewPage_->hide();
 notesPage_->show();
 resize(width(),qMax(overviewHeight_,560));
 notesSearch_->clear();
 notesSearch_->setFocus();
 fetchNotes();
}
void ComponentVersionsDialog::closeNotes()
{
 notesPage_->hide();
 overviewPage_->show();
 resize(width(),overviewHeight_);
 fitContentHeight();
 auto* previous=notesInstalled_?installedNotes_:whatsNew_;
 (previous->isVisible()?previous:refresh_)->setFocus();
}
void ComponentVersionsDialog::presentNotesFailure()
{
 notesInFlight_.clear();
 notesError_="These release notes cannot be read yet. Changelog shows them once the version is installed.";
 renderNotes();
}
void ComponentVersionsDialog::prefetchOfferedNotes()
{
 if(!service_||!notesPage_->isHidden()||whatsNew_->isHidden()||notesDeploymentWatcher_||!notesInFlight_.isEmpty())return;
 const auto release=published_.value("release_version").toString();
 const auto sequence=published_.value("sequence").toInteger();
 if(!release.isEmpty()&&sequence>0&&!notesByRelease_.contains(notesKey(release,sequence)))startNotesRequest(release,sequence);
}
void ComponentVersionsDialog::fetchNotes()
{
 notesError_.clear();
 if(notesInstalled_){renderNotes();return;}
 const auto key=notesKey(notesRelease_,notesSequence_);
 if(notesByRelease_.contains(key)){renderNotes();return;}
 if(notesRelease_.isEmpty()||notesSequence_<=0){presentNotesFailure();return;}
 if(notesDeploymentWatcher_||!notesInFlight_.isEmpty()){renderNotes();return;}
 if(!notesService_&&(!service_||!matchesNotesChain(context_.genesisHash,deployment_.context.value("genesis_hash")))){
  auto* watcher=new QFutureWatcher<PreparedDeployment>(this);
  notesDeploymentWatcher_=watcher;
  connect(watcher,&QFutureWatcher<PreparedDeployment>::finished,this,[this,watcher]{
   const auto result=watcher->result();
   watcher->deleteLater();
   notesDeploymentWatcher_=nullptr;
   if(closing_||notesPage_->isHidden())return;
   if(!result.error.isEmpty()||(!context_.genesisHash.isEmpty()
       &&context_.genesisHash!=result.deployment.context.value("genesis_hash").toString())){
    presentNotesFailure();return;
   }
   notesDeployment_=result.deployment;
   notesService_=new pgn::update::ComponentUpdateService(notesDeployment_,this);
   fetchNotes();
  });
  watcher->setFuture(QtConcurrent::run([root=QFileInfo(context_.manifestPath).absolutePath(),testnet=context_.testnet]{
   PreparedDeployment result;
   try{result.deployment=pgn::update::componentUpdateDeployment(root,testnet);}
   catch(const std::exception& error){result.error=QString::fromUtf8(error.what());}
   return result;
  }));
  renderNotes();
  return;
 }
 startNotesRequest(notesRelease_,notesSequence_);
 renderNotes();
}
void ComponentVersionsDialog::startNotesRequest(const QString& release,qint64 sequence)
{
 if(!notesService_){
  if(!matchesNotesChain(context_.genesisHash,deployment_.context.value("genesis_hash")))return;
  notesDeployment_=deployment_;
  notesService_=new pgn::update::ComponentUpdateService(notesDeployment_,this);
 }
 notesService_->onResult=[this](const QJsonObject& value){
  const auto expected=std::exchange(notesInFlight_,QString{});
  const auto received=notesKey(value.value("release_version").toString(),value.value("sequence").toInteger());
  if(received==expected)presentReleaseNotes(value);
  if(notesPage_->isHidden())return;
  const auto displayed=notesKey(notesRelease_,notesSequence_);
  if(expected!=displayed)QTimer::singleShot(0,this,[this]{if(!notesPage_->isHidden())fetchNotes();});
  else if(!notesByRelease_.contains(displayed))presentNotesFailure();
 };
 notesService_->onError=[this](const QString&){
  const auto expected=std::exchange(notesInFlight_,QString{});
  if(notesPage_->isHidden())return;
  if(expected==notesKey(notesRelease_,notesSequence_))presentNotesFailure();
  else QTimer::singleShot(0,this,[this]{if(!notesPage_->isHidden())fetchNotes();});
 };
 try{
  auto inquiry=pgn::update::componentUpdateRequest(notesDeployment_,localSnapshot_,
      QFileInfo(context_.manifestPath).absolutePath(),context_.mutableDataRoot,"release_notes",ids);
  inquiry.insert("release_version",release);
  inquiry.insert("release_sequence",sequence);
  const auto key=notesKey(release,sequence);
  notesInFlight_=key;
  if(!notesService_->start(inquiry)&&notesInFlight_==key){
   notesInFlight_.clear();
   if(!notesPage_->isHidden())presentNotesFailure();
  }
 }catch(const std::exception&){if(!notesPage_->isHidden())presentNotesFailure();}
}
void ComponentVersionsDialog::presentReleaseNotes(const QJsonObject& value)
{
 if(value.value("schema")!="PGN_RELEASE_NOTES_VIEW_V1"
    ||value.value("publisher_authenticated")!=QJsonValue(true)
    ||!value.value("release_notes").isArray())return;
 const auto version=value.value("release_version").toString();
 const auto sequence=value.value("sequence").toInteger();
 if(!pgn::update::versionText(version)||sequence<=0)return;
 notesByRelease_.insert(notesKey(version,sequence),value.value("release_notes").toArray());
 if(!notesPage_->isHidden()&&version==notesRelease_&&sequence==notesSequence_)renderNotes();
}
void ComponentVersionsDialog::renderNotes()
{
 if(notesPage_->isHidden())return;
 const auto known=notesByRelease_.constFind(notesKey(notesRelease_,notesSequence_));
 const bool loaded=notesInstalled_||known!=notesByRelease_.constEnd();
 const auto source=notesInstalled_?runningNotes():loaded?*known:QJsonArray{};
 const bool loading=!loaded&&(notesDeploymentWatcher_||!notesInFlight_.isEmpty());
 const auto query=notesSearch_->text().trimmed();
 notesRetry_->setVisible(!loaded);
 notesRetry_->setEnabled(!loading);
 notesState_->setText(loading?QStringLiteral("Reading signed release notes…")
                            :!loaded?notesError_:QString{});
 notesState_->setVisible(!notesState_->text().isEmpty());
 if(!loaded){
  notesText_->clear();
  return;
 }

 QString html;
 const bool pending=!notesInstalled_;
 if(pending&&query.isEmpty()){
  html=QStringLiteral("<p><b>Before installing</b><br>Downloading leaves mining running. "
       "Restarting to install pauses local mining and stops Horizon's managed Core while it switches versions.</p>");
  QStringList sizes;
  for(const auto& item:notesOffer_.value("components").toArray()){
   const auto component=item.toObject();
   const auto index=ids.indexOf(component.value("id").toString());
   if(index<0)continue;
   const auto size=componentDownloadSize(component);
   if(!size.isEmpty())sizes<<QStringLiteral("%1 · %2").arg(names[index].toHtmlEscaped(),size.toHtmlEscaped());
  }
  const auto bundle=notesOffer_.value("bundle_download_bytes").toInteger();
  if(bundle>0&&!notesOffer_.value("components").toArray().isEmpty())
   sizes<<QStringLiteral("Shared package up to %1").arg(megabytes(bundle).toHtmlEscaped());
  if(!sizes.isEmpty())html+=QStringLiteral("<p><b>Download sizes</b><br>%1</p>").arg(sizes.join("<br>"));
 }
 int releases=0;
 for(const auto& entry:source){
  const auto note=entry.toObject();
  const auto version=note.value("version").toString();
  const auto ceiling=pgn::update::componentVersionComparison(version,notesRelease_);
  const auto floor=pgn::update::componentVersionComparison(version,notesFrom_);
  if(!ceiling||*ceiling>0||(floor&&*floor<=0))continue;
  const auto title=note.value("title").toString();
  const QRegularExpression versionInTitle(QStringLiteral("(?<![\\d.])%1(?![\\d.])").arg(QRegularExpression::escape(version)));
  const auto headingText=versionInTitle.match(title).hasMatch()?title:QStringLiteral("%1 · %2").arg(version,title);
  const auto date=QDate::fromString(note.value("date").toString(),Qt::ISODate);
  const auto publishedDate=QLocale::c().toString(date,"d MMMM yyyy");
  QString searchable=version+' '+title+' '+note.value("date").toString()+' '+publishedDate;
  QString section=QStringLiteral("<h2 style='color:%1'>%2</h2><p style='color:%3'>%4</p>")
   .arg(panelColor::Accent,headingText.toHtmlEscaped(),panelColor::Secondary,publishedDate.toHtmlEscaped());
  const auto addText=[&](const QString& text){
   searchable+=' '+text;
   return text.toHtmlEscaped();
  };
  for(const auto& heading:QStringList{"Added","Improved","Fixed"}){
   searchable+=' '+heading;
   section+=QStringLiteral("<h3>%1</h3>").arg(heading);
   const auto bullets=note.value(heading.toLower()).toArray();
   if(bullets.isEmpty()){
    section+=QStringLiteral("<p style='color:%1'>No changes listed.</p>").arg(panelColor::Secondary);
    continue;
   }
   section+=QStringLiteral("<ul>");
   for(const auto& item:bullets)section+=QStringLiteral("<li>%1</li>").arg(addText(item.toString()));
   section+=QStringLiteral("</ul>");
  }
  const auto impact=note.value("impact").toObject();
  section+=QStringLiteral("<p><b>Miners:</b> %1<br><b>Node operators:</b> %2<br><b>Light Miners:</b> %3</p>")
   .arg(addText(impact.value("miner").toString()),addText(impact.value("node").toString()),addText(impact.value("light_miner").toString()));
  searchable+=QStringLiteral(" Miners Node operators Light Miners");
  if(query.isEmpty()||searchable.contains(query,Qt::CaseInsensitive)){
   html+=section;
   ++releases;
  }
 }
 if(!releases)html+=query.isEmpty()?QStringLiteral("<p>No release notes for this version.</p>")
    : QStringLiteral("<p>No release notes match “%1”.</p>").arg(query.toHtmlEscaped());
 notesText_->setHtml(QStringLiteral("<body style='color:%1'>%2</body>").arg(panelColor::Text,html));
 if(!query.isEmpty()){
  QList<QTextEdit::ExtraSelection> matches;
  auto cursor=notesText_->document()->find(query);
  while(!cursor.isNull()){
   QTextEdit::ExtraSelection match;
   match.cursor=cursor;
   match.format.setBackground(QColor(panelColor::Selected));
   match.format.setForeground(QColor(panelColor::Text));
   matches.append(match);
   cursor=notesText_->document()->find(query,cursor);
  }
  notesText_->setExtraSelections(matches);
 }
}
void ComponentVersionsDialog::resizeEvent(QResizeEvent* event){
 QDialog::resizeEvent(event);
 if(components_&&event->oldSize().width()!=event->size().width()){
  arrangeColumns();
  updateStatusExtent();
 }
}
void ComponentVersionsDialog::arrangeColumns(){
 // While files come in, the fifth column shows how far they are: the versions give it their room, never a digit.
 const bool compact=width()<740,receiving=components_->columnCount()==5;
 auto font=components_->font();
 font.setPixelSize(13);
 const QFontMetrics metrics(font);
 const auto longest=[&](int column){
  int text=0;
  for(int row=0;row<components_->rowCount();++row)
   if(const auto* item=components_->item(row,column))text=qMax(text,metrics.horizontalAdvance(item->data(ItemPresentation).toString()));
  return text+20;
 };
 components_->setColumnWidth(0,compact?166:200);
 components_->setColumnWidth(1,compact||receiving?longest(1):250);
 components_->setColumnWidth(2,qMax(compact?104:136,longest(2)));
 if(!receiving)return;
 components_->setColumnHidden(2,compact);
 components_->setColumnWidth(3,180);
}
void ComponentVersionsDialog::setStatus(const QString& message){
 status_->setText(message);
 updateStatusExtent();
}
void ComponentVersionsDialog::fitContentHeight(){
 if(!isVisible()||!notesPage_->isHidden())return;
 auto* body=layout();
 overviewPage_->layout()->invalidate();
 body->invalidate();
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
  dressDialogButton(stay,DialogButton::Primary);
  dressDialogButton(stop,DialogButton::Dangerous);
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
 // The cross closes the window; Escape and Back return from the notes to the list (reject).
 if(!notesPage_->isHidden())closeNotes();
 QDialog::closeEvent(event);
}
void ComponentVersionsDialog::reject(){
 if(!notesPage_->isHidden()){closeNotes();return;}
 if(resultPoll_->isActive()||keepDownloadInBackground()){
  hide();
  return;
 }
 QDialog::reject();
}
bool ComponentVersionsDialog::selectable()const{
 for(int row=0;row<components_->rowCount();++row)if(const auto* item=components_->item(row,0);item&&(item->flags()&Qt::ItemIsUserCheckable))return true;
 return false;
}
QStringList ComponentVersionsDialog::selected()const{
 QStringList result;for(int row=0;row<components_->rowCount();++row){const auto* item=components_->item(row,0);if(item&&(item->flags()&Qt::ItemIsUserCheckable)&&item->checkState()==Qt::Checked)result.append(item->data(Qt::UserRole).toString());}return result;
}
QString ComponentVersionsDialog::statusText()const{return status_->text();}
void ComponentVersionsDialog::installAll(){
 installStep_=InstallStep::Asked;
 // A command comes sooner than a click: the installed files are read first.
 if(!recoveryNeeded_&&inventoryProfileIdentity_!=componentProfileIdentity(context_))refreshLocal();
 followInstallAll();
}
// Each step is taken once: a step that ends without its result ends the request, and the status says why.
void ComponentVersionsDialog::followInstallAll(){
 if(installStep_==InstallStep::None||busy_||localBusy_||installStarted_)return;
 const auto take=[this,alive=QPointer(this)](InstallStep step,void(ComponentVersionsDialog::*act)()){
  installStep_=step;(this->*act)();
  if(alive&&!busy_&&!installStarted_)installStep_=InstallStep::None;
 };
 if(updateRestartRequired())installStep_=InstallStep::None;
 else if(!preparedRequest_.isEmpty()){installStep_=InstallStep::None;installPrepared();}
 else if(installStep_==InstallStep::Preparing)installStep_=InstallStep::None;
 else if(recoveryNeeded_||(publishedFresh_&&!selected().isEmpty()))take(InstallStep::Preparing,&ComponentVersionsDialog::prepareSelected);
 else if(publishedFresh_||installStep_==InstallStep::Checking)installStep_=InstallStep::None;
 else take(InstallStep::Checking,&ComponentVersionsDialog::refreshPublished);
}
void ComponentVersionsDialog::setBusy(bool busy){
 busy_=busy;
 if(!busy&&installStep_!=InstallStep::None)QTimer::singleShot(0,this,[this]{followInstallAll();}); // once the caller has finished its step
 if(!busy)downloading_=false;
 components_->setColumnCount(4);
 components_->setColumnHidden(2,false);
 setProperty("pgn_update_progress",QVariant{});
 progress_->setToolTip({});
 progress_->setFormat(busy?QStringLiteral("Starting…"):QString{});
 progress_->setRange(0,busy?0:1);
 progress_->reset();
 progress_->setVisible(busy);
 updateProgressSteps();
 const bool actionsEnabled=!busy&&!updateRestartRequired();
 refresh_->setEnabled(actionsEnabled);components_->setEnabled(actionsEnabled);selectAll_->setEnabled(actionsEnabled&&selectable());
 prepare_->setEnabled(actionsEnabled&&(recoveryNeeded_||!selected().isEmpty()));install_->setEnabled(actionsEnabled&&!preparedRequest_.isEmpty());
 restore_->setEnabled(actionsEnabled&&!localBusy_);
 cancel_->setVisible(busy&&!installStarted_);
 fitContentHeight();
}
void ComponentVersionsDialog::updateProgressSteps(const QString& phase)
{
 const auto stages=QStringList{"Download","Verify","Install","Restart"};
 const int current=phase=="download"?0:phase=="verify"?1:phase=="prepare"||phase=="drain"?2:
                   phase=="startup"||phase=="committed"?3:-1;
 progressSteps_->setVisible(current>=0);
 if(current<0)return;
 QStringList timeline;
 for(int i=0;i<stages.size();++i){
  const auto color=i==current?panelColor::Focus:i<current?panelColor::Accent:panelColor::Secondary;
  timeline<<QStringLiteral("<span style='color:%1'>%2 %3</span>")
     .arg(color,i<current||phase=="committed"?QStringLiteral("✓"):i==current?QStringLiteral("●"):QStringLiteral("○"),stages[i]);
 }
 progressSteps_->setText(timeline.join(QStringLiteral(" &nbsp;·&nbsp; ")));
}
void ComponentVersionsDialog::presentProgress(const QJsonObject& value){
 if(!pgn::update::validComponentUpdateProgress(value))return;
 const auto stage=value.value("stage").toString(),component=value.value("component").toString();
 const QMap<QString,QString> labels{{"metadata","Checking signed versions"},{"download","Downloading shared package"},{"verify","Verifying components"},{"prepare","Preparing installation"},{"drain","Saving mining checkpoints and stopping Core"},{"startup","Restarting and checking Horizon"},{"committed","Installation completed"}};
 const auto done=value.value("completed").toInteger(),total=value.value("total").toInteger();
 updateProgressSteps(stage);
 const auto set=[&](QProgressBar* bar){bar->show();if(total>0){
  // A bar counts up to 2,147,483,647: a larger package keeps its true share, and its exact bytes in the text.
  const qint64 scale=1+(total-1)/2147483647;bar->setRange(0,int(total/scale));bar->setValue(done==total?int(total/scale):int(done/scale));const bool bytes=stage=="download"||stage=="verify";const auto divisor=total<100000?1000.0:1000000.0;
  const auto amount=bytes?QString("%1 / %2 %3").arg(double(done)/divisor,0,'f',1).arg(double(total)/divisor,0,'f',1).arg(total<100000?"kB":"MB")
   :QString("%1 / %2%3").arg(done).arg(total).arg(stage=="prepare"?" files":"");
  bar->setFormat(bar==progress_?labels.value(stage)+" · %p% · "+amount:amount);bar->setToolTip(labels.value(stage)+" · "+amount);}else{bar->setRange(0,0);bar->setFormat(labels.value(stage));}};
 if(component.isEmpty()){set(progress_);setStatus(labels.value(stage));}
 else{const int row=ids.indexOf(component);if(row>=0){components_->setColumnCount(5);arrangeColumns();components_->setHorizontalHeaderItem(4,new QTableWidgetItem("Progress"));auto* cell=components_->cellWidget(row,4);auto* bar=cell?cell->findChild<QProgressBar*>():nullptr;if(!bar){auto* frame=new QWidget;
   auto* inside=new QHBoxLayout(frame);inside->setContentsMargins(8,5,8,5);
   bar=new QProgressBar(frame);bar->setObjectName("pgn-component-row-progress");bar->setMinimumWidth(95);
   bar->setAlignment(Qt::AlignCenter);
   inside->addWidget(bar);components_->setCellWidget(row,4,frame);}set(bar);}}
 setProperty("pgn_update_progress",value);
 fitContentHeight();
}
void ComponentVersionsDialog::updateRecovery(){
 const auto genesis=context_.genesisHash.isEmpty()?deployment_.context.value("genesis_hash").toString():context_.genesisHash;
 recoveryNeeded_=!updateRestartRequired()&&!genesis.isEmpty()&&pgn::update::componentUpdateNeedsRecovery(genesis);
 prepare_->setText(recoveryNeeded_?QStringLiteral("Retry update"):QStringLiteral("Download selected"));
 prepare_->setEnabled(!busy_&&!installStarted_&&!updateRestartRequired()&&
                      (recoveryNeeded_||(!localBusy_&&!selected().isEmpty())));
 if(recoveryNeeded_){
  prepare_->show();install_->hide();
  setStatus("The last update was interrupted. Retry to finish it, then check for updates again.");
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
  dressDialogButton(restore,DialogButton::Dangerous);
  dressDialogButton(box.addButton(QMessageBox::Cancel));
  box.setDefaultButton(QMessageBox::Cancel);box.exec();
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
 const auto previousGenesis=context_.genesisHash;
 context_=refreshComponentVersionsContext(context_);
 if(previousGenesis!=context_.genesisHash){
  if(!notesPage_->isHidden())closeNotes();
  if(notesDeploymentWatcher_){
   notesDeploymentWatcher_->disconnect(this);
   notesDeploymentWatcher_->deleteLater();
   notesDeploymentWatcher_.clear();
  }
  if(auto* retired=std::exchange(notesService_,nullptr)){
   retired->onResult={};retired->onError={};
   if(retired->busy())retired->cancel();
   retired->deleteLater();
  }
  notesByRelease_.clear();notesInFlight_.clear();
 }
 const auto profile=context_.profileIdentity;
 if(preparedRequest_.value("action")=="install"&&preparedProfileIdentity_!=profile)invalidatePreparedUpdate();
 localBusy_=true;refresh_->setEnabled(false);localSummary_->setText("Checking installed files…");
 auto* watcher=new QFutureWatcher<QJsonObject>(this);const QPointer<ComponentVersionsDialog> weak(this);
 connect(watcher,&QFutureWatcher<QJsonObject>::finished,this,[weak,watcher,profile]{
  if(!weak||weak->closing_)return;
  weak->localBusy_=false;
  const auto value=watcher->result();watcher->deleteLater();
  if(componentProfileIdentity(weak->context_)!=profile){weak->installStep_=InstallStep::None;weak->invalidatePreparedUpdate();return;}
  weak->inventoryProfileIdentity_=profile;weak->presentLocal(value);weak->refresh_->setEnabled(true);
  if(weak->context_.fetchOnOpen)weak->refreshPublished();
  weak->followInstallAll();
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
  auto* name=new QTableWidgetItem(names[index]);name->setData(Qt::UserRole,ids[index]);name->setFlags(Qt::ItemIsEnabled);const bool update=comparison&&*comparison<0;
  const bool repair=coreRepairOffered_&&ids[index]=="core"&&comparison&&*comparison==0;
  if(update||repair){
   name->setFlags(name->flags()|Qt::ItemIsUserCheckable);
   name->setCheckState((update&&chosen.isEmpty())||chosen.contains(ids[index])?Qt::Checked:Qt::Unchecked);
  }
  const auto installedVersion=known?local.value("version").toString():QStringLiteral("Unverified");
  const auto offeredVersion=available.value("version").toString("—");
  auto* installedItem=new QTableWidgetItem(installedVersion);
  const auto versionRoute=installedVersion==offeredVersion||offeredVersion=="—"?installedVersion:
     QStringLiteral("%1 → %2").arg(installedVersion,offeredVersion);
  installedItem->setData(ItemPresentation,versionRoute);
  installedItem->setData(Qt::AccessibleTextRole,versionRoute);
  installedItem->setToolTip(versionRoute);
  auto* offeredItem=new QTableWidgetItem(offeredVersion);
  const auto size=update||repair?componentDownloadSize(available):QString{};
  offeredItem->setData(ItemPresentation,size.isEmpty()?QStringLiteral("—"):size);
  offeredItem->setData(Qt::AccessibleTextRole,size);
  offeredItem->setToolTip(size.isEmpty()?QString{}:
     QStringLiteral("%1. The transfer can also include archive headers or use cached files.").arg(size));
  components_->setItem(index,0,name);
  components_->setItem(index,1,installedItem);
  components_->setItem(index,2,offeredItem);
  auto* state=new QTableWidgetItem(!known?"Unverified":!publishedFresh_&&!available.isEmpty()?"Last check outdated":!comparison?"Not checked":*comparison<0?"Update available":repair?"Repair required":*comparison==0?"Up to date":"Newer local build");
  state->setForeground(repair?QColor(panelColor::Danger):update?QColor(panelColor::Focus):
     comparison&&*comparison==0?QColor(panelColor::Accent):QColor(panelColor::Secondary));
  state->setToolTip(local.value("reason").toString()+"\nLast successful check: "+published_.value("checked_at_utc").toString("not available"));
  components_->setItem(index,3,state);
 }
 arrangeColumns();
 components_->setFocusPolicy(selectable()?Qt::TabFocus:Qt::NoFocus);
 selectAll_->setEnabled(!busy_&&!updateRestartRequired()&&selectable());
 prepare_->setEnabled(!busy_&&!updateRestartRequired()&&!selected().isEmpty());
 updateNotesControls();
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
 installStep_=InstallStep::None;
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
  for(int row=0;row<components_->rowCount();++row){const auto text=components_->item(row,3)->text();newer|=text=="Newer local build";unknown|=text=="Unverified"||text=="Not checked"||text=="Last check outdated";}
  summary=!selected().isEmpty()?QString("Updates are available. Select components, download, then choose Restart and install.")
   :newer?QString("No newer update is available for this installation.")
   :unknown?QString("No updates found for verified components. Some local versions could not be verified.")
   :QString("All components are up to date.");
 }
 setStatus(summary);status_->setToolTip({});updateRecovery();prefetchOfferedNotes();
}
void ComponentVersionsDialog::prepareSelected(){
 if(busy_||installStarted_||updateRestartRequired())return;
 if(!recoveryNeeded_&&(localBusy_||!publishedFresh_||selected().isEmpty()))return;
 // The first time, verify the update helper off the UI thread, then check everything again.
 if(!service_){withUpdateService([this]{prepareSelected();});return;}
 if(recoveryNeeded_){
  try{preparedRequest_=request("recover",{});preparedRequest_.insert("activation",pgn::update::currentUpdateActivation(context_.applicationRoot,context_.mutableDataRoot));}
  catch(const std::exception& error){setStatus(QString::fromUtf8(error.what()));return;}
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
 prefetchOfferedNotes();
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
 setStatus(recovering?"Finishing the interrupted update. Horizon may restart…"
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
