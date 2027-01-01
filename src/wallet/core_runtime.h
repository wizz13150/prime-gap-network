#pragma once
#include "wallet/core_profile.h"
#include "wallet/managed_core_profile.h"
#include "wallet/wallet_manager.h"
#include "wallet/core_rpc.h"
#include "wallet/core_rpc_diagnostic_history.h"
#include "wallet/core_rpc_stream.h"
#include "wallet/chain_observation.h"
#include "wallet/core_link_state.h"
#include "wallet/peer_bootstrap.h"
#include "wallet/core_recovery_policy.h"
#include "wallet/known_neighbours.h"
#include "wallet/refused_branch_guard.h"
#include "wallet/stranded_fork_guard.h"
#include <QObject>
#include <QPointer>
#include <QJsonArray>
#include <QProcess>
#include <QTimer>
#include <QElapsedTimer>
#include <QFutureWatcher>
#include <atomic>
#include <QLockFile>
#include <QFile>
#include <memory>
#include <functional>
namespace pgn::social {class RpcQueue;enum class NameLinkSide;}
namespace pgn::wallet {
class ChainBootstrapImport;
// No mining headers, candidate subscriptions, per-gap hash or wallet calls.
// Only this owned child may be stopped; the GPU process is never an input.
class CoreRuntime final : public QObject {
public:
 explicit CoreRuntime(QString productRoot,QObject* parent=nullptr,bool testnet=false,QString runtimeDirectory={});
 ~CoreRuntime() override;
 void launch();
 void reattach();
 void applyChainBootstrap();
 void stop();
 // The caller no longer waits for the stop: a busy Core is not asked again.
 void withdrawStop(){stopWanted_=false;}
 // Core has said yes to the stop and is still there: it is writing the chain, and will leave by itself.
 // Asking changes nothing: the end of the process is noticed, and told by onStopped, elsewhere.
 bool stopAccepted()const{return stopAccepted_&&pid_!=0;}
 // Suspend background recovery before update code takes any early-return path.
 // This never stops or kills a process; stop() still uses verified native RPC.
 void suspendRecoveryForMaintenance();
 // Read-only historical RPC; no wallet mutation, miner input or guessed chain.
 // Account operations stay on the verified owned Core; the view never owns keys.
 void walletRequest(const QString& method,const QJsonArray& params,std::function<void(QJsonValue,QString)>);
 WalletManager* walletManager()const{return walletManager_;}
 // A wallet file already open in Core, by name: its state (getwalletinfo), then a copy written by Core itself, checked
 // by Horizon and only then given its name. An existing file is never replaced. The answer: file, size, same_drive.
 void readOpenWallet(const QString& name,WalletReply);
 // `written`: Core has answered, and the copy is about to be read again.
 void backupWallet(const QString& name,const QString& destination,WalletReply,std::function<void()> written={});
 QString walletBackupJournal()const{return runtimeDirectory_+"/wallet-backups.json";}
 void serviceWalletRequest(const QString&,const QJsonArray&,WalletReply);
 void importPrivateDescriptors(const QJsonArray&,bool scanHistory,std::function<void(QJsonValue,QString)>);
 QString networkGenesis()const{return profile_.genesisHash;}
 QString chainName()const{return profile_.chain;}
 QString walletBinding()const{return QString::number(pid_)+":"+processBirth_+":"+QString::number(identityGeneration_)+":"+walletManager_->displayWallet()+":"+QString::number(walletManager_->displayGeneration());}
 void auditRequest(const QString&,const QJsonArray&,std::function<void(QJsonValue,QString)>);
 void signAuditChallenge(const QString& address,const QString& challenge,std::function<void(QJsonValue,QString)>);
 // Social has its own closed schemas and lifecycle/identity checks. Never
 // widen the audit signer or general wallet RPC allowlists for this purpose.
 void signSocialEnvelope(const QString& address,const QString& genesis,const QString& signingScript,const QByteArray& canonicalMessage,std::function<void(QJsonValue,QString)>);
 void readSocialIdentity(std::function<void(QJsonObject,QString)>);
 // The owned address under the label "Horizon Public Name", created once: the native side of the public name of a
 // node that does not mine. Same checks as the Social identity.
 void readPublicNameIdentity(std::function<void(QJsonObject,QString)>);
 void verifySocialEnvelope(const QString& genesis,const QString& signingScript,const QByteArray& canonicalMessage,const QString& signature,std::function<void(bool,QString)>);
 // Scoped display-link consent, independent of the audit/message signer.
 void socialDisplayRequest(const QString&,const QJsonArray&,std::function<void(QJsonValue,QString)>);
 void signSocialDisplayConsent(const QString& sessionScript,const QString& genesis,social::NameLinkSide,const QString& script,const QByteArray& certificate,std::function<void(QString,QString)>);
 void socialRequest(const QString&,const QJsonArray&,std::function<void(QJsonValue,QString)>);
 void readLocalConnection(std::function<void(QJsonObject,QString)>);
 QJsonObject localCorpusConnection();
 bool syncLocalCorpusPreference(bool wanted);
 void readNetworkSnapshot(std::function<void(QJsonObject,QString)>,
     std::function<void(const QJsonObject&)> observeTipState={});
 void readPeerSnapshot(std::function<void(QJsonArray,QString)>);
 void consoleRequest(const QString&,const QByteArray&,bool displayedWallet,std::function<void(QByteArray,QString)>);
 void readTicketPage(int offset,std::function<void(QJsonObject,QString)>);
 // One validated PGN_WORK_VIEW_V1 ticket page, as published (Number Lens revealed reports).
 void readTicketSeries(int offset,int limit,std::function<void(QJsonObject,QString)> done){
  readWorkView("ticket_series",offset,limit,{},std::move(done));
 }
 void readPublicTicketView(int offset,std::function<void(QJsonObject,QString)> consume){readWorkView("tickets",offset,100,{},std::move(consume));}
 // The same page, with the block that received each report (deposit_height).
 void readPlacedTicketView(int offset,std::function<void(QJsonObject,QString)> consume){readWorkView("tickets",offset,100,{},std::move(consume),true);}
 void readTicketDetails(const QString&,std::function<void(QJsonObject,QString)>);
 void readTicketNumber(const QString&,std::function<void(QJsonObject,QString)>,
                       std::function<void(QJsonObject)> summary={});
 void readTicketAtlas(const QString& start,const QString& end,int bins,std::function<void(QJsonObject,QString)>);
 void readAuditActivity(qint64 afterHeight,const QString& afterHash,const QJsonArray& watched,
                        std::function<void(QJsonObject,QString)>,int limit=64,CoreRpcChannel channel=CoreRpcChannel::General);
 void readAuditVerdicts(const QJsonArray&,std::function<void(QJsonObject,QString)>);
 void readLegacyCycleAudits(const QJsonObject&,std::function<void(QJsonObject,QString)>);
 void checkLegacyCycleAncestor(const QString&,const QString&,int,std::function<bool()>,std::function<void(bool,QString)>);
 void readBlockAtHeight(int,std::function<void(QJsonObject,QString)>);
 void readBlockPage(int height,std::function<void(QJsonObject,QString)>);
 // Raw reads of the node's own blocks for the published-gap index
 // (science/published_gaps.h, adapter wallet/core_block_source.h).
 void readChainTip(std::function<void(int height,QString hash,QString error)>);
 void readBlockHash(int height,std::function<void(QString hash,QString error)>);
 // {height, hash, previousblockhash, coinbase_hex, merit_target_q16}: the raw coinbase and Gold target of one block.
 void readCoinbase(int height,std::function<void(QJsonObject,QString)>);
 void readAuditDetails(const QString&,std::function<void(QJsonObject,QString)>);
 void readAuditSnapshot(int offset,std::function<void(QJsonObject,QString)>);
 void readParticipantPage(int offset,std::function<void(QJsonObject,QString)>);
 void readNativeBlockStorage(const ChainObservation&,const QJsonObject&,std::function<void(QJsonObject,QString)>);
 void readNetworkMetrics(int spanSeconds,std::function<void(QJsonObject,QString)>);
 void readBlockDetails(const QString&,std::function<void(QJsonObject,QString)>);
 void readTransactionDetails(const QString& txid,const QString& blockHash,std::function<void(QJsonObject,QString)>);
 void readTransactionPage(const QString& txid,const QString& blockHash,int offset,std::function<void(QJsonObject,QString)>);
 void readBlockTransactions(const QString& blockHash,int offset,std::function<void(QJsonObject,QString)>);
 void readDifficultyHeader(const ChainObservation& anchor,const QString& hash,std::function<void(QJsonObject,QString,QDateTime)>);
 qint64 processId() const {return pid_;}
 QJsonArray diagnosticRpcHistory() const {return diagnosticRpcHistory_.snapshot();}
 bool startPending()const{return launching_||orphanedStart_||verifier_.isRunning();}
 bool connected() const {return connected_;}
 bool walletReady()const{return walletReady_;}
 bool displayWalletReady()const{return connected_&&(walletManager_->isLoaded(walletManager_->displayWallet())||(walletReady_&&walletManager_->displayWallet()==profile_.walletName));}
 const QString& runtimeDirectory()const{return runtimeDirectory_;}
 std::function<void(const QString&)> onStatus;
 std::function<void(CoreLinkState,const QString&)> onLinkState;
 std::function<void(qint64)> onReady;
 std::function<void(qint64,const QString&,bool)> onChainBootstrapProgress;
 std::function<void()> onStopped;
 std::function<void(const std::optional<ChainObservation>&)> onObservation;
private:
 void readLabelIdentity(const QString& label,std::function<void(QJsonObject,QString)>);
 friend struct CoreRuntimeRecoveryTest;
 struct RecoveryStorage {
  QByteArray dataId,runtimeId,blocksId,dataDevice,runtimeDevice,blocksDevice;
  QString dataPath,runtimePath,blocksPath,reason;
  qint64 available{-1};bool ready{},layoutKnown{};
  bool sameIdentity(const RecoveryStorage& other)const{
   return layoutKnown&&other.layoutKnown&&!dataId.isEmpty()&&!runtimeId.isEmpty()&&!blocksId.isEmpty()&&
    dataId==other.dataId&&runtimeId==other.runtimeId&&blocksId==other.blocksId&&
    dataDevice==other.dataDevice&&runtimeDevice==other.runtimeDevice&&blocksDevice==other.blocksDevice&&
    dataPath==other.dataPath&&runtimePath==other.runtimePath&&blocksPath==other.blocksPath;
  }
 };
 // capturedUtc: whole UTC seconds when the offset was noted (before launch).
 struct RecoveryLog {QString path;QByteArray identity;qint64 offset{};bool awaitingCreation{};qint64 capturedUtc{};};
 static RecoveryStorage readRecoveryStorage(const CoreProfile&,const QString&);
 static RecoveryLog captureLog(const QString& path,bool allowCreation);
 static std::optional<QByteArray> readCapturedLog(RecoveryLog&,qint64 limit,bool resumeAtRunHeader=false);
 static qint64 lastRunHeader(QFile&,qint64 notBeforeUtc);
 void captureRecoveryBinding();
 bool recoveryBindingMatches(const RecoveryStorage&)const;
 void readRecoveryLog(bool final);
 bool departedOwnerAbsent()const;
 void recoveryTick();
 void stopOwned();
 void askStopAgain();
 CoreRecoveryPolicy recovery_;
 QElapsedTimer recoveryTime_;QTimer recoveryClock_;
 RecoveryStorage recoveryStorage_;RecoveryLog recoveryLog_,startupErrorLog_;
 CoreFaultEvidence faultEvidence_;
 QByteArray recoveryProfileDigest_;QJsonObject departedOwner_;
 bool recoveryBindingValid_{},automaticRun_{},preparationAutomatic_{};
 quint64 preparationGeneration_{};
 // Private fixture seam: no RPC/UI access, no alternate production launcher.
 std::function<CoreProfilePreparation()> preparationForTest_;
 void readWorkView(const QString&,int,int,const QString&,std::function<void(QJsonObject,QString)>,bool placed=false);
 void networkHeaders(const CoreEpoch&,QJsonObject,const QString&,int,QJsonArray,std::function<void(QJsonObject,QString)>);
 void report(const QString&);
 void setLinkState(CoreLinkState,const QString& detail={});
 void inspect();
  void ensurePeerBootstrap();
  void maybeApplyChainBootstrap(const ChainObservation&);
 void ensureWallet(const CoreEpoch&);
 void verifyLoadedWallet(const CoreEpoch&);
 void walletInitialized(const CoreEpoch&);
 bool processAlive();
 void begin(bool allowNew,bool automatic=false);
 void startPreparedCore();
 bool prepareFreshChainSnapshot();
 void failStart(const QString&);
 bool recoverOwned();
 bool persistOwned();
 struct NativeStorageRead;
 void continueNativeBlockStorage(const std::shared_ptr<NativeStorageRead>&);
 void rpc(const QString&,const QJsonArray&,std::function<void(QJsonValue,QString)>,bool wallet=false,int timeoutMs=3000,const QString& walletName={},CoreRpcChannel channel=CoreRpcChannel::General,qsizetype responseLimit=0);
 void rpcWire(const QString&,const QByteArray&,std::function<void(CoreRpcResult,QByteArray)>,bool wallet,int timeoutMs,const QString& walletName,CoreRpcChannel channel=CoreRpcChannel::General,qsizetype responseLimit=0);
 void auditRpc(const QString&,const QJsonArray&,std::function<void(QJsonValue,QString)>);
 void inspectRpc(const QString&,const QJsonArray&,std::function<void(CoreRpcResult)>,int timeoutMs=CoreInspectionTimeoutMs);
 void inspectFailed(const QString& operation,const CoreRpcResult&);
 WalletManager* walletManager_{};
 QString root_,runtimeDirectory_;CoreProfile profile_;CoreRpcChannels network_;
 qint64 pid_{};void* processHandle_{};
 std::unique_ptr<QLockFile> ownershipLock_;
 QString processBirth_;
  std::vector<std::unique_ptr<PeerBootstrap>> peerBootstraps_;
  bool noPeerTunnel_{};
  bool entryPointCaughtUp_{};
  std::optional<KnownNeighbours> neighbours_; // only a node that meets its peers directly
  PeersAhead peersAhead_; // last answer of the peers of this Core, see projectPeerSynchronization
 quint64 identityGeneration_{};
 CoreEpoch epoch() const{return {pid_,processBirth_,identityGeneration_};}
 CoreEpoch corpusEpoch_{};
 std::optional<bool> corpusApplied_;
 bool corpusSupported_{},corpusMayBeEnabled_{},corpusChanging_{},corpusLegacy_{};
 QTimer clock_;QFutureWatcher<CoreProfilePreparation> verifier_;
 std::shared_ptr<std::atomic_bool> snapshotCancelled_;
 QPointer<QNetworkReply> snapshotReply_;
 CoreLinkState linkState_{CoreLinkState::Starting};
 QString linkDetail_;
 bool checking_{},connected_{},served_{},launching_{},stopping_{},stopWanted_{},stopAccepted_{},allowNew_{},orphanedStart_{};
 bool managedUpgradePending_{},restartAfterManagedUpgrade_{};
 // Gold 551f12d3 return to the network after Core 1.0.28 forks (19 Dec 2026).
 // One -reindex-chainstate start per Core executable after an exact startup
 // recheck refusal; marker in runtimeDirectory_, never in wallet-core.json.
 bool reindexChainstateNextLaunch_{};
 static constexpr auto RecheckRebuildMarker="core-recheck-rebuild.json";
 bool recheckRebuildAlreadyTried()const;
 bool rememberRecheckRebuild();
 void repairJournal(const QString&);
 std::unique_ptr<RefusedBranchGuard> refusedGuard_;std::unique_ptr<StrandedForkGuard> forkGuard_;quint64 forkGuardGeneration_{};
 QElapsedTimer managedUpgradeRetry_;
 CoreEpoch ticketDomainOwner_;
 QJsonObject ticketDomain_;
 QPointer<ChainBootstrapImport> chainBootstrap_;
 std::optional<CoreEpoch> chainBootstrapAttempt_;
 CoreRpcDiagnosticHistory diagnosticRpcHistory_;
 bool walletChecking_{},walletReady_{};
 // UI/application network context is immutable; profiles cannot select it.
 social::RpcQueue* socialRpcQueue_{};
 const QString expectedChain_;
};
}
