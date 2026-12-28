#include "update/component_update_service.h"
#include "update/mining_update_resume.h"
#include "update/update_paths.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonArray>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSaveFile>
#include <QUuid>
#include <QSysInfo>
#include <iostream>
#include <stdexcept>
#ifdef Q_OS_WIN
#include <windows.h>
#endif

int main(int argc,char** argv){
 QCoreApplication app(argc,argv);
 const auto helperName=QSysInfo::kernelType()=="winnt"?"horizon-updater.exe":"horizon-updater";
 if(QFileInfo(app.applicationFilePath()).fileName()==helperName){
  const auto args=app.arguments();
  if(args.size()==5&&args.at(1)=="--request-file"&&args.at(3)=="--result-file"){
   QFile input(args.at(2));
   if(!input.open(QIODevice::ReadOnly))return 5;
   const auto mode=QJsonDocument::fromJson(input.readAll()).object().value("fixture").toString();
   if(mode=="detached-silent"){
    const auto root=QFileInfo(args.at(4)).absolutePath();
    QFile ready(root+"/ready");
    if(!ready.open(QIODevice::WriteOnly))return 9;
    ready.close();
    QElapsedTimer wait;wait.start();
    while(wait.elapsed()<3000&&!QFile::exists(root+"/finish"))QThread::msleep(10);
    return 9;
   }
   if(mode!="detached-result")return 5;
   QFile result(args.at(4));
   if(!result.open(QIODevice::WriteOnly))return 6;
   result.write(R"({"schema":"PGN_UPDATE_PROGRESS_V1","stage":"startup","completed":0,"total":0,"component":""})");
   result.close();
#ifdef Q_OS_WIN
   const auto nativePath=QDir::toNativeSeparators(result.fileName()).toStdWString();
   const auto fileHandle=CreateFileW(nativePath.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);
   if(fileHandle==INVALID_HANDLE_VALUE)return 7;
   QSaveFile terminal(result.fileName());
   const QByteArray replacement=R"({"schema":"PGN_UPDATE_HELPER_ERROR_V1","error":"would replace progress"})";
   const bool written=terminal.open(QIODevice::WriteOnly)&&terminal.write(replacement)==replacement.size();
   const bool replaced=written&&terminal.commit();
   CloseHandle(fileHandle);
   if(!written||replaced)return 8;
#endif
   std::cout<<R"({"schema":"PGN_UPDATE_HELPER_ERROR_V1","error":"Fixture could not replace the result file","error_type":"OSError","installation_committed":false,"installation_performed":false,"result_file_written":false})"<<std::endl;
   return 1;
  }
  QFile input;input.open(stdin,QIODevice::ReadOnly);const auto request=QJsonDocument::fromJson(input.readAll()).object();const auto fixture=request.value("fixture").toString();
  if(fixture=="delay")QThread::sleep(30);
  if(fixture=="ongoing"||fixture=="repeated"){
   for(int i=1;i<=7;++i){
    const auto bytes=fixture=="repeated"?1:i;
    std::cerr<<"{\"schema\":\"PGN_UPDATE_PROGRESS_V1\",\"stage\":\"download\",\"component\":\"\",\"completed\":"<<bytes<<",\"total\":10}\n"<<std::flush;
    QThread::msleep(85);
   }
  }
  if(fixture=="oversized"){std::cout<<std::string(140000,'x');return 0;}
  if(fixture=="malformed"){std::cout<<"invalid JSON";return 0;}
  if(fixture=="failure"){std::cout<<"{\"error\":\"Fixture refused\"}";return 1;}
  if(fixture=="progress"){std::cerr<<"{\"schema\":\"PGN_UPDATE_PROGRESS_V1\",\"stage\":\"download\",\"component\":\"\",\"completed\":5,\"total\":10}\n"<<std::flush;}
  if(request.value("action")=="inspect_storage"||request.value("action")=="clean_storage"){
   QJsonObject result{{"schema","PGN_DIAGNOSTIC_STORAGE_V1"},{"cleaned",request.value("action")=="clean_storage"},{"process_control_performed",fixture=="storage-process"},{"cache",QJsonObject{{"path","fixture/cache"},{"total_bytes",100},{"reclaimable_bytes",50}}}};
   if(fixture=="storage-wrong-action")result.insert("cleaned",!result.value("cleaned").toBool());
   std::cout<<QJsonDocument(result).toJson(QJsonDocument::Compact).toStdString();return 0;
  }
  const auto schema=fixture=="wrong-type"?"WRONG":request.value("action")=="check"?"PGN_AUTHENTICATED_COMPONENT_VIEW_V1":request.value("action")=="prepare"?"PGN_AUTHENTICATED_STAGE_RECEIPT_V1":"PGN_UPDATE_INSTALL_PREPARATION_V1";
  std::cout<<QJsonDocument(QJsonObject{{"schema",schema},{"publisher_authenticated",true},{"installation_performed",false}}).toJson(QJsonDocument::Compact).toStdString();return 0;
 }
 const auto testGenesis=QString(64,'5');
 const auto foreignGenesis=testGenesis.left(20)+QString(44,'6');
 if(app.arguments().contains("--read-update-scope")){
  app.setApplicationName("fixture-update-scope");
  std::cout<<pgn::update::updateStateDirectory(testGenesis).toStdString();
  return 0;
 }
 app.setOrganizationName("PGN-Update-History-QA");
 if(app.arguments().size()==3&&app.arguments().at(1)=="--read-update-history"){
  app.setApplicationName(app.arguments().at(2));
  const auto restored=pgn::update::componentUpdateDiagnosticHistory(testGenesis);
  if(restored.isEmpty()||restored.size()>24||!pgn::update::componentUpdateDiagnosticHistory(foreignGenesis).isEmpty())return 2;
  bool success=false,cancelled=false,closed=false;
  for(const auto& item:restored){
   const auto entry=item.toObject();
   if(entry.value("event")=="progress"||entry.contains("error")||entry.contains("diagnostic_scope")||
      entry.value("started_at_utc").toString().isEmpty())return 3;
   if(entry.value("action")=="check"&&entry.value("event")=="completed"&&entry.value("publisher_verified").toBool())success=true;
   if(entry.value("reason")=="cancelled")cancelled=true;
   if(entry.value("reason")=="closed_during_update")closed=true;
  }
  return success&&cancelled&&closed?0:4;
 }
 const auto appName=QString("fixture-")+QUuid::createUuid().toString(QUuid::Id128);
 app.setApplicationName(appName);
 int checks=0;
 const auto require=[&](bool okay,const char* message){++checks;if(!okay)throw std::runtime_error(message);};
 try{
  require(pgn::update::componentUpdateFailureMessage("HTTP error occurred with status 504").contains("GitHub update service"),"GitHub outage was not identified");
  require(pgn::update::componentUpdateFailureMessage("HTTP 429").contains("429"),"Rate-limit detail lost");
  {const QString files="Undeclared cohort files: move these files out of C:/PGN/app, then install the update again. They do not belong to Horizon: status 503.png, timeout.log.";
   require(pgn::update::componentUpdateFailureMessage(files)==files,"User file names were read as a network error");}
  require(pgn::update::componentUpdateFailureMessage("getaddrinfo failed").contains("Internet connection"),"Connection failure has no actionable message");
  require(pgn::update::componentUpdateFailureMessage("Signature mismatch")=="Signature mismatch","Integrity error was relabelled as a network outage");
  // The strip retries only these two failures; it classifies them through the same words the service writes.
  require(pgn::update::componentUpdateGithubUnavailable(pgn::update::componentUpdateFailureMessage("HTTP 503")),"A GitHub outage would not be retried");
  require(pgn::update::componentUpdateServerUnreachable(pgn::update::componentUpdateFailureMessage("getaddrinfo failed")),"A lost connection would not be retried");
  require(!pgn::update::componentUpdateGithubUnavailable(pgn::update::componentUpdateFailureMessage("Signature mismatch"))&&!pgn::update::componentUpdateServerUnreachable("Signature mismatch"),"An integrity error would be retried");
  require(pgn::update::componentUpdateFailureMessage(pgn::update::componentUpdateFailureMessage("HTTP 502"))==pgn::update::componentUpdateFailureMessage("HTTP 502"),"A GitHub outage message changed when shown a second time");
  {
   const auto slow=pgn::update::componentUpdateFailureMessage("The update operation timed out. Installed components are unchanged.");
   require(!slow.contains("Internet")&&!slow.contains("update server")&&slow.contains("unchanged"),"A slow computer was reported as an Internet outage");
   require(pgn::update::componentUpdateFailureMessage(slow)==slow,"The slow-computer message changed when shown a second time");
   const auto stale=pgn::update::componentUpdateFailureMessage("timestamp.json is expired");
   require(stale.contains("date and time")&&stale.contains("next publication"),"Expired update information has no actionable message");
   require(pgn::update::componentUpdateFailureMessage("Connection timed out").contains("Internet connection"),"A network timeout lost its message");
  }
  QTemporaryDir temp;require(temp.isValid(),"Temporary directory unavailable");QDir().mkpath(temp.path()+"/UpdateRuntime");const auto helper=temp.path()+"/UpdateRuntime/"+helperName;require(QFile::copy(app.applicationFilePath(),helper),"Inert helper copy failed");QFile binary(helper);require(binary.open(QIODevice::ReadOnly),"Helper fixture unreadable");QCryptographicHash digest(QCryptographicHash::Sha256);require(digest.addData(&binary),"Fixture hash failed");binary.close();
  QJsonObject deployment{{"schema","PGN_UPDATE_DEPLOYMENT_V1"},{"network","testnet"},{"genesis_hash",QString(64,'5')},{"helper","UpdateRuntime/"+QString(helperName)},{"sha256",QString::fromLatin1(digest.result().toHex())}};
  const auto writeDeployment=[&](const QJsonObject& value){
   QFile descriptor(temp.path()+"/UpdateRuntime/deployment.json");
   const auto bytes=QJsonDocument(value).toJson(QJsonDocument::Compact);
   require(descriptor.open(QIODevice::WriteOnly)&&descriptor.write(bytes)==bytes.size(),"Descriptor fixture unavailable");
  };
  writeDeployment(deployment);
  auto resolved=pgn::update::componentUpdateDeployment(temp.path(),true);require(resolved.helper==helper,"Wrong helper selected");bool rejected=false;try{pgn::update::componentUpdateDeployment(temp.path(),false);}catch(const std::exception&){rejected=true;}require(rejected,"Wrong network was admitted");
  {
   const auto executable=temp.path()+"/"+QFileInfo(app.applicationFilePath()).fileName();
   require(QFile::copy(app.applicationFilePath(),executable),"Update scope fixture copy failed");
   const auto home=temp.path()+"/override";
   const auto readScope=[&] {
    auto environment=QProcessEnvironment::systemEnvironment();
    environment.insert("PGN_HORIZON_HOME",home);
    QProcess process;
    process.setProcessEnvironment(environment);
    process.start(executable,{"--read-update-scope"});
    require(process.waitForFinished(5000)&&process.exitStatus()==QProcess::NormalExit&&process.exitCode()==0,
            "Update scope fixture failed");
    return QString::fromUtf8(process.readAllStandardOutput());
   };
   const auto prefix=home+"/fixture-update-scope/updates";
   const auto genesisPath="/"+testGenesis.left(20);
   require(readScope()==prefix+genesisPath,"Graphical update scope changed");
   for(const auto& edition:{QStringLiteral("cli"),QStringLiteral("headless"),QStringLiteral("cli-debian13"),QStringLiteral("headless-debian13")}){
    auto variant=deployment;
    variant.insert("edition",edition);
    writeDeployment(variant);
    const auto variantDeployment=pgn::update::componentUpdateDeployment(temp.path(),true);
    const auto request=pgn::update::componentUpdateRequest(variantDeployment,{},temp.path(),temp.path()+"/user-data","check",{"ui"});
    require(request.value("context").toObject().value("edition")==edition,"Request lost the update edition");
    require(readScope()==prefix+"-"+edition+genesisPath,"Update scope shares another edition's storage");
   }
   for(const auto& invalid:{QJsonValue("window"),QJsonValue(""),QJsonValue("other"),QJsonValue(),QJsonValue(7)}){
    auto variant=deployment;
    variant.insert("edition",invalid);
    writeDeployment(variant);
    rejected=false;
    try{pgn::update::componentUpdateDeployment(temp.path(),true);}
    catch(const std::exception& error){rejected=QByteArray(error.what()).contains("Invalid update deployment edition");}
    require(rejected,"Invalid update edition was admitted");
    require(readScope().isEmpty(),"Invalid update edition fell back to the graphical store");
   }
   writeDeployment(deployment);
  }
  auto launcher=resolved;
  launcher.context.insert("owned_update_protocol",1);
  const auto detached=pgn::update::startDetachedComponentInstall(launcher,{{"schema","PGN_UPDATE_REQUEST_V1"},
      {"action","install"},{"fixture","detached-result"},{"cache",temp.path()+"/detached-cache"}});
  QElapsedTimer detachedClock;detachedClock.start();
  QJsonObject receipt;
  do {
   QThread::msleep(10);
   receipt=pgn::update::readDetachedComponentInstallResult(detached.resultPath);
  } while(detachedClock.elapsed()<3000&&receipt.value("schema")!="PGN_UPDATE_HELPER_ERROR_V1");
  require(receipt.value("schema")=="PGN_UPDATE_HELPER_ERROR_V1"
      &&receipt.value("result_file_written")==QJsonValue(false),"Detached stdout result did not supersede stale progress");
  QFile primary(detached.resultPath);
  require(primary.open(QIODevice::ReadOnly)&&QJsonDocument::fromJson(primary.readAll()).object().value("schema")=="PGN_UPDATE_PROGRESS_V1",
      "Detached fixture overwrote the primary progress result");
  primary.close();
  const auto arbiter=temp.path()+"/receipt-arbitration";
  require(QDir().mkpath(arbiter),"Detached receipt arbitration directory unavailable");
  const auto primaryPath=arbiter+"/result.json";
  const auto secondaryPath=arbiter+"/result-stdout.json";
  const auto seed=[&](const QString& path,const QByteArray& bytes){
   QFile file(path);require(file.open(QIODevice::WriteOnly),"Detached receipt fixture unavailable");
   require(file.write(bytes)==bytes.size(),"Detached receipt fixture write failed");
  };
  seed(primaryPath,R"({"schema":"PGN_UPDATE_INSTALL_RESULT_V1"})");
  seed(secondaryPath,R"({"schema":"PGN_UPDATE_HELPER_ERROR_V1"})");
  require(pgn::update::readDetachedComponentInstallResult(primaryPath).isEmpty(),
      "A schema-only result was accepted");
  seed(secondaryPath,R"({"schema":"PGN_UPDATE_HELPER_ERROR_V1","error_type":"OSError","error":"fallback","installation_performed":false,"installation_committed":false})");
  require(pgn::update::readDetachedComponentInstallResult(primaryPath).value("error")=="fallback",
      "A malformed primary hid a complete stdout result");
  seed(primaryPath,R"({"schema":"PGN_UPDATE_RECOVERY_RESULT_V1","installation_committed":false,"recovery_performed":true,"previous_inventory_verified":true})");
  require(pgn::update::readDetachedComponentInstallResult(primaryPath).value("recovery_performed")==QJsonValue(true),
      "A secondary result replaced the primary recovery receipt");
  seed(primaryPath,R"({"schema":"PGN_UPDATE_PROGRESS_V1","stage":"startup","completed":0,"total":0,"component":""})");
  seed(secondaryPath,R"({"schema":"PGN_UPDATE_HELPER_ERROR_V1",)");
  require(pgn::update::readDetachedComponentInstallResult(primaryPath).value("stage")=="startup",
      "Partial stdout hid the last valid progress");
  seed(primaryPath,R"({"schema":"PGN_UPDATE_ROLLBACK_RESULT_V1","rollback_performed":true,"installation_performed":true,"installation_committed":true,"process_control_performed":true})");
  require(pgn::update::readDetachedComponentInstallResult(primaryPath).value("rollback_performed")==QJsonValue(true),
      "A completed restore of the previous version was not read");
  seed(primaryPath,R"({"schema":"PGN_UPDATE_ROLLBACK_RESULT_V1","rollback_performed":false,"installation_performed":true,"installation_committed":true,"process_control_performed":true})");
  require(pgn::update::readDetachedComponentInstallResult(primaryPath).isEmpty(),
      "An inconsistent restore result was accepted");
  require(!pgn::update::DetachedComponentInstall{}.hasExited(),"An installation that never started was reported as ended");
  QElapsedTimer exitClock;exitClock.start();
  while(exitClock.elapsed()<2500&&!detached.hasExited())QThread::msleep(10);
  require(detached.hasExited(),"The helper's exit was not observed");
#ifdef Q_OS_WIN
  const auto outputPath=QDir::toNativeSeparators(QFileInfo(detached.resultPath).absolutePath()+"/result-stdout.json").toStdWString();
  const auto blocked=CreateFileW(outputPath.c_str(),GENERIC_READ,0,nullptr,OPEN_EXISTING,0,nullptr);
  require(blocked!=INVALID_HANDLE_VALUE,"Cannot simulate a temporarily unreadable verdict");
  const auto temporarilyUnreadable=pgn::update::readDetachedComponentInstallResult(detached.resultPath);
  CloseHandle(blocked);
  require(temporarilyUnreadable.value("stage")=="startup","The progress receipt was lost while stdout was locked");
  require(pgn::update::readDetachedComponentInstallResult(detached.resultPath).value("schema")=="PGN_UPDATE_HELPER_ERROR_V1",
      "The terminal verdict was not readable after releasing the lock");
#endif
  {
  // A helper that runs without a result, then ends: it is reported as running
  // while it waits, and as ended afterwards (Windows by its process handle,
  // Linux by its PID and start time).
  const auto segment=QString("cache with spaces ")+QChar(0x00e9)+QString(72,'x');
  const auto longCache=temp.path()+"/"+segment+"/"+segment+"/"+segment;
  const auto silent=pgn::update::startDetachedComponentInstall(launcher,{{"schema","PGN_UPDATE_REQUEST_V1"},
      {"action","install"},{"fixture","detached-silent"},{"cache",longCache}});
  require(silent.resultPath.size()>260,"Long paths are not covered by the fixture");
  const auto silentSession=QFileInfo(silent.resultPath).absolutePath();
  QElapsedTimer silentClock;silentClock.start();
  while(silentClock.elapsed()<2500&&!QFile::exists(silentSession+"/ready"))QThread::msleep(10);
  require(QFile::exists(silentSession+"/ready")&&!silent.hasExited(),
      "The exact helper was reported as ended while waiting");
  QFile finish(silentSession+"/finish");
  require(finish.open(QIODevice::WriteOnly),"Cannot complete the silent helper fixture");
  finish.close();
  silentClock.restart();
  while(silentClock.elapsed()<2500&&!silent.hasExited())QThread::msleep(10);
  require(silent.hasExited()&&pgn::update::readDetachedComponentInstallResult(silent.resultPath).isEmpty(),
      "The exact helper exited without a receipt, but no exit was observed");
  }
  const auto activation=pgn::update::currentUpdateActivation(temp.path(),temp.path()+"/user-data");
  require(activation.value("ui_pid").toInteger()==app.applicationPid(),"Activation process identity differs");
  require(activation.value("application_root")==temp.path()&&activation.value("data_root")==temp.path()+"/user-data","Activation changed the application/data scope");
#ifdef Q_OS_LINUX
  require(activation.value("schema")=="PGN_LINUX_UPDATE_ACTIVATION_V1","Wrong Linux activation schema");
  QFile boot("/proc/sys/kernel/random/boot_id");require(boot.open(QIODevice::ReadOnly),"Boot identity unavailable");
  require(activation.value("ui_birth").toString().startsWith(QString::fromLatin1(boot.readAll().trimmed())+":"),"Linux activation lost boot identity");
#endif
  require(pgn::update::componentVersionComparison("1.2","1.2.0").value_or(1)==0,"Padded version comparison differs");
  require(pgn::update::componentVersionComparison("1.9","1.10").value_or(0)<0,"Numeric versions compared as text");
  require(!pgn::update::componentVersionComparison("custom","1.2"),"Unknown version became current");
  const auto contextRequest=pgn::update::componentUpdateRequest(resolved,QJsonObject{{"components",QJsonArray{QJsonObject{{"id","ui"},{"state","matched_local_manifest"},{"version","1.0"}},QJsonObject{{"id","cpu"},{"state","unidentified"},{"version","custom"}}}}},temp.path(),temp.path()+"/user-data","check",{"ui"});
  require(!contextRequest.value("context").toObject().contains("edition"),"Graphical request gained an edition field");
  require(contextRequest.value("context").toObject().value("installed").toArray().isEmpty(),"Read-only catalogue comparison was blocked by a newer local build");
  const auto installContext=pgn::update::componentUpdateRequest(resolved,QJsonObject{{"components",QJsonArray{QJsonObject{{"id","ui"},{"state","matched_local_manifest"},{"version","1.0"}},QJsonObject{{"id","cpu"},{"state","unidentified"},{"version","custom"}}}}},temp.path(),temp.path()+"/user-data","prepare_install",{"ui"});
  require(installContext.value("context").toObject().value("installed").toArray().size()==1&&installContext.value("context").toObject().value("installed").toArray()[0].toObject().value("version")=="1.0","Installation lost its real verified anti-downgrade floor");
  require(contextRequest.value("context").toObject().value("protected_roots").toArray().contains(temp.path()+"/user-data"),"User data was not protected from staging");
  const auto recovery=pgn::update::componentUpdateRequest(resolved,{},temp.path(),temp.path()+"/user-data","recover",{});
  require(!recovery.contains("selected")&&!recovery.contains("activation")&&!recovery.contains("base_cohort"),"Recovery invented a new update selection/activation");
  require(recovery.value("installation_store").toString().endsWith("/installation"),"Recovery store is absent");
  const auto restore=pgn::update::componentUpdateRequest(resolved,{},temp.path(),temp.path()+"/user-data","rollback",{"ui"});
  require(!restore.contains("selected")&&!restore.contains("activation")&&restore.value("base_cohort")==temp.path()&&
          restore.value("installation_store").toString().endsWith("/installation")&&restore.value("action")=="rollback",
          "Restore previous version must name only the running version and its store");
  pgn::update::ComponentUpdateService service(resolved);int results=0,errors=0;QString lastError;service.onResult=[&](const QJsonObject&){++results;};service.onError=[&](const QString& error){++errors;lastError=error;};
  const auto wait=[&]{QElapsedTimer clock;clock.start();while(service.busy()&&clock.elapsed()<10000){app.processEvents();QThread::msleep(5);}require(!service.busy(),"Helper did not settle");};
  const auto request=[](const QString& fixture=QString{}){return QJsonObject{{"action","check"},{"fixture",fixture}};};
  // Warmed up elsewhere, the helper has answered nothing here, and starts as before.
  {bool warmed=false;auto* worker=QThread::create([&]{pgn::update::warmComponentUpdateHelper(resolved);warmed=true;});worker->start();require(worker->wait(30000)&&warmed,"The helper was not warmed up");delete worker;require(!service.busy()&&results==0&&errors==0,"The warm-up spoke for a check");}
  require(service.start(request()),"Valid helper request refused");require(!service.start(request()),"Concurrent operation was admitted");wait();require(results==1&&errors==0,"Successful helper response lost");
  {int observed=0;service.onProgress=[&](const QJsonObject& value){if(value.value("completed").toInt()==5&&value.value("total").toInt()==10)++observed;};require(service.start(request("progress")),"Progress fixture refused");wait();require(observed==1,"Measured progress did not cross the actual child-process transport");service.onProgress={};--results;}
  {QJsonObject value{{"schema","PGN_UPDATE_PROGRESS_V1"},{"stage","download"},{"component","gpu"},{"completed",5},{"total",10}};require(pgn::update::validComponentUpdateProgress(value),"Valid progress rejected");value.insert("completed",11);require(!pgn::update::validComponentUpdateProgress(value),"Progress beyond total admitted");value.insert("completed",1.5);require(!pgn::update::validComponentUpdateProgress(value),"Fractional byte count admitted");value.insert("completed",1);value.insert("path","private");require(!pgn::update::validComponentUpdateProgress(value),"Unbounded private progress field admitted");}
  {
   auto* watchdog=service.findChild<QTimer*>();
   require(watchdog,"Missing helper watchdog");
   const auto exercise=[&](const QString& fixture){
    bool intervalSet=false;
    service.onProgress=[&](const QJsonObject&){
     if(!intervalSet){
      intervalSet=true;watchdog->start(350);
     }
    };
    require(service.start(QJsonObject{{"action","prepare"},{"fixture",fixture}}),"Slow download fixture refused");
    wait();service.onProgress={};
    require(intervalSet,"Slow download did not produce valid progress");
   };
   const auto beforeGood=results;
   exercise("ongoing");require(results==beforeGood+1,"An advancing download expired despite confirmed byte progress");--results;
   const auto beforeBad=errors;
   exercise("repeated");require(errors==beforeBad+1&&lastError.contains("timed out",Qt::CaseInsensitive),"Repeated counts renewed the idle watchdog");
  }
  for(const auto& fixture:{QString("failure"),QString("malformed"),QString("wrong-type"),QString("oversized")}){const auto before=errors;require(service.start(request(fixture)),"Fixture request refused");wait();require(errors==before+1&&!lastError.isEmpty(),"Bad helper response was accepted or completed twice");}
  require(service.start(request("delay")),"Cancellation fixture refused");app.processEvents();service.cancel();wait();require(lastError.contains("cancelled"),"Cancellation was not distinct");
  require(service.start(request()),"Request after cancellation refused");wait();require(results==2,"Cancellation poisoned the next request");
  service.onStatus=[&](const QString&){service.cancel();};require(service.start(request()),"Reentrant cancellation refused");wait();service.onStatus={};require(lastError.contains("cancelled"),"Status callback cancellation launched an unintended operation");
  {
   const QJsonObject snapshot{{"components",QJsonArray{
      QJsonObject{{"id","ui"},{"state","reported_local_manifest"},{"version","1.2.3"}},
      QJsonObject{{"id","gpu"},{"state","unidentified"},{"version","9.0"}}}}};
   const auto state=[&](const QString& action){
       return pgn::update::componentUpdateRequest(resolved,snapshot,temp.path(),
           temp.path()+"/user-data",action,{"ui"}).value("context").toObject().value("installed").toArray();
   };
   require(state("check").isEmpty(),"Read-only check carried a local version floor");
#ifdef Q_OS_WIN
   const auto floor=state("prepare_install");
   require(floor.size()==1&&floor[0].toObject().value("version")=="1.2.3",
           "Windows helper did not receive the declared version for verification");
#else
   require(state("prepare_install").isEmpty(),"A non-Windows preparation carried an unverified version");
#endif
  }
  require(!service.start(QJsonObject{{"action","execute"}}),"Arbitrary execution operation admitted");
  {pgn::update::ComponentUpdateService missing({temp.path()+"/missing.exe",{}});int failed=0;missing.onError=[&](const QString&){++failed;};require(missing.start(request()),"Failed-start fixture refused");QElapsedTimer clock;clock.start();while(missing.busy()&&clock.elapsed()<5000){app.processEvents();QThread::msleep(5);}require(!missing.busy()&&failed==1,"Failed start did not settle exactly once");}
  {
   const QString data=temp.path()+"/resume",genesis(64,'a');require(QDir().mkpath(data),"Resume fixture unavailable");
   const QJsonArray devices{QJsonObject{{"kind","gpu"},{"device","GPU/first"}},QJsonObject{{"kind","gpu"},{"device","GPU/second"}},QJsonObject{{"kind","cpu"},{"device","CPU/local/0"},{"threads",137}}};
   pgn::update::saveMiningUpdateResume(data,genesis,devices,1000);
   require(pgn::update::takeMiningUpdateResume(data,genesis,true,1001)==devices,"Update lost devices or exact CPU thread count");
   require(pgn::update::takeMiningUpdateResume(data,genesis,true,1002).isEmpty(),"Update state replayed a second time");
   pgn::update::saveMiningUpdateResume(data,genesis,devices,1000);
   require(pgn::update::takeMiningUpdateResume(data,genesis,false,1001).isEmpty(),"Normal launch started computation");
   require(!QFile::exists(pgn::update::miningResumePath(data)),"Normal launch left a latent update restart");
   const auto refused=[&](const auto& operation){try{operation();return false;}catch(const std::exception&){return true;}};
   for(const auto now:{999LL,1901LL}){pgn::update::saveMiningUpdateResume(data,genesis,devices,1000);require(refused([&]{pgn::update::takeMiningUpdateResume(data,genesis,true,now);}),"Future or expired resume admitted");require(!QFile::exists(pgn::update::miningResumePath(data)),"Expired state remained replayable");}
   pgn::update::saveMiningUpdateResume(data,genesis,devices,1000);
   require(refused([&]{pgn::update::takeMiningUpdateResume(data,QString(64,'b'),true,1001);}),"Cross-network resume admitted");
   auto duplicate=devices;duplicate.append(devices.first());require(!pgn::update::validMiningResumeDevices(duplicate),"Duplicate device resume admitted");
   for(const auto threads:{0,257})require(!pgn::update::validMiningResumeDevices({QJsonObject{{"kind","cpu"},{"device","CPU/local/0"},{"threads",threads}}}),"Unsafe thread count admitted");
   pgn::update::saveMiningUpdateResume(data,genesis,{},1000);require(pgn::update::takeMiningUpdateResume(data,genesis,true,1001).isEmpty(),"All-OFF update enabled resources");
   require(refused([&]{pgn::update::saveMiningUpdateResume(data+"/missing-parent",genesis,devices,1000);}),"Failed state write was treated as successful");
  }
  for(const auto& action:{QString("inspect_storage"),QString("clean_storage")}){
   const auto before=results;require(service.start(QJsonObject{{"action",action}}),"Offline maintenance refused");wait();require(results==before+1,"Local storage result incorrectly required online publisher authentication");
  }
  for(const auto& fixture:{QString("storage-process"),QString("storage-wrong-action")}){
   const auto before=errors;require(service.start(QJsonObject{{"action","inspect_storage"},{"fixture",fixture}}),"Invalid-storage fixture refused before validation");wait();require(errors==before+1,"Unexpected storage process control or operation accepted");
  }
  {
   pgn::update::ComponentUpdateService pending(resolved);
   require(pending.start(request("delay")),"Interrupted-check fixture refused");
  }
  QProcess reader;
  reader.start(app.applicationFilePath(),{"--read-update-history",appName});
  require(reader.waitForFinished(10000)&&reader.exitStatus()==QProcess::NormalExit&&reader.exitCode()==0,
          "A fresh process failed to recover the bounded own-chain update history");
  require(QFile::remove(pgn::update::updateStateDirectory(testGenesis)+"/update-diagnostics.json"),
          "Could not remove private updater diagnostic fixture");
  {
   // The application and the updater must agree on "repair needed".
   const auto store=pgn::update::updateStateDirectory(testGenesis)+"/installation";
   require(QDir().mkpath(store),"Could not create the installation-state fixture");
   const auto write=[&](const QString& name,const QJsonObject& value){
    QFile file(store+"/"+name);if(!file.open(QIODevice::WriteOnly|QIODevice::Truncate))return false;
    const auto raw=QJsonDocument(value).toJson();return file.write(raw)==raw.size();};
   const QJsonObject before{{"schema","PGN_ACTIVE_COHORT_V1"},{"network","testnet"},{"genesis_hash",testGenesis},
    {"cohort",store+"/cohorts/old"},{"inventory_sha256",QString(64,'a')},{"sequence",4},{"previous",QJsonValue()}};
   const QJsonObject candidate{{"cohort",store+"/cohorts/new"},{"inventory_sha256",QString(64,'b')},{"sequence",5},{"expected_current",before}};
   auto previous=before;previous.remove("previous");
   const QJsonObject selected{{"schema","PGN_ACTIVE_COHORT_V1"},{"network","testnet"},{"genesis_hash",testGenesis},
    {"cohort",candidate.value("cohort")},{"inventory_sha256",candidate.value("inventory_sha256")},{"sequence",5},{"previous",previous}};
   const auto transaction=[&](const QString& state){
    return QJsonObject{{"schema","PGN_COHORT_ACTIVATION_V1"},{"state",state},{"before",before},{"candidate",candidate},{"restoration_completed",false}};};
   require(write("transaction.json",transaction("starting_candidate"))&&write("current.json",before)&&
           pgn::update::componentUpdateNeedsRecovery(testGenesis),"A candidate that never became the selection must require repair");
   require(write("current.json",selected)&&!pgn::update::componentUpdateNeedsRecovery(testGenesis),
           "A published selection with a missing final receipt was reported as needing repair");
   auto moved=selected;moved.insert("sequence",6);
   require(write("current.json",moved)&&pgn::update::componentUpdateNeedsRecovery(testGenesis),
           "A selection that differs from the intended one must still require repair");
   require(write("current.json",selected)&&write("transaction.json",transaction("prepared"))&&
           pgn::update::componentUpdateNeedsRecovery(testGenesis),"Only the starting state may be completed by the selection");
   require(write("transaction.json",transaction("committed"))&&!pgn::update::componentUpdateNeedsRecovery(testGenesis),
           "A committed installation was reported as needing repair");
   require(pgn::update::componentUpdateRollbackFingerprint(testGenesis).isEmpty(),"A committed installation was reported as rolled back");
   auto restored=transaction("recovered_previous");restored.insert("restoration_completed",true);
   require(write("transaction.json",restored),"Could not write the rollback fixture");
   const auto rollback=pgn::update::componentUpdateRollbackFingerprint(testGenesis);
   require(rollback.size()==64&&!pgn::update::componentUpdateNeedsRecovery(testGenesis),
           "A completed rollback must be reported once, without asking for repair");
   auto unfinished=restored;unfinished.insert("restoration_completed",false);
   require(write("transaction.json",unfinished)&&pgn::update::componentUpdateRollbackFingerprint(testGenesis).isEmpty(),
           "An unfinished rollback must not be reported as the previous version being back");
   auto later=restored;later.insert("state","startup_failed");
   require(write("transaction.json",later)&&pgn::update::componentUpdateRollbackFingerprint(testGenesis)!=rollback,
           "Each rollback must have its own fingerprint");
   {
    // Restore previous version: offered only for a kept version inside the store.
    const auto running=store+"/cohorts/"+QString(20,'b'),kept=store+"/cohorts/"+QString(20,'a');
    const auto outside=QFileInfo(store).absolutePath()+"/"+QString(20,'c');
    require(QDir().mkpath(running)&&QDir().mkpath(kept)&&QDir().mkpath(outside),"Could not create the kept-version fixture");
    QFile manifest(kept+"/components.json");
    require(manifest.open(QIODevice::WriteOnly)&&manifest.write(R"({"schema":"PGN_COMPONENT_MANIFEST_V1","release_version":"1.4.0"})")>0,
            "Could not write the kept-version manifest");
    manifest.close();
    const auto selection=[&](const QString& previous){
     return QJsonObject{{"schema","PGN_ACTIVE_COHORT_V1"},{"network","testnet"},{"genesis_hash",testGenesis},
      {"cohort",QDir::toNativeSeparators(running)},{"inventory_sha256",QString(64,'b')},{"sequence",5},
      {"previous",QJsonObject{{"schema","PGN_ACTIVE_COHORT_V1"},{"network","testnet"},{"genesis_hash",testGenesis},
       {"cohort",QDir::toNativeSeparators(previous)},{"inventory_sha256",QString(64,'a')},{"sequence",4}}}};};
    require(write("current.json",selection(kept))&&
            pgn::update::componentUpdatePreviousVersion(testGenesis,running)==std::optional<QString>("1.4.0"),
            "The kept previous version was not offered");
    require(!pgn::update::componentUpdatePreviousVersion(testGenesis,kept),"A version that is not running offered a restore");
    require(!pgn::update::componentUpdatePreviousVersion(testGenesis,{}),"An unknown running folder offered a restore");
    require(write("current.json",selection(outside))&&!pgn::update::componentUpdatePreviousVersion(testGenesis,running),
            "A version outside the updater's store was offered");
    require(write("current.json",selection(kept))&&write("transaction.json",transaction("prepared"))&&
            !pgn::update::componentUpdatePreviousVersion(testGenesis,running),"A restore was offered during an interrupted update");
    const QByteArray installedBytes=R"({"schema":"PGN_COMPONENT_MANIFEST_V1","release_version":"1.5.0"})";
    QFile installed(running+"/components.json");
    require(installed.open(QIODevice::WriteOnly)&&installed.write(installedBytes)==installedBytes.size(),
            "Could not write the running-version manifest");
    installed.close();
    const auto inventoryHash=QString::fromLatin1(QCryptographicHash::hash(installedBytes,QCryptographicHash::Sha256).toHex());
    auto active=selection(kept);
    active.insert("inventory_sha256",inventoryHash);
    require(write("current.json",active)&&write("transaction.json",transaction("committed"))&&
            pgn::update::componentUpdateInstalledSequence(testGenesis,running)==std::optional<qint64>(5),
            "The running managed release lost its notes sequence");
    require(!pgn::update::componentUpdateInstalledSequence(testGenesis,kept),
            "An inactive cohort was treated as the running release");
    auto remembered=active;
    remembered.remove("previous");
    auto rollbackBase=selection(kept);
    rollbackBase.insert("previous",remembered);
    auto rollbackJournal=transaction("committed");
    rollbackJournal.insert("before",rollbackBase);
    rollbackJournal.insert("candidate",QJsonObject{{"cohort",active.value("cohort")},{"rollback",true}});
    active.insert("sequence",6);
    require(write("current.json",active)&&write("transaction.json",rollbackJournal)&&
            pgn::update::componentUpdateInstalledSequence(testGenesis,running)==std::optional<qint64>(5),
            "Restored notes used the anti-rollback floor as a release identity");
    require(QFile::remove(installed.fileName())&&!pgn::update::componentUpdateInstalledSequence(testGenesis,running),
            "Installed notes were authorized against a missing inventory");
    require(QFile::remove(kept+"/components.json")&&QDir().rmdir(kept)&&QDir().rmdir(running)&&QDir().rmdir(outside)
            &&QDir().rmdir(store+"/cohorts"),"Could not remove the kept-version fixture");
   }
   require(QFile::remove(store+"/transaction.json")&&QFile::remove(store+"/current.json"),"Could not remove the installation-state fixture");
  }
  std::cout<<"PASS "<<checks<<" updater transport/lifecycle checks; inert helper only, no network/GPU/wallet/installed code touched\n";return 0;
 }catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}
}
