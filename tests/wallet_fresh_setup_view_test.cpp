#include "ui/wallet_core_view.h"
#include <QStackedWidget>
#include <QLineEdit>
#include <QLabel>
#include <QWizard>
#include "wallet/runtime_paths.h"
#include "wallet/setup_selection.h"
#include "wallet/core_runtime.h"
#include "ui/wallet_management_panel.h"
#include "ui/render/horizon_workspace_style.h"
#include <QApplication>
#include <QTemporaryDir>
#include <QPushButton>
#include <QFile>
#include <QJsonDocument>
#include <QJsonArray>
#include <QCryptographicHash>
#include <QUuid>
#include <QPixmap>
#include <QElapsedTimer>
#include <QThread>
#include <QToolButton>
#include <iostream>
#include <memory>
#include <optional>
int main(int argc,char** argv){
 QTemporaryDir temp;if(!temp.isValid())return 2;
 // The suggested node folder follows the user profile: keep it inside this test.
 const auto userData=temp.filePath("suggested-profile");qputenv("APPDATA",QFile::encodeName(userData));qputenv("XDG_DATA_HOME",QFile::encodeName(userData));
 qputenv("PGN_HORIZON_HOME",QFile::encodeName(userData)); // task 82: the suggested node folder is in the Horizon home
 QApplication app(argc,argv);QCoreApplication::setOrganizationName("PGN-TEST");QCoreApplication::setApplicationName("wallet-fresh-"+QUuid::createUuid().toString(QUuid::Id128));
 const auto root=temp.filePath("application"),data=temp.filePath("user-data/PGNCore");QDir().mkpath(root+"/Core");QFile executable(root+"/Core/pgn-core.exe");if(!executable.open(QIODevice::WriteOnly))return 3;const QByteArray fixture("INERT TEST FIXTURE NEVER EXECUTED");executable.write(fixture);executable.close();
 const QJsonObject deployment{{"product","PGN Core"},{"chain","test"},{"frontend","daemon"},{"executable","pgn-core.exe"},{"executable_sha256",QString::fromLatin1(QCryptographicHash::hash(fixture,QCryptographicHash::Sha256).toHex())},{"genesis_hash",QString(64,'b')},{"rpc_port",30101},{"peer_port",30102}};
 QFile manifest(root+"/Core/core-template.json");if(!manifest.open(QIODevice::WriteOnly))return 4;manifest.write(QJsonDocument(QJsonObject{{"schema","PGN_CORE_BUNDLE_V1"},{"deployment",deployment},{"files",QJsonArray{QJsonObject{{"path","pgn-core.exe"},{"bytes",fixture.size()},{"sha256",deployment.value("executable_sha256")}}}}}).toJson());manifest.close();
 const auto configuration=pgn::wallet::coreRuntimeDirectory(root,true);if(QFileInfo::exists(configuration))return 5;
 // Zero manipulation: with nothing to reopen, the first Full Node start creates the node and its
 // wallet in the suggested folder by itself, exactly as "Create node and wallet" would, without a wizard.
 const auto suggested=QDir::cleanPath(QFileInfo(pgn::wallet::defaultCoreDataDirectory(QString(64,'b'))).absoluteFilePath());
 if(!suggested.startsWith(QDir::cleanPath(userData)))return 16;
 {
  auto* first=pgn::ui::createWalletCoreView(root,{},true);
  // Horizon works alone here: it never sends the user to the wallet pages (Robert, 17 Dec 2026, new chain).
  int sent=0;pgn::ui::bindWalletStartupAttention(first,[&sent](QString){++sent;});
  auto* firstPages=first->findChild<QStackedWidget*>("pgn-wallet-pages");
  const auto quiet=[&]{return !sent&&!first->property("pgn_wallet_setup_required").toBool()&&firstPages&&firstPages->currentIndex()==0;};
  if(!quiet())return 21;
  first->show();app.processEvents();
  const auto profilePath=QDir(configuration).filePath("wallet-core.json");
  QElapsedTimer created;created.start();while(!QFileInfo::exists(profilePath)&&created.elapsed()<8000){app.processEvents();QThread::msleep(5);}
  QFile saved(profilePath);if(!saved.open(QIODevice::ReadOnly))return 17;const auto profile=QJsonDocument::fromJson(saved.readAll()).object();saved.close();
  if(profile.value("data_directory").toString()!=suggested||profile.value("wallet")!="PGN"||profile.value("create_wallet")!=true||!first->findChildren<QWizard*>().isEmpty())return 18;
  if(!quiet())return 22;
  for(int i=0;i<40;++i){app.processEvents();QThread::msleep(5);}delete first;app.processEvents();
  // Only this run's own profile folder (unique PGN-TEST name) is removed, so the next part starts fresh.
  if(!configuration.startsWith(QDir::cleanPath(userData))||!QDir(configuration).removeRecursively())return 19;
 }
 // A suggestion that cannot be used (here: inside the application folder) leaves the same usable
 // page with its reason, and nothing is created.
 qputenv("APPDATA",QFile::encodeName(root));qputenv("XDG_DATA_HOME",QFile::encodeName(root));qputenv("PGN_HORIZON_HOME",QFile::encodeName(root));
 auto* view=pgn::ui::createWalletCoreView(root,{},true);int called=0;pgn::ui::bindWalletStartupAttention(view,[&called](QString){++called;});view->setStyleSheet("QWidget{background:#010b10;color:#c9eee7;}"+HorizonWorkspaceControlStyle());view->resize(850,650);view->show();app.processEvents();
 auto* pages=view->findChild<QStackedWidget*>("pgn-wallet-pages");auto* create=view->findChild<QPushButton*>("pgn-wallet-create-initial");auto* open=view->findChild<QPushButton*>("pgn-wallet-open-core");
 auto* coreSettings=view->findChild<QToolButton*>("pgn-wallet-core-disclosure");
 {QElapsedTimer refused;refused.start();auto* status=view->findChild<QLabel*>("pgn-wallet-management-status");
  while(!(status&&status->text().contains("outside the Horizon application folder")&&create&&create->isEnabled())&&refused.elapsed()<8000){app.processEvents();QThread::msleep(5);}
  if(!status||!status->text().contains("outside the Horizon application folder"))return 20;}
 if(called!=1)return 23; // Now the user must act: the Wallet tab is opened once, with the reason.
 if(!view->property("pgn_wallet_setup_required").toBool()||!pages||pages->currentIndex()!=1||!coreSettings||!coreSettings->isChecked()||!create||!open||!create->isVisible()||!create->isEnabled()||!open->isVisible()||!open->isEnabled()||!view->findChildren<QWizard*>().isEmpty())return 6;
 if(QFileInfo::exists(data)||QFileInfo::exists(root+"/data")||QFileInfo::exists(configuration))return 7;
 if(argc>1){QDir().mkpath(QString::fromLocal8Bit(argv[1]));QPixmap image(view->size());view->render(&image);if(!image.save(QDir(QString::fromLocal8Bit(argv[1])).filePath("wallet-first-run-management.png")))return 9;}
 // An invalid request returns to the same usable management page; verification
 // must not launch the inert Core or create data/configuration as a side effect.
 view->findChild<QLineEdit*>("pgn-wallet-data-directory")->setText(data);view->findChild<QLineEdit*>("pgn-wallet-name")->setText("invalid/name");create->click();
 QElapsedTimer wait;wait.start();while(!create->isEnabled()&&wait.elapsed()<4000){app.processEvents();QThread::msleep(5);}
 auto* message=view->findChild<QLabel*>("pgn-wallet-management-status");if(!create->isEnabled()||!message||!message->text().contains("letters")||!view->findChildren<QWizard*>().isEmpty())return 10;
 // Backend/link refresh must preserve the actionable setup failure until retry.
 pgn::ui::WalletManagementPanel* panel=nullptr;
 for(auto* child:view->findChildren<QWidget*>())if(auto* candidate=dynamic_cast<pgn::ui::WalletManagementPanel*>(child))panel=candidate;
 pgn::wallet::CoreRuntime* runtime=nullptr;
 for(auto* child:view->children())if(auto* candidate=dynamic_cast<pgn::wallet::CoreRuntime*>(child))runtime=candidate;
 if(!panel||!runtime||panel->setupError().isEmpty())return 11;
 const auto expectedError=panel->setupError();
 runtime->walletManager()->invalidate();panel->refresh();
 if(message->text()!=expectedError)return 12;
 runtime->onStatus("Unconfigured runtime refreshed");
 bool visibleError=false;for(auto* label:view->findChildren<QLabel*>())if(label!=message&&label->isVisible()&&label->text()==expectedError)visibleError=true;
 if(!visibleError)return 13;
 // A new explicit attempt clears the old error, then reports its own result.
 create->click();if(!panel->setupError().isEmpty())return 14;
 wait.restart();while(!create->isEnabled()&&wait.elapsed()<4000){app.processEvents();QThread::msleep(5);}
 if(!create->isEnabled()||panel->setupError().isEmpty())return 15;
 const bool untouched=!QFileInfo::exists(data)&&!QFileInfo::exists(root+"/data")&&!QFileInfo::exists(configuration);delete view;
 if(!untouched)return 8;
 // Startup selection is read before a node is connected. Create and destroy each view before its queued setup can run.
 const QString genesis(64,'b');
 const auto preferenceDir=pgn::wallet::coreRuntimeDirectory(root,true);
 const auto preferenceFile=QDir(preferenceDir).filePath("wallet-view.json");
 if(!QDir().mkpath(preferenceDir))return 24;
 const auto mining=[](const QString&,const QJsonArray&,auto done){done({},"Offline mining fixture");};
 const auto startShowsMining=[&](bool previousDefault){
  std::unique_ptr<QWidget> wallet(pgn::ui::createWalletCoreView(root,{},true,mining,previousDefault));
  const auto* walletPages=wallet->findChild<QStackedWidget*>("pgn-wallet-pages");
  if(!walletPages||walletPages->currentIndex()!=0)return std::optional<bool>{};
  return std::optional<bool>{wallet->property("pgn_wallet_showing_mining").toBool()};
 };
 if(startShowsMining(true)!=true||startShowsMining(false)!=false)return 25;
 {
  std::unique_ptr<QWidget> wallet(pgn::ui::createWalletCoreView(root,{},true,mining,true));
  auto* selectCore=wallet->findChild<QPushButton*>("pgn-wallet-show-core");
  auto* selectMining=wallet->findChild<QPushButton*>("pgn-wallet-show-mining");
  pgn::wallet::CoreRuntime* local=nullptr;
  for(auto* child:wallet->children())if(auto* candidate=dynamic_cast<pgn::wallet::CoreRuntime*>(child))local=candidate;
  if(!selectCore||!selectMining||!local||!local->walletManager()->onDisplayedWalletClosed)return 28;
  selectCore->click();
  if(wallet->property("pgn_wallet_showing_mining").toBool())return 29;
  local->walletManager()->onDisplayedWalletClosed();
  if(!wallet->property("pgn_wallet_showing_mining").toBool()||!selectMining->isChecked())return 30;
 }
 pgn::wallet::WalletManager fake([](const QString& method,const QJsonArray&,const QString& name,pgn::wallet::WalletReply done){
  if(method=="listwallets")done(QJsonArray{"service","Savings"},{});
  else if(method=="listwalletdir")done(QJsonObject{{"wallets",QJsonArray{QJsonObject{{"name","service"}},QJsonObject{{"name","Savings"}}}}},{});
  else if(method=="getwalletinfo")done(QJsonObject{{"walletname",name},{"private_keys_enabled",true}},{});
  else done({},"No additional metadata in fixture");
 });
 fake.activate(genesis,"test",data,"service",preferenceFile);fake.setMain("Savings");
 if(fake.mainWallet()!=QString("Savings")||startShowsMining(true)!=false)return 26;
 fake.setMiningMain();
 if(!fake.isMiningMain()||startShowsMining(false)!=true)return 27;
 std::cout<<"PASS fresh startup, expanded Core setup on failure, and both saved main wallet providers selected before Core connection\n";
}
