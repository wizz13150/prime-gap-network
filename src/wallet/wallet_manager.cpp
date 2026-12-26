#include "wallet/wallet_manager.h"
#include "wallet/wallet_backup.h"
#include "wallet/exact_rpc_money.h"
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QJsonDocument>
#include <QList>
#include <QPointer>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QTimer>
#include <QtConcurrent/QtConcurrentRun>
#include <algorithm>
#include <memory>
#include <utility>

namespace pgn::wallet {
namespace {
constexpr auto PreferencesFormat = "PGN_WALLET_VIEW_V2";
constexpr qint64 PreferencesLimit = 1024 * 1024;
constexpr auto ServiceReason = "PGN Core uses this wallet for mining and audit services. It must stay open.";
constexpr int RecentActivityCount = 8;
constexpr int BalanceHistoryLimit = 32;

QJsonObject preferencesFrom(const QString& path)
{
 QFile file(path);
 if(path.isEmpty()||!file.open(QIODevice::ReadOnly)||file.size()>PreferencesLimit)return {};
 return QJsonDocument::fromJson(file.readAll()).object();
}

QSet<QString> preferenceNames(const QJsonValue& value)
{
 QSet<QString> result;
 for(const auto& item:value.toArray())if(item.isString())result.insert(item.toString());
 return result;
}

QString walletEndpoint(const QString& name)
{
 // A null string means node RPC; an empty, non-null name is Core's default wallet.
 return name.isNull()?QStringLiteral(""):name;
}

QJsonObject savedBalance(const QJsonObject& row)
{
 const auto time=row.value("balanceAsOf").toInteger();
 if(time<=0)return {};
 QJsonObject result{{"balanceAsOf",time}};
 for(const auto* field:{"lastKnownAvailableAtoms","lastKnownImmatureAtoms","lastKnownPendingAtoms"}){
  const auto atoms=row.value(field).toString();
  bool exact=false;
  const auto count=atoms.toLongLong(&exact);
  if(exact&&count>=0)result.insert(field,atoms);
 }
 return result.contains("lastKnownAvailableAtoms")?result:QJsonObject{};
}
}

void recordManagementWalletBalance(QJsonArray& history,qint64 observed,qint64 atoms)
{
 if(observed<=0||atoms<0)return;
 const auto last=history.isEmpty()?QJsonObject{}:history.last().toObject();
 const auto previousTime=last.value("time").toInteger();
 if(observed<previousTime)return;
 const auto amount=QString::number(atoms);
 const QJsonObject point{{"time",observed},{"atoms",amount}};
 const bool sameRun=history.size()>1&&last.value("atoms")==amount&&
                    history.at(history.size()-2).toObject().value("atoms")==amount;
 if(observed==previousTime||sameRun)history.replace(history.size()-1,point);
 else history.append(point);
 if(history.size()>BalanceHistoryLimit)history.removeFirst();
}

QJsonArray managementWalletActivity(const QJsonArray& rows)
{
 static const QSet<QString> categories{"send","receive","generate","immature","orphan"};
 QList<QJsonObject> activity;
 const auto count=std::min<qsizetype>(rows.size(),RecentActivityCount);
 for(qsizetype offset=0;offset<count;++offset){
  const auto tx=rows.at(rows.size()-1-offset).toObject();
  const auto time=tx.value("time").toInteger();
  const auto category=tx.value("category").toString();
  const auto amount=exactAtomicField(tx,"amount");
  if(time<=0||!categories.contains(category)||!amount)continue;
  QJsonObject entry{{"time",time},{"category",category},{"atoms",QString::number(*amount)}};
  if(const auto confirmations=tx.value("confirmations");confirmations.isDouble())
   entry.insert("confirmations",confirmations.toInt());
  activity.append(entry);
 }
 std::stable_sort(activity.begin(),activity.end(),[](const auto& a,const auto& b){
  return a.value("time").toInteger()>b.value("time").toInteger();
 });
 QJsonArray recent;
 for(const auto& entry:activity)recent.append(entry);
 return recent;
}

QString walletRpcPath(const QString& name){return "/wallet/"+QString::fromLatin1(QUrl::toPercentEncoding(name));}
QString validateNewWalletName(const QString& name){
 static const QRegularExpression pattern("^[A-Za-z0-9_-]{1,64}$");
 return pattern.match(name).hasMatch()?QString{}:QString("Use 1–64 letters, digits, underscores or hyphens. Paths are opened with Open wallet.");
}
WalletManager::WalletManager(WalletTransport transport,QObject* parent):QObject(parent),transport_(std::move(transport)),
 clock_(QDateTime::currentSecsSinceEpoch){}
QString WalletManager::walletDirectory()const{
 if(!walletDirectoryOverride_.isEmpty())return QDir::cleanPath(walletDirectoryOverride_);
 return QDir(dataDirectory_).filePath(chain_=="test"?"testnet/wallets":"wallets");
}
QString WalletManager::networkDirectory()const{
 return chain_=="test"?QDir(dataDirectory_).filePath("testnet"):dataDirectory_;
}
bool WalletManager::isLoaded(const QString& name)const{for(const auto& row:wallets_)if(row.toObject().value("name")==name&&row.toObject().value("loaded").toBool())return true;return false;}
bool WalletManager::hasWallet(const QString& name)const
{
 for(const auto& row:wallets_)if(row.toObject().value("name")==name)return true;
 return false;
}
QString WalletManager::pathForWallet(const QString& name)const
{
 const auto path=QDir::fromNativeSeparators(name);
 return QDir::cleanPath(QDir::isAbsolutePath(path)?path:QDir(walletDirectory()).filePath(path));
}
QString WalletManager::folderForWallet(const QString& name)const
{
 const QFileInfo entry(pathForWallet(name));
 return QDir::toNativeSeparators(entry.isFile()?entry.absolutePath():entry.absoluteFilePath());
}
void WalletManager::changed(const QString& message){
 message_=message;if(onChanged)onChanged();
 // A list asked for while Core was answering something else is read now:
 // a wallet loaded in the meantime must not stay shown as "Not loaded".
 if(refreshWanted_&&ready_&&!busy()&&!restoreDisplay_){refreshWanted_=false;refresh();}
}
void WalletManager::invalidate()
{
 notice_.clear();++epoch_;++displayGeneration_;++walletDetailsGeneration_;
 ready_=busy_=selecting_=displayOperation_=refreshWanted_=readingList_=restoreDisplay_=false;mainAfterOpen_.reset();
 wallets_={};
 changed("Connect the verified PGN Core to manage wallets.");
}
void WalletManager::activate(const QString& genesis,const QString& chain,const QString& directory,const QString& service,const QString& state){
 notice_.clear();++epoch_;++displayGeneration_;++walletDetailsGeneration_;
 genesis_=genesis;chain_=chain;dataDirectory_=QDir::cleanPath(directory);service_=display_=service;stateFile_=state;
 ready_=true;busy_=selecting_=displayOperation_=refreshWanted_=readingList_=false;
 wallets_={};startupUncertain_.clear();mainAfterOpen_.reset();readPreferences();
 restoreDisplay_=true;loadStartupMain_=true;startupUnanswered_=false;startupTries_=0;
 refresh();
}
bool WalletManager::begin(){
 if(!ready_){changed("A verified PGN Core connection is required.");return false;}
 if(busy())return false;
 busy_=true;changed("Waiting for PGN Core…");return true;
}
void WalletManager::refresh(){
 if(ready_&&busy()){refreshWanted_=true;return;}
 if(!ready_){begin();return;}
 readingList_=true;
 const auto detailsToken=++walletDetailsGeneration_;
 if(!begin())return;
 const auto token=epoch_;const QPointer<WalletManager> weak(this);
 const auto fail=[weak](const QString& reason){
  weak->busy_=weak->readingList_=false;
  if(weak->restoreDisplay_)weak->retryStartupDisplay();
  weak->notice_.clear();weak->changed(reason);
 };
 transport_("listwallets",{}, {},[weak,token,detailsToken,fail](QJsonValue loaded,QString error){
  if(!weak||weak->epoch_!=token)return;
  if(!error.isEmpty()||!loaded.isArray()||loaded.toArray().size()>1000){fail(error.isEmpty()?"Core returned an invalid wallet list.":error);return;}
  weak->transport_("listwalletdir",{}, {},[weak,token,detailsToken,fail,loaded=loaded.toArray()](QJsonValue available,QString error){
   if(!weak||weak->epoch_!=token)return;
   const auto object=available.toObject();
   if(!error.isEmpty()||!object.value("wallets").isArray()||object.value("wallets").toArray().size()>1000){
    fail(error.isEmpty()?"Core returned an invalid wallet directory.":error);return;
   }
   QSet<QString> active;
   for(const auto& value:loaded){
    if(!value.isString()||value.toString().size()>4096){fail("Core returned an invalid wallet name.");return;}
    active.insert(value.toString());
   }
   auto names=active|weak->closedExternal_;
   for(const auto& value:object.value("wallets").toArray()){
    const auto name=value.toObject().value("name");
    if(!name.isString()||name.toString().size()>4096){fail("Core returned an invalid available wallet.");return;}
    names.insert(name.toString());
   }
   for(auto cached=weak->balanceSnapshots_.begin();cached!=weak->balanceSnapshots_.end();){
    if(names.contains(cached.key()))++cached;
    else{cached=weak->balanceSnapshots_.erase(cached);weak->balancesChanged_=true;}
   }
   // A wallet opened outside Horizon must be visible while it is actually open.
   auto hidden=weak->removed_;
   hidden.subtract(active);
   names.subtract(hidden);
   auto sorted=names.values();std::sort(sorted.begin(),sorted.end());
   QJsonArray rows;
   QStringList open;
   for(const auto& name:sorted){
    const bool loaded=active.contains(name);
    auto row=loaded?QJsonObject{}:weak->balanceSnapshots_.value(name).toObject();
    row.insert("name",name);row.insert("loaded",loaded);row.insert("displayed",loaded&&name==weak->display_);
    row.insert("service",name==weak->service_);row.insert("folder",weak->folderForWallet(name));
    rows.append(row);
    if(loaded)open.append(name);
   }
   weak->wallets_=std::move(rows);
   weak->busy_=false;
   if(open.isEmpty()){weak->readingList_=false;weak->saveBalanceSnapshots();}
   weak->changed(weak->notice_.isEmpty()?QString("Wallet list refreshed."):std::exchange(weak->notice_,QString()));
   if(!weak||weak->epoch_!=token)return;
   weak->restoreStartupDisplay();
   if(weak&&weak->walletDetailsGeneration_==detailsToken&&!open.isEmpty())
    weak->readWalletDetails(std::move(open),detailsToken);
  });
 });
}
bool WalletManager::holdDisplayOperation(){
 if(!ready_||busy())return false;
 displayOperation_=true;changed("A wallet operation is in progress. Keep this wallet selected until Core confirms the result.");return true;
}
void WalletManager::finishDisplayOperation(quint64 generation){
 if(generation!=displayGeneration_||!displayOperation_)return;
 displayOperation_=false;changed("Wallet operation finished.");
 restoreStartupDisplay();
}
void WalletManager::displayWalletChanged(const QString& name)
{
 if(display_!=name){display_=name;++displayGeneration_;}
 for(auto it=wallets_.begin();it!=wallets_.end();++it){
  auto row=it->toObject();row.insert("displayed",row.value("loaded").toBool()&&row.value("name")==name);*it=row;
 }
}
void WalletManager::selectVerified(const QString& name,bool save,bool makeMain,std::function<void()> selected){
 if(!begin())return;selecting_=true;const auto token=epoch_;const QPointer<WalletManager> weak(this);
 transport_("getwalletinfo",{},walletEndpoint(name),[weak,token,name,save,makeMain,selected=std::move(selected)](QJsonValue value,QString error){
  if(!weak||weak->epoch_!=token)return;weak->busy_=weak->selecting_=false;
  const auto identity=value.toObject().value("walletname");
  if(!error.isEmpty()&&!save&&!makeMain)weak->retryStartupDisplay();
  if(!error.isEmpty()||!identity.isString()||identity.toString()!=name){weak->changed(error.isEmpty()?"Loaded wallet identity did not match the selection.":error);return;}
  if(makeMain){weak->storeMain(name,false);return;}
  weak->displayWalletChanged(name);
  if(save)weak->savedDisplay_=name;
  const auto warning=save?weak->persistPreferences():QString{};
  weak->changed(warning.isEmpty()?"Displayed wallet changed.":warning);
  if(weak&&weak->display_==name&&selected)selected();
 });
}
void WalletManager::select(const QString& name,std::function<void()> selected)
{
 if(!isLoaded(name)){changed("Open the wallet before selecting it.");return;}
 if(name==display_||!busy())keepChoice();
 if(name==display_){if(selected)selected();return;}
 selectVerified(name,true,false,std::move(selected));
}
void WalletManager::setPreferencesContext(const QString& genesis,const QString& stateFile)
{
 if(ready_)return;
 genesis_=genesis;stateFile_=stateFile;
 readPreferences();
}
void WalletManager::readPreferences()
{
 mainWallet_.reset();savedDisplay_.reset();miningMain_=false;removed_.clear();closedExternal_.clear();
 balanceSnapshots_={};balancesChanged_=false;
 const auto settings=preferencesFrom(stateFile_);
 if(settings.value("schema")==PreferencesFormat){
  const auto network=settings.value("networks").toObject().value(genesis_).toObject();
  miningMain_=network.value("main_kind")=="mining";
  if(network.value("main_kind")=="core"&&network.value("main_wallet").isString())
   mainWallet_=network.value("main_wallet").toString();
  if(ready_){
   const auto directory=network.value("catalogues").toObject().value(walletDirectory()).toObject();
   if(directory.value("service_wallet")==service_&&directory.value("display_wallet").isString())
    savedDisplay_=directory.value("display_wallet").toString();
   removed_=preferenceNames(directory.value("removed"));
   closedExternal_=preferenceNames(directory.value("closed_external"));
   const auto balances=directory.value("balance_snapshots").toObject();
   for(auto item=balances.constBegin();item!=balances.constEnd();++item){
    const auto snapshot=savedBalance(item.value().toObject());
    if(!snapshot.isEmpty()&&!removed_.contains(item.key()))balanceSnapshots_.insert(item.key(),snapshot);
   }
  }
 }else if(ready_&&settings.value("schema")=="PGN_WALLET_VIEW_V1"&&settings.value("genesis")==genesis_&&
           settings.value("chain")==chain_&&settings.value("data_directory")==dataDirectory_&&settings.value("service_wallet")==service_&&
           settings.value("display_wallet").isString())savedDisplay_=settings.value("display_wallet").toString();
}
QString WalletManager::persistPreferences(bool snapshotOnly)const
{
 if(stateFile_.isEmpty()||genesis_.isEmpty())return "Wallet settings could not be saved for this network.";
 const auto settings=preferencesFrom(stateFile_);
 // Only explicit actions migrate legacy preferences. A refresh changes cached
 // balances alone, preserving preferences written by another view of this chain.
 if(snapshotOnly&&settings.value("schema")!=PreferencesFormat&&QFileInfo::exists(stateFile_))return {};
 auto networks=settings.value("schema")==PreferencesFormat?settings.value("networks").toObject():QJsonObject{};
 auto network=networks.value(genesis_).toObject();
 if(!snapshotOnly){
  network.remove("main_wallet");
  if(mainWallet_){network.insert("main_kind","core");network.insert("main_wallet",*mainWallet_);}
  else if(miningMain_)network.insert("main_kind","mining");
  else network.remove("main_kind");
 }

 if(ready_){
  auto catalogues=network.value("catalogues").toObject();
  auto directory=catalogues.value(walletDirectory()).toObject();
  if(!snapshotOnly){
   directory.insert("service_wallet",service_);
   directory.insert("removed",QJsonArray::fromStringList(removed_.values()));
   directory.insert("closed_external",QJsonArray::fromStringList(closedExternal_.values()));
   if(savedDisplay_)directory.insert("display_wallet",*savedDisplay_);
   else directory.remove("display_wallet");
  }
  const auto hidden=snapshotOnly?preferenceNames(directory.value("removed")):removed_;
  QJsonObject balances;
  for(auto item=balanceSnapshots_.constBegin();item!=balanceSnapshots_.constEnd();++item){
   if(hidden.contains(item.key()))continue;
   const auto snapshot=savedBalance(item.value().toObject());
   if(!snapshot.isEmpty())balances.insert(item.key(),snapshot);
  }
  if(!balances.isEmpty())directory.insert("balance_snapshots",balances);
  else directory.remove("balance_snapshots");
  catalogues.insert(walletDirectory(),directory);
  network.insert("catalogues",catalogues);
 }
 networks.insert(genesis_,network);
 const auto encode=[&]{return QJsonDocument(QJsonObject{{"schema",PreferencesFormat},{"networks",networks}}).toJson(QJsonDocument::Compact);};
 auto bytes=encode();
 if(bytes.size()>PreferencesLimit){
  // The balance cache must never crowd out the user's wallet preferences.
  if(snapshotOnly)return {};
  for(auto entry=networks.begin();entry!=networks.end();++entry){
   auto profile=entry.value().toObject();
   auto catalogues=profile.value("catalogues").toObject();
   for(auto item=catalogues.begin();item!=catalogues.end();++item){
    auto directory=item.value().toObject();directory.remove("balance_snapshots");*item=directory;
   }
   if(profile.contains("catalogues")){profile.insert("catalogues",catalogues);*entry=profile;}
  }
  bytes=encode();
 }
 QSaveFile file(stateFile_);
 if(bytes.size()>PreferencesLimit||!QDir().mkpath(QFileInfo(stateFile_).absolutePath())||
    !file.open(QIODevice::WriteOnly)||file.write(bytes)!=bytes.size()||!file.commit())
  return "Wallet settings could not be saved for this network.";
 return {};
}
void WalletManager::saveBalanceSnapshots()
{
 if(balancesChanged_&&!stateFile_.isEmpty())balancesChanged_=!persistPreferences(true).isEmpty();
}

void WalletManager::rememberBalance(const QString& name,QJsonObject& fields,qint64 observed)
{
 auto cached=balanceSnapshots_.value(name).toObject();
 if(fields.contains("readOnly"))cached.insert("readOnly",fields.value("readOnly"));
 if(fields.contains("transactions")){
  cached.insert("transactions",fields.value("transactions"));
  if(fields.contains("lastOperation"))cached.insert("lastOperation",fields.value("lastOperation"));
  else cached.remove("lastOperation");
 }
 const auto amount=fields.value("available").toString();
 if(!amount.isEmpty()&&observed>0){
  const auto previous=savedBalance(cached);
  auto history=cached.value("balanceHistory").toArray();
  if(history.isEmpty()&&!previous.isEmpty())
   recordManagementWalletBalance(history,previous.value("balanceAsOf").toInteger(),previous.value("lastKnownAvailableAtoms").toString().toLongLong());
  recordManagementWalletBalance(history,observed,amount.toLongLong());
  cached.insert("balanceHistory",history);
  cached.insert("balanceAsOf",observed);
  cached.insert("lastKnownAvailableAtoms",amount);
  cached.remove("lastKnownImmatureAtoms");
  cached.remove("lastKnownPendingAtoms");
  if(fields.contains("immature"))cached.insert("lastKnownImmatureAtoms",fields.value("immature"));
  if(fields.contains("pending"))cached.insert("lastKnownPendingAtoms",fields.value("pending"));
  balancesChanged_|=previous!=savedBalance(cached);
  fields.insert("balanceHistory",history);
  fields.insert("balanceAsOf",observed);
 }
 if(!cached.isEmpty())balanceSnapshots_.insert(name,cached);
}

void WalletManager::storeMain(std::optional<QString> name,bool mining)
{
 const auto previous=mainWallet_;
 const auto previousMining=miningMain_;
 mainWallet_=name;miningMain_=mining;
 const auto error=persistPreferences();
 if(!error.isEmpty()){mainWallet_=previous;miningMain_=previousMining;changed(error);return;}
 if(name)displayWalletChanged(*name);
 if(onMainChanged)onMainChanged();
 changed("Main wallet saved for this network.");
}
void WalletManager::setMain(const QString& name)
{
 if(!ready_||!hasWallet(name)){changed("Connect PGN Core and select a wallet to make it main.");return;}
 if(busy())return;
 keepChoice();
 if(isLoaded(name))selectVerified(name,false,true);
 else operate("loadwallet",name,false,true);
}
void WalletManager::setMiningMain()
{
 if(busy())return;
 keepChoice();
 storeMain({},true);
}
void WalletManager::restoreStartupDisplay()
{
 if(busy())return;
 if(mainAfterOpen_){
  const auto name=*mainAfterOpen_;
  mainAfterOpen_.reset();
  if(isLoaded(name))selectVerified(name,false,true);
  else changed("Core did not list the opened wallet. Main wallet was not changed.");
  return;
 }
 if(!restoreDisplay_)return;
 if(mainWallet_&&std::exchange(loadStartupMain_,false)&&!isLoaded(*mainWallet_)&&hasWallet(*mainWallet_)){
  operate("loadwallet",*mainWallet_,false);
  return;
 }
 restoreDisplay_=false;
 const auto name=mainWallet_?mainWallet_:savedDisplay_;
 // Core did not say in time that the main wallet is open: it may still be opening it.
 if(mainWallet_&&startupTries_&&!isLoaded(*mainWallet_)&&hasWallet(*mainWallet_))retryStartupDisplay();
 if(!miningMain_&&name&&*name!=display_&&isLoaded(*name))selectVerified(*name,false);
 else if(refreshWanted_&&!busy()){refreshWanted_=false;refresh();}
}

// Core may leave a question of the opening without an answer, on a busy computer: the main wallet is asked for again.
// Once somebody has chosen a wallet, that choice stays.
void WalletManager::retryStartupDisplay()
{
 constexpr int Tries=6; // a minute and a half: later, the wallet shown stays under the hand of its reader
 if(startupTries_>=Tries)return;
 startupUnanswered_=true;
 const int wait=2000*(1<<std::min(startupTries_++,4));
 QTimer::singleShot(wait,this,[this,token=epoch_]{
  if(epoch_!=token||!startupUnanswered_)return;
  if(busy()){retryStartupDisplay();return;}
  startupUnanswered_=false;
  restoreDisplay_=true;
  refresh();
 });
}

void WalletManager::readWalletDetails(QStringList names,quint64 token)
{
 const auto name=names.takeFirst();
 const auto endpoint=walletEndpoint(name);
 const QPointer<WalletManager> weak(this);
 struct WalletDetails {
  int replies=4;
  bool verified=false;
  QJsonObject fields;
  QJsonObject balances;
  qint64 balanceObserved=0;
 };
 const auto details=std::make_shared<WalletDetails>();
 const auto current=[weak,token,name]{return weak&&weak->walletDetailsGeneration_==token&&weak->isLoaded(name);};
 auto finish=[weak,token,name,details,names=std::move(names)]()mutable{
  if(!weak||weak->walletDetailsGeneration_!=token||--details->replies)return;
  if(details->verified&&weak->isLoaded(name)){
   const auto mine=details->balances.value("mine").toObject();
   if(const auto available=exactAtomicField(mine,"trusted");available&&*available>=0)
    details->fields.insert("available",QString::number(*available));
   if(const auto immature=exactAtomicField(mine,"immature");immature&&*immature>=0)
    details->fields.insert("immature",QString::number(*immature));
   if(const auto pending=exactAtomicField(mine,"untrusted_pending");pending&&*pending>=0)
    details->fields.insert("pending",QString::number(*pending));
   weak->rememberBalance(name,details->fields,details->balanceObserved);
   for(auto it=weak->wallets_.begin();it!=weak->wallets_.end();++it){
    auto row=it->toObject();
    if(row.value("name")!=name)continue;
    for(auto field=details->fields.constBegin();field!=details->fields.constEnd();++field)row.insert(field.key(),field.value());
    *it=row;break;
   }
  }
  if(names.isEmpty()){weak->readingList_=false;weak->saveBalanceSnapshots();}
  else QTimer::singleShot(0,weak,[weak,token,names=std::move(names)]()mutable{
   if(weak&&weak->walletDetailsGeneration_==token)weak->readWalletDetails(std::move(names),token);
  });
  if(weak->onChanged)weak->onChanged();
 };
 transport_("getwalletinfo",{},endpoint,[current,details,finish,name](QJsonValue value,QString error)mutable{
  if(current()&&error.isEmpty()){
   const auto info=value.toObject();
   const auto identity=info.value("walletname");
   details->verified=identity.isString()&&identity.toString()==name;
   const auto keys=info.value("private_keys_enabled");
   if(keys.isBool())details->fields.insert("readOnly",!keys.toBool());
  }
  finish();
 });
 transport_("getbalances",{},endpoint,[weak,current,details,finish](QJsonValue value,QString error)mutable{
  if(current()&&error.isEmpty()){
   details->balances=value.toObject();
   details->balanceObserved=weak->clock_();
  }
  finish();
 });
 // The receive purpose excludes outbound contacts, including when both
 // purposes share a label. No new address is created to populate the card.
 transport_("listlabels",{"receive"},endpoint,[weak,current,details,finish,endpoint](QJsonValue value,QString error)mutable{
  const auto labels=value.toArray();
  if(!current()||!error.isEmpty()||labels.isEmpty()||!labels.first().isString()){finish();return;}
  weak->transport_("getaddressesbylabel",{labels.first()},endpoint,[current,details,finish](QJsonValue value,QString error)mutable{
   const auto addresses=value.toObject();
   if(current()&&error.isEmpty())for(auto item=addresses.constBegin();item!=addresses.constEnd();++item){
    if(item.value().toObject().value("purpose")=="receive"){details->fields.insert("address",item.key());break;}
   }
   finish();
  });
 });
 transport_("listtransactions",{"*",RecentActivityCount},endpoint,[current,details,finish](QJsonValue value,QString error)mutable{
  if(current()&&error.isEmpty()&&value.isArray()){
   const auto rows=value.toArray();
   details->fields.insert("transactions",managementWalletActivity(rows));
   qint64 latest=0;
   for(const auto& row:rows)latest=qMax(latest,row.toObject().value("time").toInteger());
   if(latest>0)details->fields.insert("lastOperation",latest);
  }
  finish();
 });
}
void WalletManager::create(const QString& name){const auto error=validateNewWalletName(name);if(!error.isEmpty()){changed(error);return;}operate("createwallet",name,true);}
QString validateWatchedAddresses(const QStringList& addresses){
 static const QRegularExpression pattern("^[A-Za-z0-9]{14,90}$");
 if(addresses.isEmpty()||addresses.size()>20)return "Give 1 to 20 public addresses, one per line.";
 for(const auto& address:addresses)if(!pattern.match(address).hasMatch())return "Not a public address: "+address.left(8)+"…"+". Use letters and digits only, as Horizon shows a mining address.";
 return {};
}
void WalletManager::watch(const QString& name,const QStringList& given){
 QStringList addresses;for(const auto& line:given){const auto address=line.trimmed();if(!address.isEmpty()&&!addresses.contains(address))addresses.append(address);}
 auto error=validateNewWalletName(name);if(error.isEmpty())error=validateWatchedAddresses(addresses);if(!error.isEmpty()){changed(error);return;}
 if(!begin())return;const auto token=epoch_;const QPointer<WalletManager> weak(this);
 // Same arity as operate(): name, disable_private_keys, blank, passphrase, avoid_reuse, load_on_startup, external_signer.
 transport_("createwallet",QJsonArray{name,true,true,QJsonValue{},false,true,false},{},[weak,token,name,addresses](QJsonValue value,QString error){
  if(!weak||weak->epoch_!=token)return;
  if(!error.isEmpty()||!value.isObject()||value.toObject().value("name").toString()!=name){weak->busy_=false;weak->changed((error.isEmpty()?QString("Core did not confirm the wallet name."):error)+" Nothing was watched. Refresh before retrying.");return;}
  // Core adds the checksum and checks each address before anything is imported.
  auto descriptors=std::make_shared<QJsonArray>();
  auto next=std::make_shared<std::function<void(int)>>();
  *next=[weak,token,name,addresses,descriptors,step=std::weak_ptr<std::function<void(int)>>(next)](int i){
   if(!weak||weak->epoch_!=token)return;
   const auto self=step.lock();if(!self){weak->busy_=false;weak->changed("The read-only wallet "+name+" was created; refresh and retry to watch its addresses.");return;}
   if(i<addresses.size()){
    weak->transport_("getdescriptorinfo",QJsonArray{"addr("+addresses[i]+")"},{},[weak,token,name,addresses,descriptors,self,i](QJsonValue info,QString error){
     if(!weak||weak->epoch_!=token)return;
     const auto descriptor=info.toObject().value("descriptor").toString();
     if(!error.isEmpty()||!descriptor.startsWith("addr(")||info.toObject().value("hasprivatekeys").toBool()){weak->busy_=false;weak->notice_=("Core did not accept "+addresses[i].left(8)+"…"+" as a PGN address"+(error.isEmpty()?QString("."):": "+error)+" The read-only wallet "+name+" was created but watches nothing yet.");weak->refresh();return;}
     descriptors->append(QJsonObject{{"desc",descriptor},{"timestamp",0},{"label","watched"}});(*self)(i+1);
    });
    return;
   }
   weak->transport_("importdescriptors",QJsonArray{*descriptors},name,[weak,token,name,descriptors](QJsonValue result,QString error){
    if(!weak||weak->epoch_!=token)return;weak->busy_=false;
    int imported=0;for(const auto& row:result.toArray())if(row.toObject().value("success").toBool())++imported;
    if(!error.isEmpty()||imported!=descriptors->size()){weak->notice_=("Core imported "+QString::number(imported)+" of "+QString::number(descriptors->size())+" addresses into "+name+(error.isEmpty()?QString("."):": "+error));weak->refresh();return;}
    weak->notice_=("Read-only wallet "+name+" watches "+QString::number(imported)+(imported==1?" address":" addresses")+". Select it to display its balances and rewards. It cannot send.");weak->refresh();
   });
  };
  // The steps hold the chain alive only through this call's copy; the last step lets it go.
  const auto start=*next;start(0);
 });
}
void WalletManager::open(const QString& path){
 const QFileInfo info(path);
 if(!info.isAbsolute()||!info.exists()||(!info.isDir()&&!(info.isFile()&&info.suffix().compare("dat",Qt::CaseInsensitive)==0))){changed("Choose an existing wallet directory or .dat wallet file using an absolute path.");return;}
 const auto chosen=QDir::fromNativeSeparators(info.canonicalFilePath());
 // Reuse Core's name for a known directory. Opening it by an absolute alias
 // would otherwise give the same wallet two identities in this catalogue.
 auto known=removed_;
 for(const auto& row:wallets_)known.insert(row.toObject().value("name").toString());
 for(const auto& name:known)if(QFileInfo(pathForWallet(name)).canonicalFilePath()==chosen){
  if(isLoaded(name)){changed("This wallet is already open.");return;}
  operate("loadwallet",name,false);return;
 }
 operate("loadwallet",chosen,false);
}
void WalletManager::load(const QString& name){
 for(const auto& row:wallets_)if(row.toObject().value("name")==name){if(row.toObject().value("loaded").toBool()){changed("This wallet is already loaded.");return;}operate("loadwallet",name,false);return;}
 changed("Refresh and choose a wallet from the list, or use Open another wallet.");
}
void WalletManager::restore(const QString& name,const QString& backup){
 if(const auto error=validateNewWalletName(name);!error.isEmpty()){changed(error);return;}
 for(const auto& row:wallets_)if(row.toObject().value("name").toString().compare(name,Qt::CaseInsensitive)==0){changed("A wallet named "+name+" is already here. Give the restored one another name: no wallet is ever replaced.");return;}
 const QFileInfo info(backup);QFile file(info.absoluteFilePath());
 if(!info.isFile()||!file.open(QIODevice::ReadOnly)){changed("This backup file can't be read. Nothing was restored.");return;}
 if(file.read(16)!=QByteArray("SQLite format 3\0",16)){changed("This file is not a PGN Core wallet backup. Nothing was restored.");return;}
 file.close();if(!begin())return;const auto token=epoch_;const QPointer<WalletManager> weak(this);
 // Core says of a cut or damaged file that another program uses it: the whole file is read first, away from the window.
 const auto path=info.canonicalFilePath();auto* check=new QFutureWatcher<QString>(this);
 connect(check,&QFutureWatcherBase::finished,this,[this,check,weak,token,name,path]{
  const auto fault=check->result();check->deleteLater();if(epoch_!=token)return;
  if(fault.contains("in use")){busy_=false;changed("This file is in use: it may be a wallet that is open now. Nothing was restored. Choose a copy made with Back up wallet.");return;}
  if(fault.contains("no wallet record")){busy_=false;changed("This file is not a PGN Core wallet backup. Nothing was restored.");return;}
  if(fault.contains("damaged")){busy_=false;changed("This backup is damaged or incomplete. Nothing was restored. Try another copy of it.");return;}
  transport_("restorewallet",{name,QDir::fromNativeSeparators(path),true},{},[weak,token,name](QJsonValue value,QString error){
   if(!weak||weak->epoch_!=token)return;weak->busy_=false;
   // Without an answer the copy may be made all the same: the list read next tells it.
   weak->notice_=!error.isEmpty()?(error.startsWith("Core RPC error (")?"Nothing was restored. "+error:"Core did not answer in time. Look in this list: the wallet appears once it is restored. "+error)
    :value.toObject().value("name")!=name?QString("Core did not confirm the name of the restored wallet. Look in this list before you try again.")
    :"Wallet "+name+" is restored from its backup. Select it to display its balances and history. The backup file is unchanged.";
   weak->refresh();
  });
 });
 check->setFuture(QtConcurrent::run([path]{return walletBackupContentError(path);}));
}
void WalletManager::operate(const QString& method,const QString& name,bool create,bool makeMain){
 if(!begin())return;const auto token=epoch_;const QPointer<WalletManager> weak(this);
 // PGN Core fork: parameter 5 is load_on_startup, parameter 6 external_signer.
 // It always creates descriptor wallets. Do not copy an older Bitcoin arity.
 const auto args=create?QJsonArray{name,false,false,QJsonValue{},false,true,false}:QJsonArray{name,true};
 transport_(method,args,{},[weak,token,name,makeMain](QJsonValue value,QString error){
  if(!weak||weak->epoch_!=token)return;weak->busy_=false;
  const auto opened=value.toObject().value("name");
  if(!error.isEmpty()||!opened.isString()||(makeMain&&opened.toString()!=name)){
   if(std::exchange(weak->restoreDisplay_,false)&&!error.isEmpty()&&!error.startsWith("Core RPC error ("))weak->retryStartupDisplay();
   weak->changed(error.isEmpty()?QString("Core did not confirm the wallet name. Refresh before retrying."):error);
   return;
  }
  const auto loaded=opened.toString();
  const bool wasRemoved=weak->removed_.remove(loaded);
  const bool wasClosedExternal=weak->closedExternal_.remove(loaded);
  weak->startupUncertain_.remove(loaded);
  const auto warning=(wasRemoved||wasClosedExternal)?weak->persistPreferences():QString{};
  if(makeMain)weak->mainAfterOpen_=loaded;
  weak->notice_=warning.isEmpty()?QString("Wallet opened."):warning;
  weak->refresh();
 });
}
QString WalletManager::unloadReason(const QString& name)const
{
 if(!ready_)return "Connect PGN Core to close this wallet.";
 if(name==service_)return ServiceReason;
 if(!isLoaded(name))return "This wallet is already closed.";
 if(displayOperation_&&name==display_)return "Wait for the current wallet operation to finish.";
 if(busy())return "Wait for PGN Core to finish the current operation.";
 return {};
}
QString WalletManager::removeReason(const QString& name)const
{
 if(!ready_)return "Connect PGN Core to remove this wallet from the list.";
 if(name==service_)return ServiceReason;
 if(!hasWallet(name))return "This wallet is no longer listed.";
 if(isLoaded(name))return unloadReason(name);
 if(startupUncertain_.contains(name))return "Reopen this wallet and try again. Core could not confirm its startup settings.";
 if(busy())return "Wait for PGN Core to finish the current operation.";
 return {};
}
void WalletManager::unload(const QString& name){closeWallet(name,false);}
void WalletManager::remove(const QString& name){closeWallet(name,true);}
void WalletManager::closeWallet(const QString& name,bool removeFromList)
{
 const auto reason=removeFromList?removeReason(name):unloadReason(name);
 if(!reason.isEmpty()){changed(reason);return;}
 // Closing removes Core's startup setting. An already closed wallet can be
 // removed without reopening it or touching anything in its folder.
 if(!isLoaded(name)){finishClose(name,removeFromList);return;}
 if(!begin())return;
 const auto token=epoch_;const QPointer<WalletManager> weak(this);
 transport_("unloadwallet",{name,false},{},[weak,token,name,removeFromList](QJsonValue result,QString error){
  if(!weak||weak->epoch_!=token)return;
  weak->busy_=false;
  if(!error.isEmpty()){weak->notice_=error;weak->refresh();return;}
  const auto response=result.toObject();
  QStringList warnings;
  for(const auto& item:response.value("warnings").toArray())if(!item.toString().isEmpty())warnings.append(item.toString());
  if(const auto warning=response.value("warning").toString();!warning.isEmpty())warnings.append(warning);
  weak->finishClose(name,removeFromList,warnings.join(" "));
 });
}
void WalletManager::finishClose(const QString& name,bool removeFromList,const QString& startupWarning)
{
 if(startupWarning.isEmpty())startupUncertain_.remove(name);
 else startupUncertain_.insert(name);

 const bool displayed=name==display_&&isLoaded(name);
 for(auto it=wallets_.begin();it!=wallets_.end();++it){
  auto row=it->toObject();
  if(row.value("name")!=name)continue;
  row.insert("loaded",false);row.insert("displayed",false);
  for(const auto* field:{"available","immature","pending","address"})row.remove(field);
  const auto cached=balanceSnapshots_.value(name).toObject();
  for(auto field=cached.constBegin();field!=cached.constEnd();++field)row.insert(field.key(),field.value());
  *it=row;break;
 }
 if(displayed){
  const auto fallback=mainWallet_&&*mainWallet_!=name&&isLoaded(*mainWallet_)?*mainWallet_:service_;
  displayWalletChanged(fallback);
 }
 bool save=false;
 if(savedDisplay_&&*savedDisplay_==name){savedDisplay_.reset();save=true;}
 if(QDir::isAbsolutePath(name)&&!closedExternal_.contains(name)){closedExternal_.insert(name);save=true;}
 if(removeFromList&&startupWarning.isEmpty()){
  const auto previousMain=mainWallet_;
  if(mainWallet_&&*mainWallet_==name)mainWallet_.reset();
  removed_.insert(name);
  const auto error=persistPreferences();
  if(error.isEmpty()){balanceSnapshots_.remove(name);notice_="Wallet removed from this list.";}
  else{removed_.remove(name);mainWallet_=previousMain;notice_="Wallet closed. "+error;}
 }else{
  const auto error=save?persistPreferences():QString{};
  notice_=startupWarning.isEmpty()?QString("Wallet closed."):QString("Wallet closed. Core could not confirm its startup settings. ")+startupWarning;
  if(!error.isEmpty())notice_+= " "+error;
 }
 if(displayed&&onDisplayedWalletClosed)onDisplayedWalletClosed();
 refresh();
}
}
