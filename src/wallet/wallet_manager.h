#pragma once
#include <QObject>
#include <QJsonArray>
#include <QJsonObject>
#include <QSet>
#include <QStringList>
#include <QUrl>
#include <functional>
#include <optional>
#include <utility>

namespace pgn::wallet {
using WalletReply=std::function<void(QJsonValue,QString)>;
// walletName is empty for node RPCs. The transport, rather than this model,
// owns cookie authentication, process identity and the verified chain epoch.
using WalletTransport=std::function<void(const QString&,const QJsonArray&,const QString&,WalletReply)>;
QString walletRpcPath(const QString& name);
QString validateNewWalletName(const QString& name);
QString validateWatchedAddresses(const QStringList& addresses);
QJsonArray managementWalletActivity(const QJsonArray& rows);
void recordManagementWalletBalance(QJsonArray& samples,qint64 time,qint64 atoms);

class WalletManager final:public QObject {
public:
 explicit WalletManager(WalletTransport transport,QObject* parent=nullptr);
 void setClock(std::function<qint64()> clock){clock_=std::move(clock);}
 void activate(const QString& genesis,const QString& chain,const QString& dataDirectory,
               const QString& serviceWallet,const QString& stateFile);
 void invalidate();
 void refresh();
 void create(const QString& name);
 // Task WA (Alex, 10 Dec 2026): a read-only wallet that only watches public addresses, such as another
 // computer's mining address. Core holds no private key for it: nothing in it can be spent or signed.
 void watch(const QString& name,const QStringList& addresses);
 void open(const QString& absolutePath);
 void load(const QString& name);
 // A backup made by "Back up wallet…", or by any PGN Core, becomes a wallet of this Core again. Core copies the file and
 // leaves it where it is; it refuses a name already used, so no wallet is ever replaced.
 void restore(const QString& name,const QString& backup);
 void select(const QString& name,std::function<void()> selected={});
 void unload(const QString& name);
 void remove(const QString& name);
 QString unloadReason(const QString& name)const;
 QString removeReason(const QString& name)const;
 void setPreferencesContext(const QString& genesis,const QString& stateFile);
 void setMain(const QString& name);
 void setMiningMain();
 std::optional<QString> mainWallet()const{return mainWallet_;}
 bool isMiningMain()const{return miningMain_;}
 QString defaultCoreWallet()const{return savedDisplay_&&isLoaded(*savedDisplay_)?*savedDisplay_:service_;}
 bool holdDisplayOperation();
 void finishDisplayOperation(quint64 generation);
 QString displayWallet()const{return display_;}
 QString serviceWallet()const{return service_;}
 QString dataDirectory()const{return dataDirectory_;}
 QString walletDirectory()const;
 // The folder holding blocks and chainstate for this network. It is not the
 // parent of the wallet folder once a profile keeps its wallets elsewhere.
 QString networkDirectory()const;
 // A profile with its own wallet folder (Core -walletdir).
 void setWalletDirectory(const QString& directory){walletDirectoryOverride_=directory;}
 QString network()const{return chain_;}
 QJsonArray wallets()const{return wallets_;}
 bool ready()const{return ready_;}
 bool busy()const{return busy_||displayOperation_;}
 bool selecting()const{return selecting_;}
 bool readingList()const{return readingList_;}
 bool isLoaded(const QString& name)const;
 quint64 displayGeneration()const{return displayGeneration_;}
 QString message()const{return message_;}
 std::function<void()> onChanged;
 std::function<void()> onMainChanged;
 std::function<void()> onDisplayedWalletClosed;
private:
 void changed(const QString& message={});
 void operate(const QString& method,const QString& name,bool create,bool makeMain=false);
 void selectVerified(const QString& name,bool save,bool makeMain=false,std::function<void()> selected={});
 void closeWallet(const QString& name,bool removeFromList);
 void finishClose(const QString& name,bool removeFromList,const QString& startupWarning={});
 void displayWalletChanged(const QString& name);
 void storeMain(std::optional<QString> name,bool mining);
 void readPreferences();
 void readWalletDetails(QStringList names,quint64 token);
 void rememberBalance(const QString& name,QJsonObject& fields,qint64 observed);
 void saveBalanceSnapshots();
 void restoreStartupDisplay();
 void retryStartupDisplay();
 void keepChoice(){restoreDisplay_=startupUnanswered_=false;} // chosen by hand: the opening no longer decides
 QString pathForWallet(const QString& name)const;
 QString folderForWallet(const QString& name)const;
 bool begin();
 bool hasWallet(const QString& name)const;
 QString persistPreferences(bool snapshotOnly=false)const;
 WalletTransport transport_;QString genesis_,chain_,dataDirectory_,service_,display_,stateFile_,message_,walletDirectoryOverride_;
 QString notice_;  // shown once the wallet list read after an operation arrives
 QJsonArray wallets_;
 QJsonObject balanceSnapshots_;
 std::function<qint64()> clock_;
 bool balancesChanged_{};
 QSet<QString> removed_,closedExternal_,startupUncertain_;
 std::optional<QString> mainWallet_,savedDisplay_,mainAfterOpen_;
 bool miningMain_{},restoreDisplay_{},loadStartupMain_{},startupUnanswered_{},readingList_{};
 int startupTries_{};
 bool ready_{},busy_{},selecting_{},displayOperation_{},refreshWanted_{};
 quint64 epoch_{},displayGeneration_{},walletDetailsGeneration_{};
};
}
