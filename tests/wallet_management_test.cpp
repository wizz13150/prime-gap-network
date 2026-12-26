#include "wallet/wallet_manager.h"
#include "ui/wallet_management_panel.h"
#include "ui/render/horizon_workspace_style.h"
#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QTextEdit>
#include <QTableWidget>
#include <QDir>
#include <QElapsedTimer>
#include <QAction>
#include <QFile>
#include <QFileInfo>
#include <QLabel>
#include <QMessageBox>
#include <QPixmap>
#include <QPushButton>
#include <QSet>
#include <QShortcut>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <QToolButton>
#include <iostream>
#include <stdexcept>
#include <sqlite3.h>
using namespace pgn::wallet;
int main(int argc,char** argv){
 QApplication app(argc,argv);QTemporaryDir temp;if(!temp.isValid())return 2;
 int checks=0,calls=0,creates=0,outstanding=0;
 auto require=[&](bool ok){++checks;if(!ok)throw std::runtime_error("wallet management check "+std::to_string(checks));};
 const QString savings="Savings / # % é",watched="Wizz",receivingAddress="pgn1qwizzminingaddress0000000000000000000000000000000000000000000000";
 QSet<QString> loaded{"service",savings,watched},available=loaded,startup=loaded;
 available.insert("cold");
 qint64 balanceTime=1798153200;
 QString watchedBalance="352500000000";
 QString fail,unloadFailure;QString lastWallet;QJsonArray lastArgs,restoreArgs,unloadArgs;
 WalletTransport transport=[&](const QString& method,const QJsonArray& params,const QString& wallet,WalletReply done){
  ++calls;++outstanding;lastWallet=wallet;lastArgs=params;if(method=="restorewallet")restoreArgs=params;if(method=="createwallet")++creates;
  QTimer::singleShot(0,&app,[&,method,params,wallet,done=std::move(done)]{
   --outstanding;
   if(!fail.isEmpty()){auto error=fail;fail.clear();done({},error);return;}
   if(method=="listwallets"){QJsonArray rows;for(const auto& name:loaded)rows.append(name);done(rows,{});}
   else if(method=="listwalletdir"){QJsonArray rows;for(const auto& name:available)rows.append(QJsonObject{{"name",name}});done(QJsonObject{{"wallets",rows}},{});}
   else if(method=="getwalletinfo")done(QJsonObject{{"walletname",wallet},{"private_keys_enabled",wallet!=watched}},{});
   else if(method=="getbalances"){
    const QJsonObject amounts{{"_pgn_atomic",QJsonObject{{"trusted",wallet==watched?watchedBalance:QString("352500000000")},
                                         {"immature","1714285714286"},{"untrusted_pending","20000000000"}}}};
    done(QJsonObject{{"mine",amounts}},{});
   }else if(method=="listlabels"){
    if(params==QJsonArray{"receive"})done(QJsonArray{"public receive"},{});
    else done({},"Expected listlabels to request receiving addresses");
   }else if(method=="getaddressesbylabel"){
    if(params==QJsonArray{"public receive"})done(QJsonObject{
     {"pgn1qaaaaasendcontact",QJsonObject{{"purpose","send"}}},
     {receivingAddress,QJsonObject{{"purpose","receive"}}}},{});
    else done({},"Unknown fixture label");
   }else if(method=="listtransactions"){
    if(params==QJsonArray{"*",8})done(QJsonArray{
     QJsonObject{{"time",1798060000},{"category","receive"},{"confirmations",3},{"_pgn_atomic",QJsonObject{{"amount","352500000000"}}}},
     QJsonObject{{"time",1798059000},{"category","receive"},{"amount",42}},
     QJsonObject{{"time",1798058500},{"category","send"},{"confirmations",8},{"_pgn_atomic",QJsonObject{{"amount","-12500000000"}}}}},{});
    else done({},"Incorrect listtransactions argument list");
   }
   else if(method=="loadwallet"||method=="createwallet"){
    auto name=params[0].toString();if(loaded.contains(name)){done({},"Core RPC error (-35): Wallet is already loaded");return;}
    if(method=="createwallet"&&available.contains(name)){done({},"Wallet already exists");return;}
    available.insert(name);loaded.insert(name);
    if(params.at(method=="createwallet"?5:1).toBool())startup.insert(name);
    done(QJsonObject{{"name",name}},{});
   }else if(method=="restorewallet"){
    const auto name=params[0].toString();if(available.contains(name)){done({},"Core RPC error (-36): Failed to restore wallet. Database file exists");return;}
    available.insert(name);loaded.insert(name);if(params.at(2).toBool())startup.insert(name);done(QJsonObject{{"name",name}},{});
   }else if(method=="unloadwallet"){
    unloadArgs=params;
    if(!unloadFailure.isEmpty()){done({},unloadFailure);unloadFailure.clear();return;}
    const auto name=params.at(0).toString();
    if(!loaded.remove(name)){done({},"Core RPC error (-18): Wallet not loaded");return;}
    if(params.size()>1&&params.at(1).isBool()&&!params.at(1).toBool())startup.remove(name);
    done(QJsonObject{},{});
   }
   else if(method=="getdescriptorinfo"){const auto d=params[0].toString();if(d.contains("unknown")){done({},"Core RPC error (-5): Invalid address");return;}done(QJsonObject{{"descriptor",d+"#abcdefgh"},{"hasprivatekeys",false}},{});}
   else if(method=="importdescriptors"){QJsonArray rows;for(const auto& r:params[0].toArray())rows.append(QJsonObject{{"success",r.toObject().value("desc").toString().endsWith("#abcdefgh")&&r.toObject().value("timestamp").toInt(-1)==0}});done(rows,{});}
   else done({},"Unexpected RPC");
  });
 };
 auto wait=[&](WalletManager& manager){QElapsedTimer timer;timer.start();while((manager.busy()||manager.readingList()||outstanding)&&timer.elapsed()<3000){app.processEvents();QThread::msleep(1);}require(!manager.busy()&&!manager.readingList()&&!outstanding);};
 const auto directory=temp.filePath("PGNCore"),state=temp.filePath("view.json");QDir().mkpath(directory);
 WalletManager manager(transport);manager.setClock([&]{return balanceTime;});
 pgn::ui::WalletManagementPanel panel(&manager);manager.onChanged=[&]{panel.refresh();};panel.present("test",directory,true);manager.activate(QString(64,'b'),"test",directory,"service",state);wait(manager);require(manager.wallets().size()==4&&manager.displayWallet()=="service");
 const auto walletRow=[](const WalletManager& source,const QString& name){
  for(const auto& item:source.wallets())if(item.toObject().value("name")==name)return item.toObject();
  return QJsonObject{};
 };
 const auto firstBalance=walletRow(manager,watched);
 const auto activity=firstBalance.value("transactions").toArray();
 require(firstBalance.value("pending")=="20000000000"&&firstBalance.value("balanceAsOf").toInteger()==balanceTime);
 require(activity.size()==2&&activity.first().toObject().value("category")=="receive"&&activity.last().toObject().value("atoms")=="-12500000000");
 require(firstBalance.value("lastOperation").toInteger()==1798060000);
 require(firstBalance.value("balanceHistory").toArray().size()==1);
 balanceTime+=60;watchedBalance="360000000000";
 manager.refresh();wait(manager);
 const auto history=walletRow(manager,watched).value("balanceHistory").toArray();
 require(history.size()==2&&history.first().toObject().value("atoms")=="352500000000"&&history.last().toObject().value("atoms")==watchedBalance);
 require(walletRpcPath("Savings / # % é")=="/wallet/Savings%20%2F%20%23%20%25%20%C3%A9");
 require(QUrl::fromEncoded(("http://127.0.0.1:12345"+walletRpcPath("x/#%?é")).toUtf8()).toEncoded().endsWith("/wallet/x%2F%23%25%3F%C3%A9"));
 const auto originalCalls=calls;manager.unload("service");require(calls==originalCalls&&!manager.message().isEmpty());
 const auto displayGeneration=manager.displayGeneration();require(manager.holdDisplayOperation());manager.select("Savings / # % é");require(calls==originalCalls&&manager.displayWallet()=="service"&&manager.busy());manager.finishDisplayOperation(displayGeneration);require(!manager.busy());
 manager.select("Savings / # % é");manager.select("cold");wait(manager);require(manager.displayWallet()=="Savings / # % é"&&manager.serviceWallet()=="service");require(QFileInfo::exists(state));
 auto* list=panel.findChild<QTableWidget*>("pgn-wallet-selector");require(list&&list->rowCount()==4&&list->columnCount()==7);
 const auto rowOf=[list](const QString& name){
  for(int row=0;row<list->rowCount();++row){
   const auto* item=list->item(row,1);
   if(item&&(item->data(Qt::UserRole).toString()==name||item->text()==name))return row;
  }
  return -1;
 };
 const auto choose=[&](const QString& name){const auto row=rowOf(name);require(row>=0);list->setCurrentCell(row,1);};
 require(list->item(rowOf("service"),4)->text()=="Open"&&list->item(rowOf("cold"),4)->text()=="Closed");
 require(list->item(rowOf(watched),3)->text()=="Read only"&&list->item(rowOf("cold"),2)->text()==QString::fromUtf8("—"));
 require(list->item(rowOf(watched),5)->text()!=QString::fromUtf8("—")&&list->item(rowOf(watched),6)->text()=="Never");
 require(list->item(rowOf(watched),2)->textAlignment()&Qt::AlignRight);
 auto* close=panel.findChild<QPushButton*>("pgn-wallet-close");auto* remove=panel.findChild<QPushButton*>("pgn-wallet-remove");
 auto* main=panel.findChild<QPushButton*>("pgn-wallet-set-main");
 auto* closeReason=panel.findChild<QLabel*>("pgn-wallet-close-reason");auto* removeReason=panel.findChild<QLabel*>("pgn-wallet-remove-reason");
 require(close&&remove&&main&&closeReason&&removeReason);
 {QString asked;auto* save=panel.findChild<QPushButton*>("pgn-wallet-manage-back-up");require(save&&save->isHidden());panel.onBackup=[&](const QString& name){asked=name;};list->selectRow(rowOf("cold"));require(!save->isHidden()&&!save->isEnabled());list->selectRow(rowOf("service"));save->click();require(asked=="service");}
 panel.setDefaultMiningMain(true);panel.setMiningWalletPresent(true);
 panel.setMiningWalletDetails(receivingAddress,true,352500000000LL,1714285714286LL);
 require(list->rowCount()==5&&list->item(rowOf("Mining wallet"),3)->text()=="Mining"&&list->item(rowOf("Mining wallet"),0)->text()==QStringLiteral("★"));
 choose("Mining wallet");require(!close->isEnabled()&&!remove->isEnabled()&&!closeReason->text().isEmpty()&&!removeReason->text().isEmpty());
 auto* address=panel.findChild<QTextEdit*>("pgn-wallet-detail-address");auto* copy=panel.findChild<QPushButton*>("pgn-wallet-copy-address");
 require(address&&address->toPlainText()==receivingAddress&&copy&&copy->isEnabled());copy->click();require(app.clipboard()->text()==receivingAddress);
 choose("service");require(!close->isEnabled()&&!remove->isEnabled()&&!closeReason->text().isEmpty()&&!removeReason->text().isEmpty());
 const auto count=calls;manager.create("../bad");manager.open("relative");manager.open(temp.filePath("missing"));require(calls==count);
 manager.create("Daily");manager.create("Daily");require(creates==1);require(lastArgs.size()==7&&lastArgs[5].toBool()&&!lastArgs[6].toBool());wait(manager);require(loaded.contains("Daily")&&startup.contains("Daily"));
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
  manager.onChanged=before;for(const auto* name:{"My-savings-2026","My-savings-2026-2"}){loaded.remove(name);available.remove(name);startup.remove(name);}manager.refresh();wait(manager);
 }
 fail="Backend unavailable";manager.select("cold");wait(manager);require(manager.displayWallet()=="Savings / # % é"&&manager.message()=="Backend unavailable");
 WalletManager reopened(transport);reopened.activate(QString(64,'b'),"test",directory,"service",state);wait(reopened);require(reopened.displayWallet()=="Savings / # % é");
 WalletManager wrongNetwork(transport);wrongNetwork.activate(QString(64,'c'),"main",directory,"service",state);wait(wrongNetwork);require(wrongNetwork.displayWallet()=="service");
 WalletManager missingService(transport);missingService.activate(QString(64,'b'),"test",directory,"missing-service",temp.filePath("missing-service.json"));wait(missingService);require(!missingService.isLoaded(missingService.serviceWallet()));missingService.select("Savings / # % é");wait(missingService);require(missingService.isLoaded(missingService.displayWallet())&&missingService.serviceWallet()=="missing-service");
 choose(savings);
 require(QMetaObject::invokeMethod(list,"cellClicked",Qt::DirectConnection,Q_ARG(int,list->currentRow()),Q_ARG(int,0)));
 wait(manager);
 require(manager.mainWallet()==savings&&manager.displayWallet()==savings&&list->item(rowOf(savings),0)->text()==QStringLiteral("★"));
 require(list->item(rowOf("Mining wallet"),0)->text()==QStringLiteral("☆"));
 manager.select(watched);wait(manager);require(manager.displayWallet()==watched&&manager.mainWallet()==savings);
 {
  WalletManager restarted(transport);restarted.activate(QString(64,'b'),"test",directory,"service",state);wait(restarted);
  require(restarted.mainWallet()==savings&&restarted.displayWallet()==savings);
  // On a busy computer a question of the opening stays without an answer (Alex, 26 Dec 2026: "PGN" shown, not his main wallet).
  for(const auto* silent:{"listwallets","getwalletinfo"})for(const bool chosen:{false,true}){
   int silences=1;
   WalletManager slow([&](const QString& method,const QJsonArray& params,const QString& wallet,WalletReply done){
    if(method==silent&&silences){--silences;QTimer::singleShot(0,&app,[done=std::move(done)]{done({},"Core did not answer in time");});return;}
    transport(method,params,wallet,std::move(done));});
   slow.activate(QString(64,'b'),"test",directory,"service",state);wait(slow);
   require(slow.mainWallet()==savings&&slow.displayWallet()=="service");
   if(chosen){slow.refresh();wait(slow);slow.select(watched);wait(slow);}
   QElapsedTimer patience;patience.start();
   while(patience.elapsed()<2600)app.processEvents(QEventLoop::AllEvents,20);
   wait(slow);
   require(slow.displayWallet()==(chosen?watched:savings));
  }
  {
   // Two silences, then a choice by hand: no later list takes the choice back.
   QStringList silent{"getwalletinfo"};
   WalletManager slow([&](const QString& method,const QJsonArray& params,const QString& wallet,WalletReply done){
    if(silent.removeOne(method)){QTimer::singleShot(0,&app,[done=std::move(done)]{done({},"Core did not answer in time");});return;}
    transport(method,params,wallet,std::move(done));});
   slow.activate(QString(64,'b'),"test",directory,"service",state);wait(slow);
   silent={"listwallets"};
   QElapsedTimer patience;patience.start();
   while((!silent.isEmpty()||slow.busy())&&patience.elapsed()<3000)app.processEvents(QEventLoop::AllEvents,20);
   require(silent.isEmpty()&&slow.displayWallet()=="service");
   slow.select(watched);wait(slow);slow.refresh();wait(slow);
   require(slow.displayWallet()==watched);
  }
  {
   // Core opens the main wallet long after its answer was given up.
   loaded.remove(savings);int asked=0;
   WalletManager slow([&](const QString& method,const QJsonArray& params,const QString& wallet,WalletReply done){
    if(method=="loadwallet"){++asked;QTimer::singleShot(0,&app,[done=std::move(done)]{done({},"Core did not answer in time");});
     QTimer::singleShot(3500,&app,[&]{loaded.insert(savings);});return;}
    transport(method,params,wallet,std::move(done));});
   slow.activate(QString(64,'b'),"test",directory,"service",state);wait(slow);
   QElapsedTimer patience;patience.start();
   while(slow.displayWallet()!=savings&&patience.elapsed()<9000)app.processEvents(QEventLoop::AllEvents,20);
   wait(slow);
   require(asked==1&&slow.displayWallet()==savings);
  }
  WalletManager otherGenesis(transport);otherGenesis.activate(QString(64,'c'),"main",directory,"service",state);wait(otherGenesis);
  require(!otherGenesis.mainWallet()&&!otherGenesis.isMiningMain()&&otherGenesis.displayWallet()=="service");
 }
 int fallbacks=0;manager.onDisplayedWalletClosed=[&]{++fallbacks;};
 choose(watched);require(address->toPlainText()==receivingAddress);
 {
  int shown=0;panel.onShowCoreWallet=[&]{++shown;};
  require(QMetaObject::invokeMethod(list,"cellDoubleClicked",Qt::DirectConnection,Q_ARG(int,list->currentRow()),Q_ARG(int,1)));
  require(shown==1);
  for(auto* shortcut:list->findChildren<QShortcut*>())if(shortcut->key()==QKeySequence(Qt::Key_Return)){
   require(QMetaObject::invokeMethod(shortcut,"activated",Qt::DirectConnection));
   break;
  }
  require(shown==2);
  panel.onShowCoreWallet={};
 }
 require(manager.displayWallet()==watched&&close->isEnabled()&&closeReason->text().isEmpty());
 unloadFailure="Core is busy with this wallet";close->click();wait(manager);
 require(loaded.contains(watched)&&manager.displayWallet()==watched&&fallbacks==0);
 close->click();wait(manager);
 require(!loaded.contains(watched)&&!startup.contains(watched)&&available.contains(watched));
 require(unloadArgs==QJsonArray{watched,false}&&fallbacks==1&&manager.displayWallet()==savings);
 require(list->item(rowOf(watched),4)->text()=="Closed");
 const auto closed=walletRow(manager,watched);
 require(!closed.contains("available")&&!closed.contains("pending")&&closed.value("lastKnownAvailableAtoms")==watchedBalance);
 require(closed.value("balanceAsOf").toInteger()==balanceTime&&closed.value("transactions").toArray().size()==2);
 {
  WalletManager restarted(transport);restarted.activate(QString(64,'b'),"test",directory,"service",state);wait(restarted);
  require(walletRow(restarted,watched).value("lastKnownAvailableAtoms")==watchedBalance);
  WalletManager otherGenesis(transport);otherGenesis.activate(QString(64,'c'),"test",directory,"service",state);wait(otherGenesis);
  require(!walletRow(otherGenesis,watched).contains("lastKnownAvailableAtoms"));
 }
 choose(watched);auto* openWallet=panel.findChild<QPushButton*>("pgn-wallet-load");
 require(openWallet&&openWallet->isEnabled());openWallet->click();wait(manager);
 require(loaded.contains(watched)&&startup.contains(watched));
 const auto external=temp.filePath("External wallet #1");QDir().mkpath(external);
 const auto externalName=QDir::fromNativeSeparators(QFileInfo(external).canonicalFilePath());
 const auto sentinel=QDir(external).filePath("untouched.fixture");
 {QFile marker(sentinel);require(marker.open(QIODevice::WriteOnly)&&marker.write("synthetic sentinel")==18);}
 const QFileInfo metadata(sentinel);
 const auto size=metadata.size();const auto modified=metadata.lastModified();
 const auto entries=QDir(external).entryList(QDir::AllEntries|QDir::NoDotAndDotDot|QDir::Hidden);
 manager.open(external);wait(manager);require(loaded.contains(externalName)&&startup.contains(externalName));
 const auto rowForPath=[&]{for(int i=0;i<list->rowCount();++i)if(list->item(i,1)->data(Qt::UserRole).toString()==externalName)return i;return -1;};
 require(rowForPath()>=0);list->setCurrentCell(rowForPath(),1);remove->click();
 auto* confirmation=panel.findChild<QMessageBox*>("pgn-wallet-remove-confirmation");
 require(confirmation&&(confirmation->text()+confirmation->informativeText()).contains(QDir::toNativeSeparators(externalName)));
 require((confirmation->text()+confirmation->informativeText()).contains("deleted",Qt::CaseInsensitive));
 auto* confirm=confirmation->findChild<QPushButton*>("pgn-wallet-confirm-remove");
 require(confirm);confirm->click();wait(manager);
 require(!loaded.contains(externalName)&&!startup.contains(externalName)&&rowForPath()<0);
 const QFileInfo after(sentinel);
 require(after.isFile()&&after.size()==size&&after.lastModified()==modified&&QDir(external).entryList(QDir::AllEntries|QDir::NoDotAndDotDot|QDir::Hidden)==entries);
 loaded=startup;
 {
  WalletManager restarted(transport);restarted.activate(QString(64,'b'),"test",directory,"service",state);wait(restarted);
  bool listed=false;for(const auto& row:restarted.wallets())listed|=row.toObject().value("name")==externalName;
  require(!listed&&!loaded.contains(externalName));
 }
 manager.open(external);wait(manager);require(loaded.contains(externalName)&&rowForPath()>=0);
 choose("Mining wallet");main->click();wait(manager);
 {
  WalletManager restarted(transport);restarted.setPreferencesContext(QString(64,'b'),state);
  require(restarted.isMiningMain()&&!restarted.mainWallet());
 }
 manager.refresh();manager.invalidate();app.processEvents();require(!manager.ready()&&manager.wallets().isEmpty());manager.activate(QString(64,'b'),"test",directory,"service",state);wait(manager);
 {
  // Core lists the wallets before the service wallet is loaded; the list asked
  // for again while Core is busy must still be read, and show it loaded.
  loaded.remove("service");
  WalletManager early(transport);pgn::ui::WalletManagementPanel shown(&early);early.onChanged=[&]{shown.refresh();};
  early.setWalletDirectory(temp.filePath("Wallets/1042aed3"));
  early.activate(QString(64,'b'),"test",directory,"service",temp.filePath("early.json"));
  wait(early);
  require(!early.isLoaded("service"));
  const auto generation=early.displayGeneration();const auto before=calls;
  require(early.holdDisplayOperation());loaded.insert("service");early.refresh();require(calls==before);
  early.finishDisplayOperation(generation);require(early.busy());wait(early);
  require(early.isLoaded("service"));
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
 auto* details=panel.findChild<QWidget*>("pgn-wallet-detail");
 auto* disclosure=panel.findChild<QToolButton*>("pgn-wallet-core-disclosure");
 auto* another=panel.findChild<QToolButton*>("pgn-wallet-open");
 auto* refresh=panel.findChild<QPushButton*>("pgn-wallet-list-refresh");
 require(details&&disclosure&&!disclosure->isChecked()&&another&&refresh&&!refresh->icon().isNull());
 panel.resize(1100,900);panel.show();app.processEvents();
 require(details->y()>list->y()&&refresh->x()>another->x());
 panel.resize(1600,900);app.processEvents();
 require(details->x()>list->x()&&refresh->height()==22);
 refresh->click();wait(manager);
 panel.hide();
 if(argc>1){QDir().mkpath(QString::fromLocal8Bit(argv[1]));app.setStyleSheet("QMainWindow,QWidget{background:#010b10;color:#c9eee7;}"+HorizonWorkspaceControlStyle());for(const auto size:{QSize(580,440),QSize(1100,460)}){panel.resize(size);panel.show();app.processEvents();require(panel.rect().contains(QRect(panel.findChild<QPushButton*>("pgn-wallet-close")->mapTo(&panel,QPoint{}),panel.findChild<QPushButton*>("pgn-wallet-close")->size())));QPixmap image(panel.size());panel.render(&image);require(image.save(QDir(QString::fromLocal8Bit(argv[1])).filePath(QString("wallet-management-%1.png").arg(size.width()))));}}
 std::cout<<"PASS "<<checks<<" multiwallet checks: fake Core, single inventory, metadata, main persistence, genesis isolation, close fallback, removal/reopen, protected reasons and untouched files\n";
}
