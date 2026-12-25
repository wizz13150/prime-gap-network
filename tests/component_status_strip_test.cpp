#include "ui/component_status_strip.h"
#include <QApplication>
#include <QEventLoop>
#include <QTimer>
#include <QDir>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QSaveFile>
#include <QElapsedTimer>
#include <QProgressBar>
#include <QTableWidget>
#include <QThread>
#include <iostream>
#include "paints_at_rest.h"
int main(int argc,char** argv){
 QApplication app(argc,argv);pgn::ui::ComponentVersionsContext context;context.fetchOnOpen=false;
 if(argc>=3&&QString::fromLocal8Bit(argv[1])=="--profile-rebind"){
  const QString root=QString::fromLocal8Bit(argv[2]);QTemporaryDir runtime;if(!runtime.isValid())return 30;
  context.manifestPath=root+"/components.json";context.coreProfilePath=runtime.filePath("wallet-core.json");
  const QString core=root+"/Core/pgn-core"
#ifdef Q_OS_WIN
  ".exe"
#endif
  ;
  const auto bind=[&](const QString& image){QSaveFile file(context.coreProfilePath);if(!file.open(QIODevice::WriteOnly))return false;file.write(QJsonDocument(QJsonObject{{"executable",image},{"genesis_hash",QString(64,'a')}}).toJson());return file.commit();};
  pgn::ui::ComponentStatusStrip strip(context);
  const auto row=[&]{for(const auto& x:strip.property("pgn_component_local_snapshot").toJsonObject()["components"].toArray())if(x.toObject()["id"]=="core")return x.toObject();return QJsonObject{};};
  const auto wait=[&](const QString& state){QElapsedTimer clock;clock.start();while(row()["state"]!=state&&clock.elapsed()<3500){app.processEvents();QThread::msleep(5);}return row()["state"]==state;};
  if(!wait("unidentified")||!bind(core)||!wait("matched_local_manifest")||!row()["primary_bound"].toBool())return 32;
  if(pgn::ui::inspectLocalComponentVersions(context)["components"].toArray()[1].toObject()["state"]!="matched_local_manifest")return 33;
  if(!bind(root+"/missing-core")||!wait("unidentified"))return 34;
  if(!QFile::remove(context.coreProfilePath)||!bind(core)||!wait("matched_local_manifest"))return 35;
  std::cout<<"PASS atomic profile rebind: absent/valid/invalid/recreated; fresh primary hash binding without restart\n";return 0;
 }
 if(argc>=3&&QString::fromLocal8Bit(argv[1])=="--installed-gpu-updates"){
  const auto expected=QString::fromLocal8Bit(argv[2]);
  const auto root=QCoreApplication::applicationDirPath();
  auto installed=pgn::ui::walletComponentVersionsContext(root,root+"/test-runtime",true);
  installed.fetchOnOpen=false;
  const auto manifest=pgn::ui::inspectLocalComponentVersions(installed,pgn::ui::ComponentInventory::Manifest);
  const auto files=pgn::ui::inspectLocalComponentVersions(installed);
  const auto localGpu=[](const QJsonObject& snapshot){
   for(const auto& entry:snapshot.value("components").toArray())if(entry.toObject().value("id")=="gpu")return entry.toObject();
   return QJsonObject{};
  };
  if(localGpu(manifest).value("state")!="reported_local_manifest"||localGpu(manifest).value("version").toString()!=expected)return 40;
  if(localGpu(files).value("state")!="matched_local_manifest"||!localGpu(files).value("primary_bound").toBool())return 41;
  pgn::ui::ComponentVersionsDialog dialog(installed);
  dialog.presentLocal(manifest);
  dialog.presentProgress({{"schema","PGN_UPDATE_PROGRESS_V1"},{"stage","metadata"},{"component",""},{"completed",0},{"total",0}});
  dialog.presentPublished({{"schema","PGN_AUTHENTICATED_COMPONENT_VIEW_V1"},{"publisher_authenticated",true},
     {"components",QJsonArray{QJsonObject{{"id","gpu"},{"version",expected}}}}});
  auto* table=dialog.findChild<QTableWidget*>("pgn-components-table");
  auto* progress=dialog.findChild<QProgressBar*>();
  if(!table||table->item(2,1)->text()!=expected||table->item(2,3)->text()!="Up to date"||!progress||!progress->isHidden())return 42;
  dialog.presentPublished({{"schema","PGN_AUTHENTICATED_COMPONENT_VIEW_V1"},{"publisher_authenticated",true},
     {"components",QJsonArray{QJsonObject{{"id","gpu"},{"version","2026.11.20.93"}}}}});
  if(table->item(2,1)->text()!=expected||table->item(2,3)->text()!="Newer local build"||
     table->item(2,0)->flags().testFlag(Qt::ItemIsUserCheckable))return 43;
  std::cout<<"PASS installed GPU manifest, executable binding and Updates row\n";return 0;
 }
 if(argc>=3&&QString::fromLocal8Bit(argv[1])=="--inspect-installed"){
  const auto product=QString::fromLocal8Bit(argv[2]);
  const auto resolved=pgn::ui::walletComponentVersionsContext(product,product+"/data/testnet/ui-runtime",true);
  const auto value=pgn::ui::inspectLocalComponentVersions(resolved);
  for(const auto& entry:value.value("components").toArray())if(entry.toObject().value("id")=="cpu"){
   std::cout<<QJsonDocument(entry.toObject()).toJson(QJsonDocument::Compact).constData()<<"\n";return 0;
  }
  return 12;
 }
 if(argc>=3&&QString::fromLocal8Bit(argv[1])=="--inspect"){
  const auto root=QString::fromLocal8Bit(argv[2]);context.manifestPath=root+"/components.json";
  context.codeRoots={{"ui",root},{"core",argc>3?QString::fromLocal8Bit(argv[3]):root+"/Core"},{"gpu",root+"/EngineRuntime"}};
  context.primaryPrograms={{"ui",root+"/PGN-Horizon.exe"},{"core",context.codeRoots.value("core")+"/pgn-core.exe"}};
  const auto value=pgn::ui::inspectLocalComponentVersions(context);std::cout<<QJsonDocument(value).toJson(QJsonDocument::Compact).constData()<<"\n";
  for(const auto& entry:value.value("components").toArray()){const auto row=entry.toObject();if(row.value("id")!="cpu"&&row.value("state")!="matched_local_manifest")return 6;}
  return 0;
 }
 QWidget window;auto* box=new QHBoxLayout(&window);auto* network=new QLabel("TESTNET · Gold blocks 0 · 1 peer");network->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);box->addWidget(network,1);
 auto* status=new pgn::ui::ComponentStatusStrip(context,&window);box->addWidget(status);
 QEventLoop loop;QTimer::singleShot(80,&loop,&QEventLoop::quit);loop.exec();
 status->presentLocal({{"components",QJsonArray{QJsonObject{{"id","ui"},{"state","matched_local_manifest"},{"version","1.2.3"},{"code_root","verified-code"}},QJsonObject{{"id","core"},{"state","unidentified"},{"code_root","existing-code"}},QJsonObject{{"id","cpu"},{"state","unidentified"},{"code_root",""}}}}});
 const auto updates=status->findChild<QToolButton*>("pgn-component-update-status");
 if(!updates||status->findChildren<QToolButton*>().size()!=1||
    !updates->toolTip().contains("UI · 1.2.3")||!updates->toolTip().contains("CORE · unverified")||
    !updates->toolTip().contains("CPU · not configured"))return 1;
 status->presentPublished({{"component_versions_available",false},{"packages",QJsonArray{QJsonObject{{"version","99.0"}}}}});
 if(updates->text()!="Updates · versions unavailable")return 2;
 QJsonObject signedCatalog{{"schema","PGN_AUTHENTICATED_COMPONENT_VIEW_V1"},{"publisher_authenticated",true},
    {"components",QJsonArray{QJsonObject{{"id","ui"},{"version","1.2.4"}}}}};
 status->presentPublished(signedCatalog);
 if(updates->text()!="Updates · 1 available"||updates->property("state")!="update")return 7;
 signedCatalog.insert("components",QJsonArray{QJsonObject{{"id","ui"},{"version","1.2.3"}}});status->presentPublished(signedCatalog);
 if(updates->text()!="Updates · partially verified")return 8;
 status->presentPublished({{"component_versions_available",false}});
 if(updates->text()!="Updates · partially verified")return 9;
 QJsonArray installed,available;
 for(const auto& pair:QList<QPair<QString,QString>>{{"ui","2026.11.6.25"},{"core","2026.11.6.2"},{"gpu","2026.11.6.6"},{"cpu","2026.11.6.389"}}){
  installed.append(QJsonObject{{"id",pair.first},{"state","matched_local_manifest"},{"version",pair.second},{"code_root","verified-code"}});
  available.append(QJsonObject{{"id",pair.first},{"version",pair.second}});
 }
 status->presentLocal({{"components",installed}});signedCatalog.insert("components",available);status->presentPublished(signedCatalog);
 if(updates->text()!="Updates · up to date"||updates->property("state")!="current")return 10;
 for(const auto& item:installed){
  const auto row=item.toObject();
  if(!updates->toolTip().contains(row.value("id").toString().toUpper()+" · "+row.value("version").toString()))return 11;
 }
 status->presentUpdateChecking();
 if(updates->text()!="Updates · checking"||updates->property("state")!="checking")return 12;
 status->presentUpdateFailure("Controlled offline check");
 if(updates->text()!="Updates · check failed"||updates->property("state")!="stale"||!updates->toolTip().contains("Controlled offline check"))return 13;
 status->presentUpdateFailure("GitHub update service is temporarily unavailable (HTTP 504)");
 if(updates->text()!="Updates · GitHub unavailable"||updates->property("state")!="stale")return 17;
 status->presentPublished(signedCatalog);
 if(updates->property("state")!="current")return 14;
 status->presentLocal({{"components",installed}});
 if(updates->property("state")!="current")return 15;
 auto newer=installed;auto newerUI=newer[0].toObject();newerUI.insert("version","2026.11.6.26");newer[0]=newerUI;
 status->presentLocal({{"components",newer}});
 // b5fedb6: a verified local build ahead of the published one is no longer counted as unverified.
 if(updates->text()!="Updates · newer installed"||updates->property("state")!="current"||!updates->toolTip().contains("UI · 2026.11.6.26"))return 16;
 status->presentLocal({{"components",installed}});status->presentPublished(signedCatalog);
 for(int width:{800,1280,1920}){
  window.resize(width,60);window.show();app.processEvents();
  if(!status->rect().contains(updates->geometry()))return 3;
  if(status->geometry().right()>=window.width()||network->width()<180)return 4;
 }
 // Model 12A: the light turns only while a check runs, the words swap, and the button fills with real bytes.
 auto* button=static_cast<pgn::ui::UpdateButton*>(updates);
 const QString shots=argc>1?QString::fromLocal8Bit(argv[1]):QString();
 const auto shoot=[&](const char* name){if(shots.isEmpty())return;QDir().mkpath(shots);QImage image(updates->size()*3,QImage::Format_ARGB32_Premultiplied);image.setDevicePixelRatio(3);image.fill(QColor("#071820"));updates->render(&image);image.save(shots+"/"+name+".png");};
 const auto settle=[&]{button->swapMotion().finish();button->fillMotion().finish();app.processEvents();};
 updates->setFocusPolicy(Qt::NoFocus);updates->clearFocus();
 settle();if(button->lightMotion().moving())return 19;
 status->presentUpdateChecking();if(!button->lightMotion().moving()||!button->swapMotion().moving()||updates->text()!="Updates · checking")return 20;
 button->swapMotion().hold(90);button->lightMotion().hold(300);shoot("maj-verification-1");button->swapMotion().finish();button->lightMotion().hold(760);shoot("maj-verification-2");
 status->presentPublished(signedCatalog);if(button->lightMotion().moving()||!button->swapMotion().moving())return 21;
 settle();const auto rest=updates->grab().toImage();
 if(PaintsAtRest::during(updates,1000)!=0)return 31;
 status->presentPublished(signedCatalog);if(button->swapMotion().moving())return 22;
 auto older=signedCatalog;auto rows=older.value("components").toArray();auto first=rows[0].toObject();first.insert("version","2026.12.30.1");rows[0]=first;older.insert("components",rows);
 status->presentPublished(older);button->swapMotion().hold(200);shoot("maj-disponible");settle();shoot("maj-disponible-fin");
 updates->click();
 auto* dialog=dynamic_cast<pgn::ui::ComponentVersionsDialog*>(status->findChild<QDialog*>("pgn-component-versions"));
 if(!dialog)return 18;
 const auto* whatsNew=dialog->findChild<QPushButton*>("pgn-components-whats-new");
 if(!whatsNew||!whatsNew->isVisible())return 44;
 app.processEvents();
 const auto bytes=[&](const char* stage,double done,double total){dialog->presentProgress({{"schema","PGN_UPDATE_PROGRESS_V1"},{"stage",stage},{"component",""},{"completed",done},{"total",total}});app.processEvents();};
 bytes("download",4820000,48200000);const int wide=updates->width();if(updates->text()!="Updates · 4.8 of 48.2 MB")return 23;
 settle();if(qAbs(button->shownPart()-.1)>.001)return 24;
 bytes("download",28920000,48200000);if(updates->text()!="Updates · 28.9 of 48.2 MB"||!button->fillMotion().moving())return 25;
 button->fillMotion().hold(70);if(button->shownPart()<=.1||button->shownPart()>=.6)return 26;shoot("maj-octets");settle();
 bytes("download",48200000,48200000);settle();if(updates->width()!=wide)return 27;
 {QImage image(updates->size(),QImage::Format_ARGB32_Premultiplied);QElapsedTimer clock;clock.start();for(int i=0;i<300;++i)updates->render(&image);std::cout<<"updates button: "<<clock.nsecsElapsed()/300/1000<<" us each\n";}
 auto* install=dialog->findChild<QPushButton*>("pgn-components-install");
 dialog->setProperty("pgn_update_progress",QVariant{});install->show();install->setEnabled(true);app.processEvents();
 if(updates->text()!="Updates · ready to install")return 28;
 button->swapMotion().hold(200);shoot("maj-pret");settle();shoot("maj-pret-fin");
 if(PaintsAtRest::during(updates,1000)!=0)return 32;
 install->hide();app.processEvents();if(updates->text()!="Updates · 1 available")return 29;
 status->presentPublished(signedCatalog);settle();if(updates->grab().toImage()!=rest)return 30;
 if(argc>1){QDir().mkpath(QString::fromLocal8Bit(argv[1]));window.resize(1280,60);app.processEvents();if(!window.grab().save(QString::fromLocal8Bit(argv[1])+"/component-footer.png"))return 5;}
 std::cout<<"PASS: single update button, four installed versions, same component dialog, checked/outdated/error states and 800/1280/1920 layout.\n";
}
