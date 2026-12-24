#include "wallet/wallet_manager.h"
#include "ui/wallet_management_panel.h"
#include "ui/render/horizon_workspace_style.h"
#include <QApplication>
#include <QTableWidget>
#include <QDir>
#include <QElapsedTimer>
#include <QAction>
#include <QFile>
#include <QLabel>
#include <QPixmap>
#include <QPushButton>
#include <QSet>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <iostream>
#include <sqlite3.h>
#include <stdexcept>
using namespace pgn::wallet;
int main(int argc,char** argv){
 QApplication app(argc,argv);QTemporaryDir temp;if(!temp.isValid())return 2;int checks=0,calls=0,creates=0;auto require=[&](bool ok){++checks;if(!ok)throw std::runtime_error("wallet management check "+std::to_string(checks));};
 QSet<QString> loaded{"service","Savings / # % é"},available=loaded;available.insert("cold");QString fail;QString lastWallet;QJsonArray lastArgs,restoreArgs;
 WalletTransport transport=[&](const QString& method,const QJsonArray& params,const QString& wallet,WalletReply done){
  ++calls;lastWallet=wallet;lastArgs=params;if(method=="restorewallet")restoreArgs=params;if(method=="createwallet")++creates;
  QTimer::singleShot(0,&app,[&,method,params,wallet,done=std::move(done)]{
   if(!fail.isEmpty()){auto error=fail;fail.clear();done({},error);return;}
   if(method=="listwallets"){QJsonArray rows;for(const auto& name:loaded)rows.append(name);done(rows,{});}
   else if(method=="listwalletdir"){QJsonArray rows;for(const auto& name:available)rows.append(QJsonObject{{"name",name}});done(QJsonObject{{"wallets",rows}},{});}
   else if(method=="getwalletinfo")done(QJsonObject{{"walletname",wallet}},{});
   else if(method=="loadwallet"||method=="createwallet"){
    auto name=params[0].toString();if(loaded.contains(name)){done({},"Core RPC error (-35): Wallet is already loaded");return;}
    if(method=="createwallet"&&available.contains(name)){done({},"Wallet already exists");return;}
    available.insert(name);loaded.insert(name);done(QJsonObject{{"name",name}},{});
   }else if(method=="restorewallet"){
    const auto name=params[0].toString();if(available.contains(name)){done({},"Core RPC error (-36): Failed to restore wallet. Database file exists");return;}
    available.insert(name);loaded.insert(name);done(QJsonObject{{"name",name}},{});
   }else if(method=="unloadwallet"){loaded.remove(params[0].toString());done(QJsonObject{},{});}
   else if(method=="getdescriptorinfo"){const auto d=params[0].toString();if(d.contains("unknown")){done({},"Core RPC error (-5): Invalid address");return;}done(QJsonObject{{"descriptor",d+"#abcdefgh"},{"hasprivatekeys",false}},{});}
   else if(method=="importdescriptors"){QJsonArray rows;for(const auto& r:params[0].toArray())rows.append(QJsonObject{{"success",r.toObject().value("desc").toString().endsWith("#abcdefgh")&&r.toObject().value("timestamp").toInt(-1)==0}});done(rows,{});}
   else done({},"Unexpected RPC");
  });
 };
 auto wait=[&](WalletManager& manager){QElapsedTimer timer;timer.start();while(manager.busy()&&timer.elapsed()<3000){app.processEvents();QThread::msleep(1);}require(!manager.busy());};
 const auto directory=temp.filePath("PGNCore"),state=temp.filePath("view.json");QDir().mkpath(directory);
 WalletManager manager(transport);pgn::ui::WalletManagementPanel panel(&manager);manager.onChanged=[&]{panel.refresh();};panel.present("test",directory,true);manager.activate(QString(64,'b'),"test",directory,"service",state);wait(manager);require(manager.wallets().size()==3&&manager.displayWallet()=="service");
 require(walletRpcPath("Savings / # % é")=="/wallet/Savings%20%2F%20%23%20%25%20%C3%A9");
 require(QUrl::fromEncoded(("http://127.0.0.1:12345"+walletRpcPath("x/#%?é")).toUtf8()).toEncoded().endsWith("/wallet/x%2F%23%25%3F%C3%A9"));
 const auto originalCalls=calls;manager.unload("service");require(calls==originalCalls&&!manager.message().isEmpty());
 const auto displayGeneration=manager.displayGeneration();require(manager.holdDisplayOperation());manager.select("Savings / # % é");require(calls==originalCalls&&manager.displayWallet()=="service"&&manager.busy());manager.finishDisplayOperation(displayGeneration);require(!manager.busy());
 manager.select("Savings / # % é");manager.select("cold");wait(manager);require(manager.displayWallet()=="Savings / # % é"&&manager.serviceWallet()=="service");require(QFileInfo::exists(state));
 auto* list=panel.findChild<QTableWidget*>("pgn-wallet-selector");require(list&&list->rowCount()==3);const auto rowOf=[list](const QString& name){for(int i=0;i<list->rowCount();++i)if(list->item(i,0)->data(Qt::UserRole).toString()==name)return i;return -1;};
 require(list->item(rowOf("service"),1)->text()=="Open"&&list->item(rowOf("service"),2)->text()=="Mining and audits"&&list->item(rowOf("cold"),1)->text()=="Closed"&&list->item(rowOf("Savings / # % é"),2)->text()=="Shown in Wallet");
 {QString asked;auto* save=panel.findChild<QPushButton*>("pgn-wallet-manage-back-up");require(save&&save->isHidden());panel.onBackup=[&](const QString& name){asked=name;};list->selectRow(rowOf("cold"));require(!save->isHidden()&&!save->isEnabled());list->selectRow(rowOf("service"));save->click();require(asked=="service");}
 {auto* note=panel.findChild<QLabel*>("pgn-wallet-manage-mining");require(note&&note->isHidden());panel.setMiningWalletPresent(true);require(!note->isHidden()&&note->text().contains("No backup made here contains it"));}
 list->selectRow(rowOf("service"));require(!panel.findChild<QPushButton*>("pgn-wallet-close")->isEnabled());
 const auto count=calls;manager.create("../bad");manager.open("relative");manager.open(temp.filePath("missing"));require(calls==count);
 manager.create("Daily");manager.create("Daily");require(creates==1);require(lastArgs.size()==7&&lastArgs[5].toBool()&&!lastArgs[6].toBool());wait(manager);require(loaded.contains("Daily"));
 manager.load("Daily");require(manager.message().contains("already loaded"));
 manager.load("cold");wait(manager);require(loaded.contains("cold"));
 {
  // Restoring: the menu a person uses, a file that is no wallet, a name already here, then a good one.
  auto* restore=panel.findChild<QAction*>("pgn-wallet-restore");require(restore);
  const auto backup=temp.filePath("My savings (2026).dat"),note=temp.filePath("holiday.dat"),cut=temp.filePath("cut.dat");
  {sqlite3* database{};require(sqlite3_open(backup.toUtf8().constData(),&database)==SQLITE_OK);
   sqlite3_exec(database,"CREATE TABLE main(key BLOB PRIMARY KEY NOT NULL,value BLOB NOT NULL);WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i+1 FROM n WHERE i<2000) INSERT INTO main SELECT i,randomblob(200) FROM n",nullptr,nullptr,nullptr);sqlite3_close(database);
   require(QFile::copy(backup,cut));QFile half(cut);require(half.open(QIODevice::ReadWrite)&&half.resize(half.size()/2));}
  {QFile bad(note);require(bad.open(QIODevice::WriteOnly)&&bad.write("not a wallet at all")==19);}
  QString chosen,given,suggested;panel.chooseBackup=[&]{return chosen;};panel.nameRestored=[&](const QString& name){suggested=name;return given.isNull()?name:given;};
  auto asked=calls;restore->trigger();require(calls==asked); // no file chosen
  chosen=note;restore->trigger();require(calls==asked&&manager.message().contains("not a PGN Core wallet backup"));
  chosen=temp.filePath("gone.dat");restore->trigger();require(calls==asked&&manager.message().contains("can't be read"));
  chosen=backup;given="COLD";restore->trigger();require(calls==asked&&manager.message().contains("already here"));
  given=QString("");restore->trigger();require(calls==asked);
  given=QString();chosen=cut;restore->trigger();wait(manager);require(calls==asked&&manager.message().contains("damaged or incomplete")&&QFile::exists(cut));
  // The file of a wallet that Core has open, then a database that is no wallet.
  sqlite3* held{};require(sqlite3_open(backup.toUtf8().constData(),&held)==SQLITE_OK&&sqlite3_exec(held,"BEGIN EXCLUSIVE",nullptr,nullptr,nullptr)==SQLITE_OK);
  chosen=backup;restore->trigger();wait(manager);require(calls==asked&&manager.message().contains("in use")&&!manager.message().contains("damaged"));
  sqlite3_exec(held,"ROLLBACK",nullptr,nullptr,nullptr);sqlite3_close(held);
  const auto other=temp.filePath("photos.dat");require(sqlite3_open(other.toUtf8().constData(),&held)==SQLITE_OK&&sqlite3_exec(held,"CREATE TABLE photo(id)",nullptr,nullptr,nullptr)==SQLITE_OK);sqlite3_close(held);
  chosen=other;restore->trigger();wait(manager);require(calls==asked&&manager.message().contains("not a PGN Core wallet backup"));
  chosen=backup;
  QStringList seen;const auto before=manager.onChanged;manager.onChanged=[&]{seen.append(manager.message());before();};
  restore->trigger();require(suggested=="My-savings-2026");wait(manager);
  require(restoreArgs.size()==3&&restoreArgs[1].toString().endsWith("My savings (2026).dat")&&restoreArgs[2].toBool());require(loaded.contains("My-savings-2026")&&manager.message().contains("is restored from its backup")&&QFile::exists(backup));
  restore->trigger();require(suggested=="My-savings-2026-2");wait(manager);
  fail="Core RPC error (-4): Wallet file verification failed";given="again";restore->trigger();wait(manager);require(!loaded.contains("again")&&seen.join(' ').contains("Nothing was restored. Core RPC error (-4)"));
  manager.onChanged=before;loaded.remove("My-savings-2026");available.remove("My-savings-2026");loaded.remove("My-savings-2026-2");available.remove("My-savings-2026-2");manager.refresh();wait(manager);
 }
 fail="Backend unavailable";manager.select("cold");wait(manager);require(manager.displayWallet()=="Savings / # % é"&&manager.message()=="Backend unavailable");
 WalletManager reopened(transport);reopened.activate(QString(64,'b'),"test",directory,"service",state);wait(reopened);require(reopened.displayWallet()=="Savings / # % é");
 WalletManager wrongNetwork(transport);wrongNetwork.activate(QString(64,'c'),"main",directory,"service",state);wait(wrongNetwork);require(wrongNetwork.displayWallet()=="service");
 WalletManager missingService(transport);missingService.activate(QString(64,'b'),"test",directory,"missing-service",temp.filePath("missing-service.json"));wait(missingService);require(!missingService.isLoaded(missingService.serviceWallet()));missingService.select("Savings / # % é");wait(missingService);require(missingService.isLoaded(missingService.displayWallet())&&missingService.serviceWallet()=="missing-service");
 const auto external=temp.filePath("External wallet #1");QDir().mkpath(external);manager.open(external);wait(manager);require(loaded.contains(QDir::fromNativeSeparators(QFileInfo(external).canonicalFilePath())));
 manager.unload(manager.displayWallet());require(manager.message().contains("Select another"));manager.select("service");wait(manager);manager.unload("Savings / # % é");require(!lastArgs[1].toBool());wait(manager);require(!loaded.contains("Savings / # % é")&&available.contains("Savings / # % é"));
 manager.refresh();manager.invalidate();app.processEvents();require(!manager.ready()&&manager.wallets().isEmpty());manager.activate(QString(64,'b'),"test",directory,"service",state);wait(manager);
 {
  // Core lists the wallets before the service wallet is loaded; the list asked
  // for again while Core is busy must still be read, and show it loaded.
  loaded.remove("service");
  WalletManager early(transport);pgn::ui::WalletManagementPanel shown(&early);early.onChanged=[&]{shown.refresh();};
  early.setWalletDirectory(temp.filePath("Wallets/1042aed3"));
  early.activate(QString(64,'b'),"test",directory,"service",temp.filePath("early.json"));
  wait(early);
  auto* service=shown.findChild<QLabel*>("pgn-wallet-service-binding");
  require(service&&!early.isLoaded("service")&&service->text().contains("Not loaded"));
  const auto generation=early.displayGeneration();const auto before=calls;
  require(early.holdDisplayOperation());loaded.insert("service");early.refresh();require(calls==before);
  early.finishDisplayOperation(generation);require(early.busy());wait(early);
  require(early.isLoaded("service")&&!service->text().contains("Not loaded"));
  require(early.walletDirectory()==QDir::cleanPath(temp.filePath("Wallets/1042aed3"))&&early.networkDirectory()==QDir(directory).filePath("testnet"));
  shown.present("test",directory,true,false,{},{},false,early.walletDirectory());
  const auto location=shown.findChild<QLabel*>("pgn-wallet-core-location")->text();
  require(location.contains("Wallet folder: "+QDir::toNativeSeparators(early.walletDirectory()))&&!location.contains("testnet"));
  shown.present("test",directory,true);
  require(shown.findChild<QLabel*>("pgn-wallet-core-location")->text().contains("Default wallet folder: "+QDir::toNativeSeparators(QDir(directory).filePath("testnet/wallets"))));
 }
 {
  // Task WA: a read-only wallet watching public addresses. createwallet with private keys disabled and blank,
  // one getdescriptorinfo per address (Core adds the checksum), then importdescriptors from height 0.
  QStringList methods;QList<QJsonArray> args;QStringList wallets;
  WalletTransport spy=[&](const QString& method,const QJsonArray& params,const QString& wallet,WalletReply done){methods.append(method);args.append(params);wallets.append(wallet);transport(method,params,wallet,std::move(done));};
  WalletManager watcher(spy);watcher.activate(QString(64,'b'),"test",directory,"service",temp.filePath("watch.json"));wait(watcher);
  methods.clear();args.clear();wallets.clear();
  watcher.watch("../bad",{"pgn1qwizzminingaddress000"});watcher.watch("WIZZ-watch",{});watcher.watch("WIZZ-watch",{"not an address!"});require(methods.isEmpty()&&!watcher.busy());
  watcher.watch("WIZZ-watch",{" pgn1qwizzminingaddress000 ","","pgn1qwizzauditaddress0000","pgn1qwizzminingaddress000"});wait(watcher);
  require(methods.size()>=4&&methods[0]=="createwallet"&&methods[1]=="getdescriptorinfo"&&methods[2]=="getdescriptorinfo"&&methods[3]=="importdescriptors");
  require(args[0].size()==7&&args[0][0].toString()=="WIZZ-watch"&&args[0][1].toBool()&&args[0][2].toBool()&&args[0][5].toBool()&&!args[0][6].toBool());
  require(wallets[1].isNull()&&args[1][0].toString()=="addr(pgn1qwizzminingaddress000)"&&args[2][0].toString()=="addr(pgn1qwizzauditaddress0000)");
  require(wallets[3]=="WIZZ-watch"&&args[3][0].toArray().size()==2&&args[3][0].toArray()[0].toObject().value("desc").toString()=="addr(pgn1qwizzminingaddress000)#abcdefgh");
  require(loaded.contains("WIZZ-watch")&&watcher.message().contains("watches 2 addresses")&&watcher.message().contains("cannot send"));
  methods.clear();watcher.watch("WIZZ-unknown",{"pgn1qunknownaddress00000"});wait(watcher);
  require(methods.size()>=2&&methods[0]=="createwallet"&&methods[1]=="getdescriptorinfo"&&!methods.contains("importdescriptors")&&watcher.message().contains("watches nothing yet"));
  methods.clear();fail="Core RPC error (-4): Wallet already exists";watcher.watch("WIZZ-other",{"pgn1qwizzminingaddress000"});wait(watcher);
  require(methods.size()==1&&watcher.message().contains("Nothing was watched"));
  auto* entry=panel.findChild<QAction*>("pgn-wallet-watch");require(entry&&entry->text().contains("read only"));
 }
 int cancelled=0;panel.onCancelChange=[&]{++cancelled;};panel.present("test",directory,true,true,temp.filePath("ScheduledCore"));require(panel.findChild<QLabel*>("pgn-wallet-core-location")->text().contains("ScheduledCore"));require(!panel.findChild<QPushButton*>("pgn-wallet-setup")->isEnabled()&&!panel.findChild<QPushButton*>("pgn-wallet-cancel-folder-change")->isHidden());panel.findChild<QPushButton*>("pgn-wallet-cancel-folder-change")->click();require(cancelled==1);panel.present("test",directory,true);require(panel.findChild<QPushButton*>("pgn-wallet-setup")->isEnabled()&&panel.findChild<QPushButton*>("pgn-wallet-cancel-folder-change")->isHidden());
 if(argc>1){QDir().mkpath(QString::fromLocal8Bit(argv[1]));app.setStyleSheet("QMainWindow,QWidget{background:#010b10;color:#c9eee7;}"+HorizonWorkspaceControlStyle());for(const auto size:{QSize(580,440),QSize(1100,460)}){panel.resize(size);panel.show();app.processEvents();require(panel.rect().contains(QRect(panel.findChild<QPushButton*>("pgn-wallet-close")->mapTo(&panel,QPoint{}),panel.findChild<QPushButton*>("pgn-wallet-close")->size())));QPixmap image(panel.size());panel.render(&image);require(image.save(QDir(QString::fromLocal8Bit(argv[1])).filePath(QString("wallet-management-%1.png").arg(size.width()))));}}
 std::cout<<"PASS "<<checks<<" multiwallet checks: real UI/fake RPC, encoded paths, persistent display, network isolation, create/load/open/unload, busy/double click, backend errors, service binding retained\n";
}
