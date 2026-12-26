#include "ui/component_versions_dialog.h"
#include <QApplication>
#include <QMainWindow>
#include <QMouseEvent>
#include <QElapsedTimer>
#include <QCryptographicHash>
#include <QPushButton>
#include <QTableWidget>
#include <QLabel>
#include <QScrollArea>
#include <QScrollBar>
#include <QProgressBar>
#include <QTimer>
#include <QTemporaryDir>
#include <QJsonArray>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QStandardPaths>
#include <QUuid>
#include <QSysInfo>
#include "update/code_file_digest.h"
#include "update/update_paths.h"
#include "wallet/installed_core_binding.h"
#include <chrono>
#include <iostream>
#include <iterator>
#include <source_location>
#include <stdexcept>
#include <string>
#include <thread>
namespace pgn::ui {
struct ComponentVersionsDialogTest {
 static void follow(ComponentVersionsDialog& dialog,update::DetachedComponentInstall install,update::ComponentUpdateDeployment deployment){
  dialog.deployment_=std::move(deployment);
  dialog.followDetachedInstall(std::move(install),false);
 }
 static void shortenInstallerDeadline(ComponentVersionsDialog& dialog,qint64 milliseconds){dialog.installerResultDeadlineMs_=milliseconds;}
 // A preparation that keeps running, as a slow download does.
 static bool download(ComponentVersionsDialog& dialog,const update::ComponentUpdateDeployment& deployment){
  dialog.deployment_=deployment;
  dialog.service_=new update::ComponentUpdateService(deployment,&dialog);
  dialog.setBusy(true);
  dialog.downloading_=dialog.service_->start(QJsonObject{{"action","prepare_install"}});
  return dialog.downloading_;
 }
 static bool downloading(const ComponentVersionsDialog& dialog){return dialog.service_&&dialog.service_->busy();}
};
}
int main(int argc,char** argv){
 // A copy of this program named horizon-updater answers the signed version check.
 if(argc==1&&QFileInfo(QString::fromLocal8Bit(argv[0])).completeBaseName()=="horizon-updater"){
  const std::string request{std::istreambuf_iterator<char>(std::cin),std::istreambuf_iterator<char>()};
  std::cout<<R"({"schema":"PGN_AUTHENTICATED_COMPONENT_VIEW_V1","publisher_authenticated":true,"components":[{"id":"ui","version":"9.9"}]})"<<std::flush;
  return request.find("\"check\"")==std::string::npos?2:0;
 }
 // The slow helper of the background-download check: no output, no result.
 if(qEnvironmentVariableIsSet("PGN_DIALOG_TEST_SLOW_HELPER")){std::this_thread::sleep_for(std::chrono::seconds(20));return 1;}
 // This program also plays the detached installer. It ends without writing a
 // result, at once or, when asked, after staying silent until the test lets it go.
 if(argc==5&&std::string(argv[1])=="--request-file"&&std::string(argv[3])=="--result-file"){
  if(qEnvironmentVariableIsSet("PGN_DIALOG_TEST_QUIET_INSTALLER")){
   const auto release=QFileInfo(QString::fromLocal8Bit(argv[4])).absolutePath()+"/finish";
   QElapsedTimer wait;wait.start();
   while(wait.elapsed()<10000&&!QFileInfo::exists(release))std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  return 9;
 }
 QApplication app(argc,argv);
 int checks=0;const auto check=[&](bool ok,const std::source_location where=std::source_location::current()){
  ++checks;
  if(!ok)throw std::runtime_error("Update dialog check "+std::to_string(checks)+" at line "+std::to_string(where.line()));
 };
 const QString capturePath=argc>1?QString::fromLocal8Bit(argv[1]):QString{};
 const auto capture=[&](QWidget& window,const QString& state){
  if(capturePath.isEmpty())return;
  app.processEvents();
  const auto image=window.grab();
  check(QDir().mkpath(capturePath)&&image.save(QDir(capturePath).filePath(state+".png")));
  std::cout<<state.toStdString()<<" "<<image.width()<<"x"<<image.height()<<'\n';
 };
 QStandardPaths::setTestModeEnabled(true);app.setApplicationName("PGN-Recovery-QA-"+QUuid::createUuid().toString(QUuid::Id128));
 {
  QTemporaryDir installation;check(installation.isValid());
  pgn::ui::ComponentVersionsContext packaged;packaged.testnet=true;packaged.fetchOnOpen=false;
  packaged.manifestPath=installation.filePath("components.json");
  const QByteArray image="inert updater test executable";
  const auto sha=QString::fromLatin1(QCryptographicHash::hash(image,QCryptographicHash::Sha256).toHex());
  QJsonArray declared,updates;
  const QMap<QString,QString> directories{{"ui",""},{"core","Core/"},{"gpu","EngineRuntime/"},{"cpu","EngineRuntime/cpu/"}};
  for(const QString id:{"ui","core","gpu","cpu"}){
   const auto prefix=directories.value(id);
   check(QDir().mkpath(installation.filePath(prefix)));
   // 067a607: like walletComponentVersionsContext, a code root is the canonical folder (no trailing separator).
   const auto root=QFileInfo(installation.filePath(prefix)).canonicalFilePath();
   const auto program=root+"/"+id+".bin";
   QFile file(program);check(file.open(QIODevice::WriteOnly));check(file.write(image)==image.size());file.close();
   packaged.codeRoots.insert(id,root);packaged.primaryPrograms.insert(id,program);
   const auto path=(id=="gpu"||id=="cpu"?prefix:QString{})+id+".bin";
   declared.append(QJsonObject{{"id",id},{"version","1.0.0"},
       {"files",QJsonArray{QJsonObject{{"path",path},{"sha256",sha}}}}});
   updates.append(QJsonObject{{"id",id},{"version",id=="ui"?"1.0.1":"1.0.0"}});
  }
  QFile manifest(packaged.manifestPath);check(manifest.open(QIODevice::WriteOnly));
  const QJsonObject document{{"schema","PGN_COMPONENT_MANIFEST_V1"},{"network","testnet"},
      {"release_version","1.0.0"},{"published",true},{"components",declared}};
  check(manifest.write(QJsonDocument(document).toJson())>0);manifest.close();
  const auto local=pgn::ui::inspectLocalComponentVersions(packaged);
  for(const auto& component:local.value("components").toArray())
   check(component.toObject().value("state")=="matched_local_manifest");
  pgn::ui::ComponentVersionsDialog integrated(packaged);
  integrated.presentLocal(local);
  integrated.presentPublished({{"schema","PGN_AUTHENTICATED_COMPONENT_VIEW_V1"},{"publisher_authenticated",true},{"components",updates}});
  auto* list=integrated.findChild<QTableWidget*>("pgn-components-table");
  check(list&&list->item(0,0)->checkState()==Qt::Checked);
  for(int row=1;row<4;++row)check(list->item(row,3)->text()=="Up to date"&&!(list->item(row,0)->flags()&Qt::ItemIsUserCheckable));
  check(integrated.findChild<QPushButton*>("pgn-components-prepare")->isEnabled());
 }
 pgn::ui::ComponentVersionsContext context;context.testnet=true;context.fetchOnOpen=false;
 pgn::ui::ComponentVersionsDialog dialog(context);dialog.show();
 QEventLoop settle;QTimer::singleShot(100,&settle,&QEventLoop::quit);settle.exec();
 auto* table=dialog.findChild<QTableWidget*>("pgn-components-table");auto* download=dialog.findChild<QPushButton*>("pgn-components-prepare");auto* install=dialog.findChild<QPushButton*>("pgn-components-install");
 check(table&&download&&install);check(!download->isEnabled()&&!install->isVisible());
 QJsonArray installed,available;for(const auto* id:{"ui","core","gpu","cpu"}){installed.append(QJsonObject{{"id",id},{"state","matched_local_manifest"},{"version","1.2"}});available.append(QJsonObject{{"id",id},{"version",QString(id)=="core"?"1.2.0":"1.3"},{"compressed_bytes",23000000}});}
 const QJsonObject updateCatalog{{"schema","PGN_AUTHENTICATED_COMPONENT_VIEW_V1"},{"publisher_authenticated",true},
                                 {"release_version","148"},{"sequence",166},{"bundle_download_bytes",204265081},{"components",available}};
 dialog.presentLocal({{"manifest_state","valid"},{"release_version","144"},{"components",installed}});
 dialog.presentPublished(updateCatalog);
 check(table->rowCount()==4&&table->columnCount()==4);check(download->isEnabled());
 check(table->item(0,0)->checkState()==Qt::Checked);check(!(table->item(1,0)->flags()&Qt::ItemIsUserCheckable));check(table->item(1,3)->text()=="Up to date");
 capture(dialog,"available");
 // A click on a line does nothing: only the box of an update answers (Alex, 26 Dec 2026).
 const auto click=[table](const QPoint& at){
  const auto global=table->viewport()->mapToGlobal(at);
  QMouseEvent press(QEvent::MouseButtonPress,at,global,Qt::LeftButton,Qt::LeftButton,Qt::NoModifier),release(QEvent::MouseButtonRelease,at,global,Qt::LeftButton,Qt::NoButton,Qt::NoModifier);
  QApplication::sendEvent(table->viewport(),&press);QApplication::sendEvent(table->viewport(),&release);QCoreApplication::processEvents();
 };
 const auto quiet=table->grab().toImage();
 for(int row=0;row<4;++row)for(int column=row?0:1;column<4;++column)click(table->visualRect(table->model()->index(row,column)).center());
 check(table->grab().toImage()==quiet&&!table->hasFocus()&&table->selectedItems().isEmpty()&&table->focusPolicy()==Qt::TabFocus);
 click(table->visualRect(table->model()->index(0,0)).topLeft()+QPoint(13,19));check(table->item(0,0)->checkState()==Qt::Unchecked);
 table->item(0,0)->setCheckState(Qt::Checked);
 for(int row=0;row<4;++row)if(table->item(row,0)->flags()&Qt::ItemIsUserCheckable)table->item(row,0)->setCheckState(Qt::Unchecked);
 check(!download->isEnabled());dialog.findChild<QPushButton*>("pgn-components-select-all")->click();check(download->isEnabled());
 auto unknown=installed[3].toObject();unknown.insert("state","unidentified");installed[3]=unknown;dialog.presentLocal({{"manifest_state","valid"},{"components",installed}});check(!(table->item(3,0)->flags()&Qt::ItemIsUserCheckable));
 dialog.presentPublished({{"schema","PGN_AUTHENTICATED_COMPONENT_VIEW_V1"},{"publisher_authenticated",true},
                          {"components",QJsonArray{available[1]}}});
 capture(dialog,"incomplete");
 dialog.resize(850,440);app.processEvents();check(table->viewport()->width()>700&&table->viewport()->height()==table->rowCount()*table->rowHeight(0));
 QJsonArray newerLocal,olderPublic;for(const auto* id:{"ui","core","gpu","cpu"}){newerLocal.append(QJsonObject{{"id",id},{"state","matched_local_manifest"},{"version","3.0"}});olderPublic.append(QJsonObject{{"id",id},{"version","2.0"}});}
 dialog.presentLocal({{"manifest_state","valid"},{"components",newerLocal}});dialog.presentPublished({{"schema","PGN_AUTHENTICATED_COMPONENT_VIEW_V1"},{"publisher_authenticated",true},{"components",olderPublic}});
 check(!download->isEnabled()&&table->item(0,3)->text()=="Newer local build");check(dialog.findChild<QLabel*>("pgn-components-status")->text()=="No newer update is available for this installation.");
 capture(dialog,"newer-local");
 dialog.presentPublished({{"schema","PGN_AUTHENTICATED_COMPONENT_VIEW_V1"},{"publisher_authenticated",true},{"components",newerLocal}});check(dialog.findChild<QLabel*>("pgn-components-status")->text()=="All components are up to date.");
 auto* messageArea=dialog.findChild<QScrollArea*>("pgn-components-status-viewport");
 check(messageArea&&messageArea->height()<=dialog.fontMetrics().lineSpacing()+1);
 const auto shortHeight=messageArea->height();
 dialog.presentUpdateFailure("HTTP error occurred with status 504");
 check(table->item(0,3)->text()=="Last check outdated"&&table->item(0,2)->text()=="3.0"&&!download->isEnabled());
 auto* retryStatus=dialog.findChild<QLabel*>("pgn-components-status");
 check(retryStatus->text().contains("GitHub update service")&&retryStatus->text().contains("Last successful check:"));
 check(retryStatus->toolTip().contains("GitHub update service"));
 check(messageArea->height()>shortHeight&&messageArea->height()<=dialog.fontMetrics().lineSpacing()*3+1);
 dialog.presentPublished({{"schema","PGN_AUTHENTICATED_COMPONENT_VIEW_V1"},{"publisher_authenticated",true},{"components",newerLocal}});
 check(retryStatus->text()=="All components are up to date."&&retryStatus->toolTip().isEmpty());
 app.processEvents();
 check(messageArea->height()==shortHeight);
 check(!dialog.findChild<QPushButton*>("pgn-components-select-all")->isEnabled());capture(dialog,"up-to-date");
 dialog.presentLocal({{"manifest_state","valid"},{"release_version","144"},{"components",installed}});
 dialog.presentPublished(updateCatalog);
 dialog.presentProgress({{"schema","PGN_UPDATE_PROGRESS_V1"},{"stage","verify"},{"component","ui"},{"completed",2048},{"total",4096}});
 auto* progressCell=table->cellWidget(0,4);check(progressCell);
 auto* componentProgress=progressCell->findChild<QProgressBar*>("pgn-component-row-progress");check(componentProgress&&componentProgress->value()==2048&&componentProgress->maximum()==4096);
 capture(dialog,"verify");
 dialog.resize(640,dialog.height());app.processEvents();
 check(table->columnCount()==5&&table->viewport()->height()==table->rowCount()*table->rowHeight(0));
 dialog.resize(850,dialog.height());app.processEvents();
 dialog.presentProgress({{"schema","PGN_UPDATE_PROGRESS_V1"},{"stage","download"},{"component",""},{"completed",73400320},{"total",204265081}});
 auto* globalProgress=dialog.findChild<QProgressBar*>("pgn-components-progress");check(globalProgress&&globalProgress->value()==73400320&&globalProgress->maximum()==204265081);
 // Past the largest number a bar can count to, the share stays true and the text keeps the exact amount.
 dialog.presentProgress({{"schema","PGN_UPDATE_PROGRESS_V1"},{"stage","download"},{"component",""},{"completed",3000000000.},{"total",6000000000.}});
 check(globalProgress->maximum()>0&&globalProgress->text().contains("50%")&&globalProgress->text().contains("3000.0 / 6000.0 MB"));
 dialog.presentProgress({{"schema","PGN_UPDATE_PROGRESS_V1"},{"stage","download"},{"component",""},{"completed",6000000000.},{"total",6000000000.}});
 check(globalProgress->value()==globalProgress->maximum());
 dialog.presentProgress({{"schema","PGN_UPDATE_PROGRESS_V1"},{"stage","download"},{"component",""},{"completed",73400320},{"total",204265081}});
 capture(dialog,"download");
 dialog.presentUpdateFailure("Cannot reach the update server.");
 capture(dialog,"offline");
 dialog.presentUpdateFailure("Available component versions could not be authenticated.");
 capture(dialog,"error");
 dialog.presentUpdateFailure("Cannot reach the update server. "+QString(500,'A'));
 app.processEvents();
 check(table->columnCount()==4&&!globalProgress->isVisible()&&!dialog.property("pgn_update_progress").isValid());
 dialog.presentUpdateFailure("Cannot reach the update server. "+QString("The download could not begin. ").repeated(25));
 app.processEvents();
 check(messageArea->verticalScrollBar()->maximum()>0);
 // 81a4a63: the message area now grows to five lines before it scrolls.
 check(messageArea->height()<=dialog.fontMetrics().lineSpacing()*5+1);
 auto* status=dialog.findChild<QLabel*>("pgn-components-status");
 check(status&&status->parentWidget()->mapTo(&dialog,QPoint{}).y()<
       download->mapTo(&dialog,QPoint{}).y());
 if(dialog.findChild<QPushButton*>("pgn-components-whats-new"))
  check(messageArea->mapTo(&dialog,messageArea->rect().bottomLeft()).y()<table->mapTo(&dialog,QPoint{}).y());
 else
  check(table->mapTo(&dialog,table->rect().bottomLeft()).y()<status->parentWidget()->mapTo(&dialog,QPoint{}).y());

 // An authenticated helper can return a valid terminal result and leave
 // Horizon open if the installation stops before committing.
 QTemporaryDir receipts;
 check(receipts.isValid());
 const auto profilePath=receipts.filePath("wallet-core.json");
 const auto saveProfile=[&](QChar genesis){
  QFile file(profilePath);check(file.open(QIODevice::WriteOnly));
  const auto bytes=QJsonDocument(QJsonObject{{"executable",app.applicationFilePath()},
     {"genesis_hash",QString(64,genesis)}}).toJson();
  check(file.write(bytes)==bytes.size());
 };
 saveProfile('a');
 const auto identityA=pgn::wallet::readInstalledCoreProfile(profilePath).identity;
 saveProfile('b');
 const auto sampleB=pgn::wallet::readInstalledCoreProfile(profilePath);
 saveProfile('a');
 check(pgn::wallet::readInstalledCoreProfile(profilePath).identity==identityA);
 check(sampleB.identity!=identityA);
 check(pgn::wallet::installedCoreBinding({},sampleB,true).genesis==QString(64,'b'));
 const auto resultPath=receipts.filePath("result.json");
 const auto deliver=[&](pgn::ui::ComponentVersionsDialog& target,const QJsonObject& value){
  target.setProperty("pgn_update_result_file",resultPath);
  QTimer* installPoll=nullptr;
  for(auto* timer:target.findChildren<QTimer*>())if(timer->interval()==500)installPoll=timer;
  check(installPoll);
  QFile file(resultPath);check(file.open(QIODevice::WriteOnly));
  const auto bytes=QJsonDocument(value).toJson(QJsonDocument::Compact);
  check(file.write(bytes)==bytes.size());file.close();
  check(QMetaObject::invokeMethod(installPoll,"timeout"));
 };
 const QJsonObject completeFailure{{"schema","PGN_UPDATE_INSTALL_RESULT_V1"},{"publisher_authenticated",true},
   {"installation_committed",false},{"installation_performed",false},{"process_control_performed",true}};
 dialog.presentProgress({{"schema","PGN_UPDATE_PROGRESS_V1"},{"stage","drain"},{"component",""},{"completed",0},{"total",0}});
 capture(dialog,"install");
 dialog.presentProgress({{"schema","PGN_UPDATE_PROGRESS_V1"},{"stage","startup"},{"component",""},{"completed",0},{"total",0}});
 capture(dialog,"restart");
 const auto startupStatus=status->text();
 auto malformed=completeFailure;malformed.remove("installation_performed");
 deliver(dialog,malformed);
 check(status->text()==startupStatus&&globalProgress->isVisible());
 malformed=completeFailure;malformed["process_control_performed"]="true";
 deliver(dialog,malformed);
 check(status->text()==startupStatus&&globalProgress->isVisible());
 malformed=completeFailure;malformed["installation_performed"]=true;
 deliver(dialog,malformed);
 check(status->text()==startupStatus&&globalProgress->isVisible());
 deliver(dialog,completeFailure);
 check(status->text().contains("Installation did not complete")&&!globalProgress->isVisible());
 check(!install->isVisible());
 check(dialog.findChild<QPushButton*>("pgn-components-check")->isEnabled());

 // Close and Escape dismiss the active dialog without dropping its poll.
 // The actual install launcher and its result channel are tested separately.
 auto* active=new pgn::ui::ComponentVersionsDialog(context);
 active->setAttribute(Qt::WA_DeleteOnClose);
 const QPointer<pgn::ui::ComponentVersionsDialog> held(active);
 active->show();
 QTimer* activePoll=nullptr;
 for(auto* timer:active->findChildren<QTimer*>())if(timer->interval()==500)activePoll=timer;
 check(activePoll);
 activePoll->start();
 active->close();
 app.processEvents();
 check(held&&!held->isVisible()&&activePoll->isActive());
 held->show();
 held->reject();
 app.processEvents();
 check(held&&!held->isVisible()&&activePoll->isActive());
 deliver(*held,completeFailure);
 check(!activePoll->isActive());
 app.sendPostedEvents(nullptr,QEvent::DeferredDelete);
 check(!held);

 QMainWindow owner;
 owner.show();
 auto* attached=new pgn::ui::ComponentVersionsDialog(context,&owner);
 attached->show();
 QTimer* attachedPoll=nullptr;
 for(auto* timer:attached->findChildren<QTimer*>())if(timer->interval()==500)attachedPoll=timer;
 check(attachedPoll);
 attachedPoll->start();
 attached->close();
 check(!attached->isVisible()&&attachedPoll->isActive());
 check(owner.close());
 {
  // The installer closes without writing any result (it crashed, or was
  // killed). On every system the dialog notices, stops waiting and lets the
  // user check again; a dialog closed meanwhile is destroyed, so the footer
  // strip resumes its own update checks.
  const pgn::update::ComponentUpdateDeployment launcher{app.applicationFilePath(),
      {{"owned_update_protocol",1},{"genesis_hash",QString(64,'3')}}};
  const auto launch=[&](const QString& cache){
   return pgn::update::startDetachedComponentInstall(launcher,{{"schema","PGN_UPDATE_REQUEST_V1"},
       {"action","install"},{"cache",receipts.filePath(cache)}});
  };
  const auto pollOf=[&](pgn::ui::ComponentVersionsDialog& target){
   QTimer* poll=nullptr;
   for(auto* timer:target.findChildren<QTimer*>())if(timer->interval()==500)poll=timer;
   check(poll);return poll;
  };
  const auto waitUntil=[](const std::function<bool()>& done,int milliseconds){
   QElapsedTimer clock;clock.start();
   while(!done()&&clock.elapsed()<milliseconds){QEventLoop step;QTimer::singleShot(30,&step,&QEventLoop::quit);step.exec();}
   return done();
  };
  const QString closedMessage="The installer closed and its result is unavailable. Check for updates again.";

  pgn::ui::ComponentVersionsDialog crashed(context);crashed.show();
  auto* crashedPoll=pollOf(crashed);
  auto* crashedStatus=crashed.findChild<QLabel*>("pgn-components-status");
  pgn::ui::ComponentVersionsDialogTest::follow(crashed,launch("closed-cache"),launcher);
  check(crashedPoll->isActive()&&!crashed.findChild<QPushButton*>("pgn-components-check")->isEnabled());
  check(waitUntil([&]{return crashedStatus->text()==closedMessage;},8000));
  check(!crashedPoll->isActive()&&crashed.findChild<QPushButton*>("pgn-components-check")->isEnabled());

  auto* hidden=new pgn::ui::ComponentVersionsDialog(context);
  hidden->setAttribute(Qt::WA_DeleteOnClose);
  const QPointer<pgn::ui::ComponentVersionsDialog> closedEarly(hidden);
  hidden->show();
  pgn::ui::ComponentVersionsDialogTest::follow(*hidden,launch("hidden-cache"),launcher);
  hidden->close();
  check(closedEarly&&!closedEarly->isVisible());
  check(waitUntil([&]{app.sendPostedEvents(nullptr,QEvent::DeferredDelete);return closedEarly.isNull();},8000));

  // An installer that stays alive but never reports: the deadline ends the wait.
  qputenv("PGN_DIALOG_TEST_QUIET_INSTALLER","1");
  auto quiet=launch("quiet-cache");
  qunsetenv("PGN_DIALOG_TEST_QUIET_INSTALLER");
  const auto quietSession=QFileInfo(quiet.resultPath).absolutePath();
  pgn::ui::ComponentVersionsDialog waiting(context);waiting.show();
  auto* waitingPoll=pollOf(waiting);
  auto* waitingStatus=waiting.findChild<QLabel*>("pgn-components-status");
  pgn::ui::ComponentVersionsDialogTest::shortenInstallerDeadline(waiting,1200);
  pgn::ui::ComponentVersionsDialogTest::follow(waiting,std::move(quiet),launcher);
  QElapsedTimer quietClock;quietClock.start();
  check(waitUntil([&]{return !waitingPoll->isActive();},6000));
  check(quietClock.elapsed()>=1200&&waitingStatus->text().startsWith("The installer did not report a result in time."));
  QFile release(quietSession+"/finish");check(release.open(QIODevice::WriteOnly));release.close();
 }
 {
  // The first version check verifies the update helper on a worker thread:
  // the dialog answers at once, and no helper byte is hashed on the UI thread.
  QTemporaryDir package;check(package.isValid());
  check(QDir().mkpath(package.filePath("UpdateRuntime")));
  const QString helperName=QSysInfo::kernelType()=="winnt"?"horizon-updater.exe":"horizon-updater";
  const auto helper=package.filePath("UpdateRuntime/"+helperName);
  check(QFile::copy(app.applicationFilePath(),helper));
  QFile helperFile(helper);check(helperFile.open(QIODevice::ReadOnly));
  const auto helperSha=QString::fromLatin1(QCryptographicHash::hash(helperFile.readAll(),QCryptographicHash::Sha256).toHex());
  helperFile.close();
  QFile descriptor(package.filePath("UpdateRuntime/deployment.json"));check(descriptor.open(QIODevice::WriteOnly));
  check(descriptor.write(QJsonDocument(QJsonObject{{"schema","PGN_UPDATE_DEPLOYMENT_V1"},{"network","testnet"},
      {"genesis_hash",QString(64,'4')},{"helper","UpdateRuntime/"+helperName},{"sha256",helperSha}}).toJson())>0);
  descriptor.close();
  auto online=context;online.manifestPath=package.filePath("components.json");
  pgn::ui::ComponentVersionsDialog checking(online);checking.show();
  QJsonObject catalogue;checking.onPublishedCatalog=[&](const QJsonObject& value){catalogue=value;};
  auto& digests=pgn::update::codeFileDigestStatistics();
  const auto uiBytesBefore=digests.uiThreadBytes.load(),hashedBefore=digests.hashedBytes.load();
  checking.refreshPublished();
  auto* checkingStatus=checking.findChild<QLabel*>("pgn-components-status");
  check(catalogue.isEmpty()&&checkingStatus->text()=="Checking the update helper…");
  check(!checking.findChild<QPushButton*>("pgn-components-check")->isEnabled());
  capture(checking,"checking");
  QElapsedTimer waitClock;waitClock.start();
  while(catalogue.isEmpty()&&waitClock.elapsed()<20000){QEventLoop step;QTimer::singleShot(30,&step,&QEventLoop::quit);step.exec();}
  check(catalogue.value("publisher_authenticated").toBool()&&catalogue.value("schema")=="PGN_AUTHENTICATED_COMPONENT_VIEW_V1");
  check(digests.hashedBytes.load()-hashedBefore>=QFileInfo(helper).size());
  check(digests.uiThreadBytes.load()==uiBytesBefore);
  // A changed helper is refused, as before; only the thread doing the work moved.
  auto tampered=online;
  QFile changed(helper);check(changed.open(QIODevice::Append));check(changed.write("x",1)==1);changed.close();
  pgn::ui::ComponentVersionsDialog refused(tampered);refused.show();
  QJsonObject refusedCatalogue;refused.onPublishedCatalog=[&](const QJsonObject& value){refusedCatalogue=value;};
  QString failure;refused.onPublishedFailure=[&](const QString& error){failure=error;};
  refused.refreshPublished();
  waitClock.restart();
  while(failure.isEmpty()&&waitClock.elapsed()<20000){QEventLoop step;QTimer::singleShot(30,&step,&QEventLoop::quit);step.exec();}
  check(failure=="Update helper fingerprint differs"&&refusedCatalogue.isEmpty());
  check(refused.findChild<QPushButton*>("pgn-components-check")->isEnabled());
 }
#ifdef Q_OS_WIN
 {
  // Closing during a download asks first: keep it in the background, or stop it.
  qputenv("PGN_DIALOG_TEST_SLOW_HELPER","1");
  auto* background=new pgn::ui::ComponentVersionsDialog(context);
  background->setAttribute(Qt::WA_DeleteOnClose);
  const QPointer<pgn::ui::ComponentVersionsDialog> downloading(background);
  background->show();
  background->presentLocal({{"manifest_state","valid"},{"release_version","144"},{"components",installed}});
  background->presentPublished(updateCatalog);
  int asked=0;
  background->confirmKeepDownloading=[&]{++asked;return true;};
  const pgn::update::ComponentUpdateDeployment slow{app.applicationFilePath(),{{"genesis_hash",QString(64,'8')}}};
  check(pgn::ui::ComponentVersionsDialogTest::download(*background,slow));
  QElapsedTimer started;started.start();
  while(started.elapsed()<400){QEventLoop step;QTimer::singleShot(20,&step,&QEventLoop::quit);step.exec();}
  qunsetenv("PGN_DIALOG_TEST_SLOW_HELPER");
  check(pgn::ui::ComponentVersionsDialogTest::downloading(*background));
  background->close();
  app.processEvents();
  check(asked==1&&downloading&&!downloading->isVisible()&&pgn::ui::ComponentVersionsDialogTest::downloading(*downloading));
  downloading->show();
  downloading->presentProgress({{"schema","PGN_UPDATE_PROGRESS_V1"},{"stage","download"},
                                {"component",""},{"completed",73400320},{"total",204265081}});
  capture(*downloading,"background-reopened");
  downloading->reject();
  app.processEvents();
  check(asked==2&&downloading&&!downloading->isVisible()&&pgn::ui::ComponentVersionsDialogTest::downloading(*downloading));
  downloading->show();
  downloading->confirmKeepDownloading=[&]{++asked;return false;};
  downloading->close();
  app.processEvents();
  app.sendPostedEvents(nullptr,QEvent::DeferredDelete);
  check(asked==3&&!downloading);
 }
#endif

 // An interrupted installation stays visible even when no update catalogue
 // can be fetched. The fixture uses a unique test-mode application directory.
 context.genesisHash=QString(64,'5');const auto store=pgn::update::updateStateDirectory(context.genesisHash)+"/installation";check(QDir().mkpath(store));
 QFile journal(store+"/transaction.json");check(journal.open(QIODevice::WriteOnly));journal.write(QJsonDocument(QJsonObject{{"schema","PGN_COHORT_ACTIVATION_V1"},{"state","starting_candidate"},{"restoration_completed",false}}).toJson());journal.close();
 pgn::ui::ComponentVersionsDialog recovery(context);recovery.show();recovery.presentLocal({{"manifest_state","valid"},{"components",installed}});recovery.presentPublished({{"schema","PGN_AUTHENTICATED_COMPONENT_VIEW_V1"},{"publisher_authenticated",true},{"components",available}});app.processEvents();
 // 81a4a63: no separate "Restore previous version" button any more; the main button becomes "Retry update".
 const QString interrupted="The last update was interrupted. Retry to finish it, then check for updates again.";
 auto* retry=recovery.findChild<QPushButton*>("pgn-components-prepare");check(!recovery.findChild<QPushButton*>("pgn-components-recover"));
 check(retry&&retry->isVisible()&&retry->isEnabled()&&retry->text()=="Retry update");
 check(!recovery.findChild<QPushButton*>("pgn-components-install")->isVisible());
 const auto* recoveryStatus=recovery.findChild<QLabel*>("pgn-components-status");
 check(recoveryStatus&&recoveryStatus->text()==interrupted);
 capture(recovery,"interrupted");
 deliver(recovery,completeFailure);
 check(recoveryStatus->text()==interrupted);
 check(retry->isVisible()&&retry->isEnabled()&&retry->text()=="Retry update");
#ifdef Q_OS_WIN
 auto noProfile=context;
 noProfile.genesisHash.clear();
 pgn::ui::ComponentVersionsDialog recoveryWithoutProfile(noProfile);
 recoveryWithoutProfile.show();
 auto* prepareWithoutProfile=recoveryWithoutProfile.findChild<QPushButton*>("pgn-components-prepare");
 auto* statusWithoutProfile=recoveryWithoutProfile.findChild<QLabel*>("pgn-components-status");
 check(prepareWithoutProfile&&statusWithoutProfile&&prepareWithoutProfile->text()=="Download selected");
 const pgn::update::ComponentUpdateDeployment launcher{app.applicationFilePath(),
     {{"owned_update_protocol",1},{"genesis_hash",context.genesisHash}}};
 auto silent=pgn::update::startDetachedComponentInstall(launcher,{{"schema","PGN_UPDATE_REQUEST_V1"},
      {"action","install"},{"cache",receipts.filePath("silent-cache")}});
 QElapsedTimer silence;silence.start();
 pgn::ui::ComponentVersionsDialogTest::follow(recoveryWithoutProfile,std::move(silent),launcher);
 check(!prepareWithoutProfile->isEnabled());
 while(!prepareWithoutProfile->isEnabled()&&silence.elapsed()<4200){
  QEventLoop step;
  QTimer::singleShot(30,&step,&QEventLoop::quit);
  step.exec();
 }
 check(silence.elapsed()>=1500);
 check(prepareWithoutProfile->isEnabled()&&prepareWithoutProfile->isVisible()&&prepareWithoutProfile->text()=="Retry update");
 check(statusWithoutProfile->text()==interrupted);
#endif
 // The retry does not depend on the selection; once the journal is gone the button downloads again.
 auto* choices=recovery.findChild<QTableWidget*>("pgn-components-table");choices->item(0,0)->setCheckState(Qt::Unchecked);check(retry->isEnabled()&&retry->text()=="Retry update");
 check(journal.remove());recovery.presentLocal({{"manifest_state","valid"},{"components",installed}});check(retry->isVisible()&&retry->text()=="Download selected");
 QDir().rmdir(store);QDir().rmdir(QFileInfo(store).absolutePath());
 // Restore previous version: offered for the version the updater kept.
 const auto restoreGenesis=QString(64,'7');
 const auto restoreStore=pgn::update::updateStateDirectory(restoreGenesis)+"/installation";
 const auto runningCohort=restoreStore+"/cohorts/"+QString(20,'b'),keptCohort=restoreStore+"/cohorts/"+QString(20,'a');
 check(QDir().mkpath(runningCohort)&&QDir().mkpath(keptCohort));
 const auto writeJson=[&](const QString& path,const QJsonObject& value){
  QFile file(path);check(file.open(QIODevice::WriteOnly|QIODevice::Truncate));
  const auto bytes=QJsonDocument(value).toJson();check(file.write(bytes)==bytes.size());
 };
 writeJson(keptCohort+"/components.json",{{"schema","PGN_COMPONENT_MANIFEST_V1"},{"release_version","1.4.0"}});
 writeJson(restoreStore+"/current.json",{{"schema","PGN_ACTIVE_COHORT_V1"},{"network","testnet"},{"genesis_hash",restoreGenesis},
   {"cohort",runningCohort},{"inventory_sha256",QString(64,'b')},{"sequence",5},
   {"previous",QJsonObject{{"schema","PGN_ACTIVE_COHORT_V1"},{"network","testnet"},{"genesis_hash",restoreGenesis},
    {"cohort",keptCohort},{"inventory_sha256",QString(64,'a')},{"sequence",4}}}});
 auto restoreContext=context;restoreContext.genesisHash=restoreGenesis;restoreContext.manifestPath=runningCohort+"/components.json";
 pgn::ui::ComponentVersionsDialog restoring(restoreContext);restoring.show();
 {QEventLoop wait;QTimer::singleShot(300,&wait,&QEventLoop::quit);wait.exec();}
 restoring.presentLocal({{"manifest_state","valid"},{"components",installed}});
 auto* restoreButton=restoring.findChild<QPushButton*>("pgn-components-restore");
 check(restoreButton&&restoreButton->isVisible()&&restoreButton->isEnabled()&&restoreButton->toolTip().contains("version 1.4.0"));
 capture(restoring,"restore-available");
 check(!dialog.findChild<QPushButton*>("pgn-components-restore")->isVisible());
 QString question;
 restoring.confirmRestore=[&](const QString& text){question=text;return false;};
 restoreButton->click();
 check(question.startsWith("Restore version 1.4.0?")&&question.contains("Wallets and results are not changed."));
 QTimer* restorePoll=nullptr;
 for(auto* timer:restoring.findChildren<QTimer*>())if(timer->interval()==500)restorePoll=timer;
 check(restorePoll&&!restorePoll->isActive());
 const QJsonObject rollbackStopped{{"schema","PGN_UPDATE_ROLLBACK_RESULT_V1"},{"rollback_performed",false},
   {"installation_performed",false},{"installation_committed",false},{"process_control_performed",true}};
 deliver(restoring,rollbackStopped);
 const auto* restoreStatus=restoring.findChild<QLabel*>("pgn-components-status");
 check(restoreStatus->text()=="The previous version did not start. Horizon kept the current version.");
 check(restoreButton->isVisible()&&restoreButton->isEnabled());
 capture(restoring,"restore-failed");
 auto completeSuccess=completeFailure;
 completeSuccess["installation_performed"]=true;
 completeSuccess["installation_committed"]=true;
 deliver(dialog,completeSuccess);
 check(status->text().contains("Installation completed")&&!install->isVisible()&&!download->isEnabled());
 capture(dialog,"installed");
 check(!dialog.findChild<QPushButton*>("pgn-components-check")->isEnabled());
 pgn::ui::ComponentVersionsDialog reopened(context);
 reopened.show();
 reopened.refreshLocal();
 check(!reopened.findChild<QPushButton*>("pgn-components-prepare")->isEnabled());
 check(!reopened.findChild<QPushButton*>("pgn-components-check")->isEnabled());
 check(!reopened.findChild<QPushButton*>("pgn-components-recover")&&
       reopened.findChild<QPushButton*>("pgn-components-prepare")->text()=="Download selected");
 auto rollbackDone=rollbackStopped;
 for(const auto* key:{"rollback_performed","installation_performed","installation_committed"})rollbackDone[key]=true;
 deliver(restoring,rollbackDone);
 check(restoreStatus->text()=="Previous version restored. Reopen Horizon to use it.");
 check(QFile::remove(keptCohort+"/components.json")&&QFile::remove(restoreStore+"/current.json"));
 QDir().rmdir(keptCohort);QDir().rmdir(runningCohort);QDir().rmdir(restoreStore+"/cohorts");QDir().rmdir(restoreStore);
 std::cout<<"PASS "<<checks<<" optional component selection/layout checks; no download or process control\n";
}
