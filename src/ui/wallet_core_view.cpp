#include "app/horizon_gold_host_config.h"
#include "app/horizon_user_paths.h"
#include "ui/wallet_console_view.h"
#include "ui/loading_outline.h"
#include "wallet/exact_rpc_money.h"
#include "ui/wallet_core_view.h"
#include "ui/tab_pages.h"
#include "ui/wallet_account_panel.h"
#include "ui/wallet_backup_dialog.h"
#include "ui/wallet_peers_view.h"
#include "ui/wallet_management_panel.h"
#include "ui/component_versions_dialog.h"
#include "wallet/setup_deployment.h"
#include "wallet/existing_wallet_discovery.h"
#include "wallet/managed_core_profile.h"
#include "wallet/core_bundle.h"
#include "wallet/runtime_paths.h"
#include "ui/audit_explorer_view.h"
#include "ui/block_explorer_view.h"
#include "ui/vanity_view.h"
#include "wallet/core_runtime.h"
#include "wallet/wallet_manager.h"
#include "wallet/chain_bootstrap_import.h"
#include "ui/network_metrics_view.h"
#include "ui/panel_style.h"
#include "ui/wallet_style.h"
#include "wallet/difficulty_history_feed.h"
#include "ui/render/horizon_coin_navigation.h"
#include <memory>
#include <QWidget>
#include <QWindow>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QLineEdit>
#include <QFrame>
#include <QTabWidget>
#include <QDateTime>
#include <QGuiApplication>
#include <QRegularExpression>
#include <QFormLayout>
#include <QGridLayout>
#include <QMessageBox>
#include <QDialog>
#include <QClipboard>
#include <QScrollArea>
#include <QLocale>
#include <QTimer>
#include <QElapsedTimer>
#include <QPointer>
#include <QButtonGroup>
#include <QShortcut>
#include <QHash>
#include <QStackedWidget>
#include <QTableWidget>
#include <QHeaderView>
#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrentRun>
#include <QLibrary>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QCryptographicHash>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
namespace pgn::ui {
namespace {
#ifdef Q_OS_WIN
void hideOwnedCoreWindows(qint64 pid){
 EnumWindows([](HWND window,LPARAM value)->BOOL{
  DWORD owner=0;GetWindowThreadProcessId(window,&owner);
  if(owner==static_cast<DWORD>(value)&&GetWindow(window,GW_OWNER)==nullptr&&IsWindowVisible(window))ShowWindowAsync(window,SW_HIDE);
  return TRUE;
 },static_cast<LPARAM>(pid));
}
#endif
class WalletCoreView final : public QWidget {
public:
 std::function<void(QString)> startupAttention;
 WalletPeersView* networkPeers{};
 pgn::wallet::CoreRuntime* networkRuntime()const{return runtime_;}
 std::optional<pgn::wallet::GoldBlockReading> goldBlockReading(const pgn::wallet::ChainObservation& tip,const QDateTime& now)const{
  return goldStatus_.reading(tip,now);
 }
 void observeNetworkMetrics(QWidget* owner,std::function<void(const QJsonObject&,const QString&)> receive){metrics_->subscribe(owner,std::move(receive));}
 void observeGatewaySearch(const QString& tip,const QJsonObject& sample){metrics_->observeGatewaySearch(tip,sample);}
 NetworkMetricsHub* networkMetrics()const{return metrics_;}
 void inspectBlock(const QString& hash){if(networkPages_)networkPages_->setCurrentWidget(networkExplorer_);networkExplorer_->inspectHash(hash); }
 void inspectReference(const QString& reference){if(networkPages_)networkPages_->setCurrentWidget(networkExplorer_);networkExplorer_->inspect(reference);}
 explicit WalletCoreView(const QString& root,WalletObservationSink observe,bool testnet,
                        WalletAccountRequest protectedWallet,bool hasProtectedWallet,QWidget* parent=nullptr)
  : QWidget(parent),miningRequest_(std::move(protectedWallet)) {
  setObjectName("pgn-wallet-core-view");setProperty("pgn_wallet_frontend_loaded",false);
  auto* layout=new QVBoxLayout(this);layout->setContentsMargins(0,0,0,0);layout->setSpacing(0);
  auto* header=new QWidget(this);header->setStyleSheet(WalletAccountStyle());
  auto* headerBox=new QVBoxLayout(header);headerBox->setContentsMargins(20,8,20,4);layout->addWidget(header);
  auto* heading=new QLabel("PGN WALLET",this);
  heading->setStyleSheet("font:600 15px 'Segoe UI';letter-spacing:1px;color:#e8fffb");auto* headingRow=new QHBoxLayout;headingRow->addWidget(heading);headingRow->addStretch();auto* manageWallets=new QPushButton("Manage wallets…");manageWallets->setObjectName("pgn-wallet-manage");headingRow->addWidget(manageWallets);headerBox->addLayout(headingRow);
  status_=new QLabel("Connecting to PGN Core…",this);
  status_->setStyleSheet("color:#ffad4a;font:13px 'Segoe UI'");status_->setWordWrap(true);headerBox->addWidget(status_);
  auto* workspace=new QTabWidget(this);workspace->setObjectName("pgn-wallet-subtabs");auto* const pages=tabPages(workspace);
  auto* walletPage=new QWidget(pages);
  auto* walletPageBox=new QVBoxLayout(walletPage);walletPageBox->setContentsMargins(0,0,0,0);
  auto* walletPages=new QStackedWidget(walletPage);walletPages->setObjectName("pgn-wallet-pages");
  auto* walletScroll=new QScrollArea(walletPages);walletScroll->setObjectName("pgn-wallet-content-scroll");
  walletScroll->setWidgetResizable(true);walletScroll->setFrameShape(QFrame::NoFrame);
  auto* walletContent=new QWidget(walletScroll->viewport());viewport_=new QVBoxLayout(walletContent);viewport_->setContentsMargins(0,0,0,0);
  walletScroll->setWidget(walletContent);
  walletPageBox->addWidget(walletPages);walletPages->addWidget(walletScroll);
  auto* managementScroll=new QScrollArea(walletPages);managementScroll->setObjectName("pgn-wallet-management-scroll");
  managementScroll->setWidgetResizable(true);managementScroll->setFrameShape(QFrame::NoFrame);
  managementScroll->setAlignment(Qt::AlignTop);
  auto* managementContent=new QWidget(managementScroll->viewport());auto* managementBox=new QVBoxLayout(managementContent);
  managementBox->setContentsMargins(20,8,20,16);managementBox->setSpacing(10);
  auto* backToOverview=new QPushButton("← Back to overview");backToOverview->setObjectName("pgn-wallet-overview");
  backToOverview->setAccessibleName("Back to overview");backToOverview->setToolTip("Back to overview (Alt+Left)");
  headingRow->addWidget(backToOverview);backToOverview->hide();setTabOrder(manageWallets,backToOverview);managementScroll->setWidget(managementContent);  // where "Manage wallets…" was
  walletPages->addWidget(managementScroll);walletPages->setCurrentIndex(0);
  connect(manageWallets,&QPushButton::clicked,this,[walletPages,backToOverview]{
   walletPages->setCurrentIndex(1);backToOverview->setFocus(Qt::OtherFocusReason);
  });
  connect(backToOverview,&QPushButton::clicked,this,[walletPages,manageWallets]{
   walletPages->setCurrentIndex(0);manageWallets->setFocus(Qt::OtherFocusReason);
  });
  auto* backShortcut=new QShortcut(QKeySequence(Qt::ALT|Qt::Key_Left),managementScroll);
  backShortcut->setContext(Qt::WidgetWithChildrenShortcut);
  connect(backShortcut,&QShortcut::activated,backToOverview,&QPushButton::click);
  workspace->addTab(walletPage,"Wallet");
  runtime_=new pgn::wallet::CoreRuntime(root,this,testnet,pgn::wallet::coreRuntimeDirectory(root,testnet));metrics_=new NetworkMetricsHub([this](int span,auto consume){runtime_->readNetworkMetrics(span,std::move(consume));},this);metrics_->setFinestSpan(3600);
  networkPages_=new QTabWidget(pages);networkPages_->setObjectName("pgn-wallet-network-tabs");networkPages_->setStyleSheet(WalletTabStyle());auto* const networkIn=tabPages(networkPages_);networkExplorer_=new BlockExplorerView(runtime_,networkIn);networkPages_->addTab(networkExplorer_,"Block Explorer");networkPages_->addTab(networkPeers=networkPeers_=new WalletPeersView([runtime=QPointer(runtime_)](auto done){if(runtime)runtime->readPeerSnapshot(std::move(done));else done({},"Core is unavailable");},consoleWorkPeerReader(QPointer(runtime_)),networkIn),"Peers");networkPages_->addTab(new WalletConsoleView([runtime=QPointer(runtime_)](QString method,QByteArray params,bool wallet,auto done){if(runtime)runtime->consoleRequest(method,params,wallet,std::move(done));else done({},"Core is unavailable");},networkIn),"Console");if(!testnet)networkPages_->addTab(new AuditExplorerView(runtime_,networkIn),"Audit reports");
  // Difficulty of every block, read from this node's own headers and kept beside the wallet runtime:
  // the difficulty band under the wallet's network chart draws them (the Difficulty sub-tab is gone, Beta 137).
  difficultyStore_=std::make_unique<pgn::wallet::DifficultyHistoryStore>(runtime_->runtimeDirectory()+"/difficulty-history.sqlite");
  difficultyFeed_=new pgn::wallet::DifficultyHistoryFeed(difficultyStore_.get(),{
    [runtime=QPointer(runtime_)](int height,auto done){if(runtime)runtime->readBlockHash(height,std::move(done));else done({},"Core is unavailable");},
    [runtime=QPointer(runtime_)](const pgn::wallet::ChainObservation& anchor,const QString& hash,auto done){
     if(runtime)runtime->readDifficultyHeader(anchor,hash,std::move(done));else done({},"Core is unavailable",{});
    }},this);
  difficultyFeed_->onPublished=[this](const pgn::wallet::DifficultySummary& summary){
   metrics_->observeDifficultyArchive(difficultyStore_->file(),summary);
  };
  workspace->addTab(networkPages_,"Explorer");
   const auto genesis=pgn::wallet::installedCoreGenesis(root,testnet);
   auto* walletManager=runtime_->walletManager();
   walletManager->setPreferencesContext(genesis,runtime_->runtimeDirectory()+"/wallet-view.json");
   management_=new WalletManagementPanel(walletManager,managementContent,genesis);
   managementBox->addWidget(management_,1);
   management_->onComponents=[this,root,testnet]{
    if(openUpdates_){openUpdates_();return;}
    if(componentDialog_){componentDialog_->show();componentDialog_->raise();componentDialog_->activateWindow();return;}
    componentDialog_=new ComponentVersionsDialog(walletComponentVersionsContext(root,runtime_->runtimeDirectory(),testnet),this);
    componentDialog_->setAttribute(Qt::WA_DeleteOnClose);componentDialog_->open();
   };
   // The published bootstrap belongs to one old testnet chain; on any other chain the panel stays hidden.
   if(testnet&&genesis==pgn::wallet::ChainBootstrapGenesis){
    management_->onChainBootstrap=[this]{runtime_->applyChainBootstrap();};
    const QPointer<WalletManagementPanel> panel(management_);
    runtime_->onChainBootstrapProgress=[panel](qint64,const QString& status,bool finished){
     if(panel)panel->setChainBootstrapStatus(status,finished);
    };
   }
   const auto presentSetup=[this]{
    QFile file(runtime_->runtimeDirectory()+"/wallet-core.json");QJsonObject config;
    if(file.open(QIODevice::ReadOnly)&&file.size()<=32768)config=QJsonDocument::fromJson(file.readAll()).object();
    QFile pending(runtime_->runtimeDirectory()+"/wallet-pending-setup.json");QString scheduled;
    if(pending.open(QIODevice::ReadOnly)&&pending.size()<=40000)scheduled=QJsonDocument::fromJson(pending.readAll()).object().value("profile").toObject().value("data_directory").toString();
    management_->present(config.value("chain").toString(),config.value("data_directory").toString(),
                         !config.isEmpty(),QFileInfo::exists(pending.fileName()),scheduled,
                         config.value("wallet").toString(),config.value("wallet_disabled").toBool(),
                         config.value("wallet_directory").toString());
   };presentSetup();
   management_->onCancelChange=[this,presentSetup]{
    const auto path=runtime_->runtimeDirectory()+"/wallet-pending-setup.json";
    if(QFileInfo::exists(path)&&!QFile::remove(path)){status_->setText("Pending folder change could not be cancelled. Core and wallet data remain in their current folder.");return;}
    presentSetup();status_->setText("Pending folder change cancelled. The current Core folder is unchanged.");
   };
   // Opens the management page, and the Wallet tab, only when the user must act.
   const auto askUser=[this,workspace,walletPages](const QString& reason){
    status_->setText(reason);
    if(protectedAccountSelected_||property("pgn_wallet_setup_required").toBool()||
       QFileInfo::exists(runtime_->runtimeDirectory()+"/wallet-core.json"))return;
    management_->showCoreSettings();
    setProperty("pgn_wallet_setup_required",true);workspace->setCurrentIndex(0);walletPages->setCurrentIndex(1);
    if(startupAttention)startupAttention(reason);
   };
   management_->onApplySetup=[this,root,testnet,presentSetup,askUser](const pgn::wallet::WalletSetupSelection& choice){
    if(setupOpen_)return;setupOpen_=true;status_->setText("Checking PGN Core files…");
    const auto existingNetwork = management_->existingNetworkSettings();
    auto* verification=new QFutureWatcher<pgn::wallet::CoreBundle>(this);
    connect(verification,&QFutureWatcher<pgn::wallet::CoreBundle>::finished,this,[this,root,testnet,presentSetup,askUser,verification,choice,existingNetwork]{
     const auto bundle=verification->result();verification->deleteLater();
     if(!bundle.error.isEmpty()){setupOpen_=false;management_->finishSetup(bundle.error);askUser(bundle.error);return;}
     QFile current(runtime_->runtimeDirectory()+"/wallet-core.json");QByteArray base;
     if(current.exists()){
      if(!current.open(QIODevice::ReadOnly)||current.size()>32768){setupOpen_=false;management_->finishSetup("Current Core settings could not be read.");return;}base=current.readAll();
     }
     if (existingNetwork && !base.isEmpty()) {
      setupOpen_=false;
      const QString error="Core settings changed while setup was open. Reopen setup.";
      management_->finishSetup(error);
      status_->setText(error);
      return;
     }
     int loopbackP2pPort = 0;
     if (existingNetwork && testnet) {
      const auto directory=QDir(app::mutableDataRoot(root)).filePath(QStringLiteral("runtime/gold-gateway"));
      const auto config=app::readGoldHostConfig(directory,bundle.deployment.value("genesis_hash").toString());
      loopbackP2pPort=config.value("p2p_loopback_port").toInt();
     }
     auto deployment=bundle.deployment;
     if(!base.isEmpty()){
      const auto profile=QJsonDocument::fromJson(base).object();
      // Reopening the same Core keeps its network settings. The configured
      // panel offers no port, peer or local-listener controls to override them.
      const bool sameCore=choice.existing&&pgn::wallet::sameFolder(profile.value("data_directory").toString(),choice.dataDirectory);
      if(sameCore||profile.value("wallet_disabled").toBool()!=choice.walletDisabled){
       for(const auto* key:{"rpc_port","peer_port","peers","p2p_loopback_only","wallet_disabled"})
        deployment.insert(key,profile.value(key));
      }
     }
     const auto selection=pgn::wallet::selectedWalletDeployment(deployment,choice,root,existingNetwork,loopbackP2pPort);
     const auto error=!selection.error.isEmpty()?selection.error:base.isEmpty()?pgn::wallet::publishWalletSetup(runtime_->runtimeDirectory(),selection):pgn::wallet::stageWalletSetupChange(runtime_->runtimeDirectory(),selection,base);
     setupOpen_=false;management_->finishSetup(error);if(!error.isEmpty()){askUser(error);return;}presentSetup();
     setProperty("pgn_wallet_setup_required",false);
     if(base.isEmpty())launchCore();
     else status_->setText("Folder change saved. Pause mining and audits, then shut down PGN Core normally. The selection applies only after the owned Core has stopped and Horizon starts again.");
    });
    verification->setFuture(QtConcurrent::run([root,testnet]{return pgn::wallet::readCoreBundle(root,testnet?QString("test"):QString("main"));}));
   };
  layout->addWidget(workspace,1);
  // No "Refresh network graphs" button (Alex, 9 Dec: useless): the graphs refresh by themselves on a timer
  // and each time their page is shown (NetworkMetricsHub).
  QWidget* accountPicker=nullptr;
  if(miningRequest_){
   accountPicker=new QWidget(header);
   accountPicker->setObjectName("pgn-wallet-account-picker");
   accountPicker->setStyleSheet(QStringLiteral(
    "QPushButton{min-height:26px;padding:0 12px;}"
    "QPushButton:checked{background:#0c2a2c;border-color:#69efc5;color:#e8fffb;}"));
   auto* pickerRow=new QHBoxLayout(accountPicker);pickerRow->setContentsMargins(0,0,0,0);pickerRow->setSpacing(6);
   auto* picked=new QButtonGroup(this);picked->setExclusive(true);
   const auto choice=[&](const char* name,const char* object,const char* about){
    auto* button=new QPushButton(name);button->setObjectName(object);button->setCheckable(true);button->setToolTip(about);
    button->setAccessibleDescription(about);
    picked->addButton(button);pickerRow->addWidget(button);return button;
   };
   showMining_=choice("Mining wallet","pgn-wallet-show-mining","View your mining rewards and payments.");
   showCore_=choice("PGN Core wallet","pgn-wallet-show-core","View the selected PGN Core wallet.");
   headingRow->insertWidget(1,accountPicker);headingRow->insertSpacing(1,16);
  }
  placeholder_=new QLabel("Connecting the verified native wallet…",this);
  qobject_cast<QLabel*>(placeholder_)->setWordWrap(true);
  viewport_->addWidget(placeholder_,1);
  workspace->addTab(createVanityView(root,runtime_,{},testnet,pages),"Vanity");
  const auto contextualHeader=[heading,manageWallets,backToOverview,workspace,walletPages,accountPicker](int){const int page=workspace->currentIndex();const bool managing=page==0&&walletPages->currentIndex()==1;heading->setText(managing?"Wallet management":"PGN WALLET");heading->setVisible(page==0);manageWallets->setVisible(page==0&&!managing);backToOverview->setVisible(managing);if(accountPicker)accountPicker->setVisible(page==0&&!managing);};connect(workspace,&QTabWidget::currentChanged,this,contextualHeader);connect(walletPages,&QStackedWidget::currentChanged,this,contextualHeader);contextualHeader(workspace->currentIndex());
  auto* navigation=HorizonCoinNavigation(workspace,{
   {"01 WALLET","BALANCES + PAYMENTS",TabIcon::Coins},{"02 NETWORK","BLOCKS + ACTIVITY",TabIcon::Network},
   {"03 VANITY","PERSONAL ADDRESS",TabIcon::Vanity}},this);
  navigation->setProperty("pgn_navigation_role","wallet");layout->insertWidget(0,navigation);

  accountPanel_=new WalletAccountPanel([this](const QString& method,const QJsonArray& args,auto done){runtime_->walletRequest(method,args,std::move(done));},
   [this]{return runtime_->connected()&&!runtime_->walletManager()->busy();},metrics_,testnet,false,walletContent);
  // Rewards go to the Mining wallet as soon as the network has one, even before its key is made on this computer
  // (the first mining start makes it): the warnings must not wait for the next start of Horizon.
  const bool miningWallet=bool(miningRequest_);
  accountPanel_->onBackup=[this,miningWallet](const QString& wallet){backUpWallet(wallet,miningWallet);};
  accountPanel_->lastBackup=[this](const QString& wallet){
   const auto genesis=runtime_->networkGenesis();
   if(genesis.isEmpty())return QString{};
   if(!backupGenesis_||*backupGenesis_!=genesis){
    backupGenesis_=genesis;
    backups_.clear();
    for(const auto& record:pgn::wallet::walletBackupRecords(runtime_->walletBackupJournal())){
     const auto row=record.toObject();
     if(row.value("genesis")!=genesis||!row.value("wallet").isString())continue;
     const auto name=row.value("wallet").toString();
     const auto at=QDateTime::fromString(row.value("at").toString(),Qt::ISODate);
     if(at.isValid()&&!backups_.contains(name))backups_.insert(name,at.toLocalTime().toString("yyyy-MM-dd HH:mm"));
    }
   }
   return backups_.value(wallet);
  };
  networkPeers_->setAct([runtime=QPointer(runtime_)](const QString& method,const QJsonArray& params,std::function<void(QJsonValue,QString)> done){
   static const QStringList acts{"disconnectnode","setban","listbanned"};
   if(!runtime||!acts.contains(method)){done({},"Core is unavailable");return;}
   runtime->consoleRequest(method,QJsonDocument(params).toJson(QJsonDocument::Compact),false,[done](QByteArray raw,QString error){
    const auto answer=QJsonDocument::fromJson(raw).object();
    if(error.isEmpty()&&answer.value("error").isObject())error=answer.value("error").toObject().value("message").toString("Core RPC error");
    done(answer.value("result"),error);});});
  accountPanel_->onShowBlock=[this,workspace](const QString& hash){workspace->setCurrentWidget(networkPages_);inspectBlock(hash);};
  // The Explorer keeps every reward it has read beside the node; the wallet only reads that file.
  accountPanel_->earnings()->source=[this]{const auto genesis=runtime_->networkGenesis();
   return std::pair(genesis.isEmpty()?QString{}:QDir(runtime_->runtimeDirectory()).filePath(genesis.left(16)+"-rewards.sqlite"),genesis);};
  accountPanel_->setMiningWalletPresent(miningWallet);
  management_->onBackup=accountPanel_->onBackup;
  management_->lastBackup=accountPanel_->lastBackup;
  management_->setDefaultMiningMain(hasProtectedWallet);
  management_->setMiningWalletPresent(miningWallet);
  accountPanel_->setEnabled(false);viewport_->addWidget(accountPanel_,1);placeholder_->hide();
  if(accountPicker){
   connect(showMining_,&QPushButton::clicked,this,[this]{chooseAccount(true);});
   connect(showCore_,&QPushButton::clicked,this,[this]{chooseAccount(false);});
  }
  const bool startOnMining=walletManager->isMiningMain()||(!walletManager->mainWallet()&&hasProtectedWallet);
  chooseAccount(startOnMining);
  management_->onShowMiningWallet=[this,walletPages]{chooseAccount(true);walletPages->setCurrentIndex(0);};
  management_->onShowCoreWallet=[this,walletPages]{chooseAccount(false);walletPages->setCurrentIndex(0);};
  walletManager->onMainChanged=[this,walletManager]{chooseAccount(walletManager->isMiningMain());};
  walletManager->onDisplayedWalletClosed=[this,walletManager]{
   if(protectedAccountSelected_)return;
   const auto main=walletManager->mainWallet();
   const bool hasCoreMain=main&&walletManager->displayWallet()==*main&&walletManager->isLoaded(*main);
   chooseAccount(!hasCoreMain&&bool(miningRequest_));
  };
  displayGeneration_=walletManager->displayGeneration();
  walletManager->onChanged=[this,walletManager]{
   management_->refresh();
   const bool previouslyEnabled=accountPanel_->isEnabled();
   const auto generation=walletManager->displayGeneration();
   if(generation!=displayGeneration_){
    displayGeneration_=generation;
    if(!protectedAccountSelected_)accountPanel_->resetDisplayedWallet();
   }
   updateAccountAvailability();
   if(accountPanel_->isEnabled()&&!previouslyEnabled)accountPanel_->refreshWallet();
  };
  setProperty("pgn_core_link_state","starting");
  runtime_->onLinkState=[this](pgn::wallet::CoreLinkState state,const QString& detail){
   const auto key=pgn::wallet::coreLinkKey(state);
   setProperty("pgn_core_link_state",key);setProperty("pgn_core_link_detail",detail);
   networkExplorer_->nodeLink(state);
   auto history=property("pgn_core_link_transitions").toJsonArray();
   const QJsonObject event{{"state",key},{"detail",detail},{"observed_utc",QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)}};
   history.append(event);
   while(history.size()>32)history.removeFirst();
   setProperty("pgn_core_link_transitions",history);
   auto startup=property("pgn_core_first_transitions").toJsonArray();
   if(startup.size()<16&&!property("pgn_core_first_ready").toBool()){
    startup.append(event);
    setProperty("pgn_core_first_transitions",startup);
   }
   if(state==pgn::wallet::CoreLinkState::Ready)setProperty("pgn_core_first_ready",true);
   if(state==pgn::wallet::CoreLinkState::Rejected){
    management_->showConnectionIssue(detail);
    setProperty("pgn_wallet_setup_required",!protectedAccountSelected_);
    if(!protectedAccountSelected_){
     management_->showCoreSettings();
     if(auto* pages=findChild<QStackedWidget*>("pgn-wallet-pages"))pages->setCurrentIndex(1);
     if(startupAttention)startupAttention(detail);
    }
   }
   accountPanel_->setEnabled(protectedAccountSelected_||
       (state==pgn::wallet::CoreLinkState::Ready&&runtime_->displayWalletReady()&&!runtime_->walletManager()->busy()));
  };
  runtime_->onObservation=[this,observe=std::move(observe)](const auto& anchor){
   setProperty("pgn_chain_size_bytes",anchor?runtime_->property("pgn_chain_size_bytes"):QVariant{});
   if(anchor&&goldStatus_.observe(*anchor))networkDone_.clear();
   if(observe)observe(anchor);
   if(anchor)networkExplorer_->nodeAnswered();
   const bool catchingUp=anchor&&anchor->synchronizing.value_or(false);
   // The node downloads its blocks first: its pages are read now and then until it is up to date, then at every block.
   const bool readPages=!catchingUp||!networkRead_.isValid()||networkRead_.elapsed()>=NetworkMetricsHub::CatchingUpPauseMs;
   if(readPages){
    networkRead_.start();
    refreshBlockStorage(anchor);
    if(anchor&&anchor->tipHash!=networkDone_&&!networkBusy_)refreshNetwork(anchor->owner);
   }
   if(anchor)metrics_->observeTip(anchor->genesis,anchor->tipHash,anchor->height,catchingUp);
   if(anchor)difficultyFeed_->observe(*anchor);
  };
  runtime_->onStatus=[this](const QString& text){const bool unconfigured=!QFileInfo::exists(runtime_->runtimeDirectory()+"/wallet-core.json");const auto setupError=management_->setupError();status_->setText(unconfigured?(!setupError.isEmpty()?setupError:setupOpen_?QString("Checking PGN Core files…"):QString("No wallet is connected yet. Open PGN Core in Wallet management to set up a node.")):text);status_->setStyleSheet(runtime_->connected()?"color:#69efc5;font:11px monospace":"color:#ffbd69;font:11px monospace");};
   runtime_->onReady=[this,presentSetup](qint64){setProperty("pgn_wallet_setup_required",false);presentSetup();attachClock_.start();attach();updateAccountAvailability();accountPanel_->refreshWallet();metrics_->refresh();};
  runtime_->onStopped=[this]{attachClock_.stop();accountPanel_->setEnabled(protectedAccountSelected_);setProperty("pgn_wallet_embedded",false);setProperty("pgn_wallet_frontend_loaded",false);};
  attachClock_.setInterval(500);connect(&attachClock_,&QTimer::timeout,this,[this]{attach();});
  const bool needsSetup=!QFileInfo::exists(runtime_->runtimeDirectory()+"/wallet-core.json");
  setProperty("pgn_wallet_setup_required",false);
  if(needsSetup){
   // Horizon first opens the existing wallet or creates the node by itself: nothing is asked meanwhile
   // (Robert, 17 Dec 2026: on a new chain the app opened on the Wallet tab with nothing to do there).
   // Recover only a single existing default wallet. Saved/custom profiles
   // follow the unchanged normal Core lifecycle above.
   QTimer::singleShot(0,this,[this,root,testnet,presentSetup,askUser,walletPages]{
    setupOpen_=true;management_->setEnabled(false);status_->setText("Looking for an existing PGN wallet…");
    auto* discovery=new QFutureWatcher<pgn::wallet::ExistingWalletDiscovery>(this);
    connect(discovery,&QFutureWatcher<pgn::wallet::ExistingWalletDiscovery>::finished,this,[this,discovery,presentSetup,askUser,walletPages]{
     const auto result=discovery->result();discovery->deleteLater();setupOpen_=false;management_->setEnabled(true);
     if(QFileInfo::exists(runtime_->runtimeDirectory()+"/wallet-core.json")){presentSetup();launchCore();return;}
     if(!result.found){
      management_->finishSetup(result.notice);
      // Nothing to open and nothing to warn about: create the node in the suggested folder now,
      // exactly as the button would. Without this, Full Node waited forever on a click (Robert, 7 Dec).
      if(result.notice.isEmpty()&&management_->createSuggested()){status_->setText("Creating your PGN node in the suggested folder…");return;}
      askUser(result.notice.isEmpty()?QString("No existing wallet found. Create a wallet below, or open an existing Core folder."):result.notice);return;
     }
     const auto error=pgn::wallet::publishWalletSetup(runtime_->runtimeDirectory(),result.setup);
     management_->finishSetup(error);if(!error.isEmpty()){askUser(error);return;}
     presentSetup();setProperty("pgn_wallet_setup_required",false);walletPages->setCurrentIndex(0);status_->setText(result.notice);launchCore();
    });
    const auto bundleRoot=pgn::wallet::managedCoreBundleRoot(root,QCoreApplication::applicationDirPath());
    discovery->setFuture(QtConcurrent::run([bundleRoot,testnet]{return pgn::wallet::prepareDefaultExistingWallet(bundleRoot,testnet?QString("test"):QString("main"));}));
   });
  }
  else launchCore(); // its program is checked in the background while the window is built
 }
 // The feed keeps a raw pointer to the store: it goes first, before the store (a member) and
 // before runtime_ (a child), so no late Core answer can reach a destroyed store (audit W2).
 ~WalletCoreView() override { delete difficultyFeed_; difficultyFeed_=nullptr; }
 void setOpenUpdates(std::function<void()> open){openUpdates_=std::move(open);}
 void setCoreClosing(bool closing){coreClosing_=closing;}
 bool coreClosing()const{return coreClosing_;}
 // The backup of the window, for a command: the same copy, the same checks, and what must be said about the file.
 void backUpTo(QString place,std::function<void(QJsonObject)> consume){
  const auto refuse=[consume](const QString& reason){consume({{"done",false},{"reason",reason}});};
  if(!runtime_->displayWalletReady())return refuse("The wallet isn't open in PGN Core yet. Try again in a moment.");
  const auto name=runtime_->walletManager()->displayWallet();
  if(QFileInfo(place).isDir())place=QDir(place).filePath(pgn::wallet::walletBackupFileName(name,runtime_->chainName(),QDateTime::currentDateTime()));
  runtime_->readOpenWallet(name,[self=QPointer(this),name,place,consume,refuse](QJsonValue read,QString error){
   if(!self)return;
   if(!error.isEmpty())return refuse(error);
   const auto info=read.toObject();
   self->runtime_->backupWallet(name,place,[self,info,consume,refuse](QJsonValue value,QString failure){
    if(!failure.isEmpty())return refuse(failure);
    auto copy=value.toObject();
    copy.insert("done",true);copy.insert("encrypted",info.contains("unlocked_until"));
    copy.insert("keys",info.value("private_keys_enabled").toBool(true));copy.insert("mining_wallet",self&&bool(self->miningRequest_));
    if(self){self->backupGenesis_.reset();self->accountPanel_->presentIdentity();self->management_->refresh();}
    consume(copy);
   });
  });
 }
private:
 void launchCore(){if(!coreClosing_)runtime_->launch();}
 bool coreClosing_{};
 void chooseAccount(bool mining){
  mining=mining&&bool(miningRequest_);
  setProperty("pgn_wallet_showing_mining",mining);
  if(showMining_)(mining?showMining_:showCore_)->setChecked(true);
  if(mining==protectedAccountSelected_)return;
  protectedAccountSelected_=mining;
  if(mining){
   accountPanel_->selectProvider([this](const QString& method,const QJsonArray& args,auto done){
    const bool firstHistoryPage=method!="listtransactions"||args.size()<3||args.at(2).toInt()==0;
    miningRequest_(method,args,[self=QPointer(this),method,firstHistoryPage,done=std::move(done)](QJsonValue value,QString error){
     if(!self)return;
     if(firstHistoryPage)self->observeMiningWallet(method,value,error);
     done(std::move(value),std::move(error));
    });
   },[]{return true;},true);
  }else{
   accountPanel_->selectProvider(
       [this](const QString& method,const QJsonArray& args,auto done){runtime_->walletRequest(method,args,std::move(done));},
       [this]{return runtime_->connected()&&!runtime_->walletManager()->busy();},false);
  }
  updateAccountAvailability();
  presentMiningWallet();
 }
 void presentMiningWallet(){
  management_->setMiningWalletDetails(miningAddress_,protectedAccountSelected_,miningAvailable_,miningImmature_,miningLastOperation_,miningPending_);
  management_->setMiningWalletActivity(miningTransactions_,miningBalanceHistory_);
 }
 // Project the public answers already read by the Mining overview. Opening management
 // never needs to open the protected provider's vault just to populate the table.
 void observeMiningWallet(const QString& method,const QJsonValue& value,const QString& error){
  if(method=="listreceivedbyaddress"){
   const auto rows=value.toArray();
   miningAddress_=error.isEmpty()&&!rows.isEmpty()?rows.first().toObject().value("address").toString():QString{};
  }else if(method=="getbalances"){
   const auto balance=error.isEmpty()?value.toObject().value("mine").toObject():QJsonObject{};
   readWalletRewardConfirmations(balance);
   miningAvailable_=pgn::wallet::exactAtomicField(balance,"trusted");
   miningImmature_=pgn::wallet::exactAtomicField(balance,"immature");
   miningPending_=pgn::wallet::exactAtomicField(balance,"untrusted_pending");
   if(miningAvailable_)pgn::wallet::recordManagementWalletBalance(
       miningBalanceHistory_,QDateTime::currentSecsSinceEpoch(),*miningAvailable_);
  }else if(method=="listtransactions"){
   miningTransactions_=error.isEmpty()?pgn::wallet::managementWalletActivity(value.toArray()):QJsonArray{};
   qint64 latest=0;
   if(error.isEmpty())for(const auto& item:value.toArray())latest=qMax(latest,item.toObject().value("time").toInteger());
   miningLastOperation_=latest>0?QDateTime::fromSecsSinceEpoch(latest).toLocalTime().toString("yyyy-MM-dd HH:mm"):QString{};
  }else return;
  presentMiningWallet();
 }
 void backUpWallet(const QString& wallet,bool miningWallet){
  WalletBackupService service;
  service.read=[runtime=QPointer(runtime_)](const QString& name,auto done){if(runtime)runtime->readOpenWallet(name,std::move(done));};
  service.save=[runtime=QPointer(runtime_)](const QString& name,const QString& file,auto done,auto written){if(runtime)runtime->backupWallet(name,file,std::move(done),std::move(written));};
  service.chain=runtime_->chainName();service.miningWallet=miningWallet;
  service.saved=[self=QPointer(this)]{
   if(!self)return;
   self->backupGenesis_.reset();self->accountPanel_->presentIdentity();self->management_->refresh();
  };
  (new WalletBackupDialog(std::move(service),wallet,this))->open();
 }
 void updateAccountAvailability(){
  accountPanel_->setEnabled(protectedAccountSelected_||
      (runtime_->displayWalletReady()&&!runtime_->walletManager()->busy()));
 }
 void refreshBlockStorage(const std::optional<pgn::wallet::ChainObservation>& anchor){
  if(!anchor){
   if(storageOwner_)++storageGeneration_;
   storageOwner_.reset();storageProbe_.invalidate();storageBusy_=storageUnsupported_=false;
   setProperty("pgn_native_block_storage",QVariant{});
   return;
  }
  if(!storageOwner_||!storageOwner_->matches(anchor->owner)){
   ++storageGeneration_;
   storageOwner_=anchor->owner;storageProbe_.invalidate();storageBusy_=storageUnsupported_=false;
   setProperty("pgn_native_block_storage",QVariant{});
  }
  const auto previous=property("pgn_native_block_storage").toJsonObject();
  if(storageBusy_||storageUnsupported_||previous.value("anchor_hash")==anchor->tipHash||
     (storageProbe_.isValid()&&!storageProbe_.hasExpired(15000)))return;
  storageProbe_.start();
  storageBusy_=true;
  const auto generation=++storageGeneration_;
  runtime_->readNativeBlockStorage(*anchor,previous,[this,generation](QJsonObject totals,QString error){
   if(generation!=storageGeneration_)return;
   storageBusy_=false;
   if(error.contains("Method not found",Qt::CaseInsensitive))storageUnsupported_=true;
   if(error.isEmpty())setProperty("pgn_native_block_storage",std::move(totals));
  });
 }


 void refreshNetwork(const pgn::wallet::CoreEpoch& owner){
  networkBusy_=true;
  const auto branch=goldStatus_.branch();
  runtime_->readNetworkSnapshot([this,owner,branch](QJsonObject state,QString error){
   networkBusy_=false;
   networkExplorer_->presentSnapshot(state,error);
   if(!error.isEmpty())return;
   goldStatus_.observeConfirmedState(state,owner,branch,QDateTime::currentDateTimeUtc());
   networkDone_=state.value("bestblockhash").toString();
   setProperty("pgn_network_block_rows",state.value("blocks"));
   setProperty("pgn_network_leases",state.value("leases"));
   setProperty("pgn_network_height",state.value("height"));
   setProperty("pgn_network_ticket_width",state.value("ticket_width").toString());
  },[this,owner](const QJsonObject& state){
   goldStatus_.observeState(state,owner,QDateTime::currentDateTimeUtc());
  });
 }
 void attach(){
  if(!runtime_->connected())return;
#ifdef Q_OS_WIN
  hideOwnedCoreWindows(runtime_->processId());
#endif
  setProperty("pgn_wallet_embedded",accountPanel_->window()==window());setProperty("pgn_wallet_embedded_pid",runtime_->processId());setProperty("pgn_wallet_frontend_loaded",true);setProperty("pgn_wallet_genuine_page_count",accountPanel_->pageCount());
 }
 pgn::wallet::CoreRuntime* runtime_{};QLabel* status_{};QWidget* placeholder_{};
 BlockExplorerView* networkExplorer_{};WalletPeersView* networkPeers_{};QTabWidget* networkPages_{};bool networkBusy_{};QString networkDone_;QElapsedTimer networkRead_;
 pgn::wallet::GoldBlockStatus goldStatus_;
 std::function<void()> openUpdates_;
 std::optional<QString> backupGenesis_;
 QHash<QString,QString> backups_;QVBoxLayout* viewport_{};WalletAccountPanel* accountPanel_{};WalletManagementPanel* management_{};QPointer<ComponentVersionsDialog> componentDialog_;bool setupOpen_{},protectedAccountSelected_{};quint64 displayGeneration_{};
 WalletAccountRequest miningRequest_;
 QPushButton *showMining_{},*showCore_{};
 QString miningAddress_,miningLastOperation_;
 std::optional<qint64> miningAvailable_,miningImmature_,miningPending_;
 QJsonArray miningTransactions_,miningBalanceHistory_;
 QTimer attachClock_;int attempts_{};

 NetworkMetricsHub* metrics_{};
 std::unique_ptr<pgn::wallet::DifficultyHistoryStore> difficultyStore_;
 pgn::wallet::DifficultyHistoryFeed* difficultyFeed_{};
 std::optional<pgn::wallet::CoreEpoch> storageOwner_;
 QElapsedTimer storageProbe_;
 bool storageBusy_{},storageUnsupported_{};
 quint64 storageGeneration_{};
};
}
QWidget* createWalletCoreView(const QString& root,WalletObservationSink observe,bool testnet,
                              WalletAccountRequest protectedWallet,bool hasProtectedWallet,QWidget* parent){
 return new WalletCoreView(root,std::move(observe),testnet,std::move(protectedWallet),hasProtectedWallet,parent);
}
QWidget* createLightWalletAccountView(WalletAccountRequest request,NetworkMetricsHub* metrics,bool testnet,QWidget* parent){
 auto* panel=new WalletAccountPanel(std::move(request),[]{return true;},metrics,testnet,true,parent);
 QTimer::singleShot(0,panel,[panel]{panel->refreshWallet();});
 return panel;
}
bool showProtectedWalletReceive(QWidget* widget){
 if(!widget)return false;
 if(auto* panel=dynamic_cast<WalletAccountPanel*>(widget)){
  panel->showReceivingSetup();
  return true;
 }
 auto* mining=widget->findChild<QPushButton*>("pgn-wallet-show-mining");
 auto* panel=dynamic_cast<WalletAccountPanel*>(widget->findChild<QWidget*>("pgn-wallet-account"));
 if(!mining||!panel)return false;
 if(auto* tabs=widget->findChild<QTabWidget*>("pgn-wallet-subtabs"))tabs->setCurrentIndex(0);
 if(auto* pages=widget->findChild<QStackedWidget*>("pgn-wallet-pages"))pages->setCurrentIndex(0);
 mining->click();
 panel->showReceivingSetup();
 return true;
}
void bindWalletUpdates(QWidget* widget,std::function<void()> open){if(auto* view=dynamic_cast<WalletCoreView*>(widget))view->setOpenUpdates(std::move(open));}
void readWalletTicketPage(QWidget* widget,int offset,std::function<void(QJsonObject,QString)> consume){if(auto* view=dynamic_cast<WalletCoreView*>(widget))view->networkRuntime()->readTicketPage(offset,std::move(consume));else consume({},"Wallet network view unavailable");}
pgn::wallet::CoreRuntime* walletNetworkRuntime(QWidget* widget){auto* view=dynamic_cast<WalletCoreView*>(widget);return view?view->networkRuntime():nullptr;}
void readWalletPublicTicketView(QWidget* widget,int offset,std::function<void(QJsonObject,QString)> consume){if(auto* view=dynamic_cast<WalletCoreView*>(widget))view->networkRuntime()->readPublicTicketView(offset,std::move(consume));else consume({},"Wallet network view unavailable");}
void readWalletPlacedTicketView(QWidget* widget,int offset,std::function<void(QJsonObject,QString)> consume){if(auto* view=dynamic_cast<WalletCoreView*>(widget))view->networkRuntime()->readPlacedTicketView(offset,std::move(consume));else consume({},"Wallet network view unavailable");}
void readWalletTicketDetails(QWidget* widget,const QString& id,std::function<void(QJsonObject,QString)> consume){if(auto* view=dynamic_cast<WalletCoreView*>(widget))view->networkRuntime()->readTicketDetails(id,std::move(consume));else consume({},"Wallet network view unavailable");}
void readWalletTicketNumber(QWidget* widget,const QString& id,std::function<void(QJsonObject,QString)> consume,
    std::function<void(QJsonObject)> summary){
 if(auto* view=dynamic_cast<WalletCoreView*>(widget))view->networkRuntime()->readTicketNumber(id,std::move(consume),std::move(summary));
 else consume({},"Wallet network view unavailable");
}
void readWalletTicketAtlas(QWidget* widget,const QString& start,const QString& end,int bins,std::function<void(QJsonObject,QString)> consume){if(auto* view=dynamic_cast<WalletCoreView*>(widget))view->networkRuntime()->readTicketAtlas(start,end,bins,std::move(consume));else consume({},"Wallet network atlas unavailable");}
void showWalletNetworkChart(QWidget* wallet){
 if(!wallet)return;
 if(auto* pages=wallet->findChild<QStackedWidget*>("pgn-wallet-pages"))pages->setCurrentIndex(0);
 if(auto* account=wallet->findChild<QWidget*>("pgn-wallet-account"))
  if(auto* balances=account->findChild<QTabWidget*>())balances->setCurrentIndex(0);
 auto* scroll=wallet->findChild<QScrollArea*>("pgn-wallet-content-scroll");
 auto* chart=wallet->findChild<QWidget*>("pgn-wallet-network-chart");
 if(scroll&&chart)scroll->ensureWidgetVisible(chart,0,8);
}
void openWalletAuditExplorer(QWidget* widget,QWidget* owner){
 auto* wallet=dynamic_cast<WalletCoreView*>(widget);
 if(wallet)openAuditExplorerDialog(owner,[wallet](QWidget* parent){return new AuditExplorerView(wallet->networkRuntime(),parent);});
}
void openAuditExplorerDialog(QWidget* owner,const std::function<QWidget*(QWidget*)>& createView){
 if(!owner)return;
 const QString name="pgn-network-audit-explorer-dialog";
 if(auto* existing=owner->findChild<QDialog*>(name,Qt::FindDirectChildrenOnly)){
    existing->show();existing->raise();existing->activateWindow();return;
 }
 auto* dialog=new QDialog(owner);
 dialog->setObjectName(name);
 dialog->setWindowTitle("Audit reports and auditor registry");
 dialog->resize(1000,680);
 auto* layout=new QVBoxLayout(dialog);
 layout->setContentsMargins(0,0,0,0);
 layout->addWidget(createView(dialog));
 dialog->show();
}
void readWalletAuditActivity(QWidget* widget,qint64 height,const QString& hash,const QJsonArray& watched,std::function<void(QJsonObject,QString)> consume){if(auto* view=dynamic_cast<WalletCoreView*>(widget))view->networkRuntime()->readAuditActivity(height,hash,watched,std::move(consume));else consume({},"Wallet network activity unavailable");}
void readWalletAuditVerdicts(QWidget* widget,const QJsonArray& watched,std::function<void(QJsonObject,QString)> consume){
 if(auto* view=dynamic_cast<WalletCoreView*>(widget))
  view->networkRuntime()->readAuditVerdicts(watched,std::move(consume));
 else consume({},"Wallet network activity unavailable");
}
void readWalletLegacyCycleAudits(QWidget* widget,const QJsonObject& scope,std::function<void(QJsonObject,QString)> consume){
 if(auto* view=dynamic_cast<WalletCoreView*>(widget))view->networkRuntime()->readLegacyCycleAudits(scope,std::move(consume));
 else consume({},"Wallet network activity unavailable");
}
void bindWalletStartupAttention(QWidget* widget,std::function<void(QString)> receive){if(auto* view=dynamic_cast<WalletCoreView*>(widget)){view->startupAttention=std::move(receive);if(view->property("pgn_wallet_setup_required").toBool()&&view->startupAttention)view->startupAttention("Wallet connection requires attention");}}
void readWalletLocalConnection(QWidget* widget,std::function<void(QJsonObject,QString)> consume){if(auto* view=dynamic_cast<WalletCoreView*>(widget))view->networkRuntime()->readLocalConnection(std::move(consume));else consume({},"Local wallet connection unavailable");}
QMap<QString,QString> walletStorageDirectories(QWidget* widget){
 const auto* view=dynamic_cast<WalletCoreView*>(widget);
 if(!view)return {};
 const auto* runtime=view->networkRuntime();
 const auto* manager=runtime->walletManager();
 const auto data=manager->dataDirectory();
 const auto wallets=data.isEmpty()?QString{}:manager->walletDirectory();
 const auto network=data.isEmpty()?QString{}:manager->networkDirectory();
 return {{"Core data",data},{"Wallets",wallets},{"Wallet runtime",runtime->runtimeDirectory()},
         {"Blockchain",network.isEmpty()?QString{}:QDir(network).filePath("blocks")},
         {"Chain state",network.isEmpty()?QString{}:QDir(network).filePath("chainstate")},
         {"Ticket and audit history",network.isEmpty()?QString{}:QDir(network).filePath("chainstate-pgn-request-history")}};
}
QJsonArray walletCoreRpcDiagnosticHistory(QWidget* widget){
 if(auto* view=dynamic_cast<WalletCoreView*>(widget))return view->networkRuntime()->diagnosticRpcHistory();
 return {};
}
QJsonObject walletCoreDiagnosticWallets(QWidget* widget){
 auto* view=dynamic_cast<WalletCoreView*>(widget);
 auto* manager=view&&view->networkRuntime()?view->networkRuntime()->walletManager():nullptr;
 if(!manager)return {};
 QJsonObject result{{"ready",manager->ready()},{"busy",manager->busy()}};
 if(!manager->ready())return result;
 const auto service=manager->serviceWallet();
 int loaded=0;bool listed=false;
 const auto wallets=manager->wallets();
 for(const auto& row:wallets){
  loaded+=row.toObject().value("loaded").toBool();
  listed=listed||(!service.isEmpty()&&row.toObject().value("name").toString()==service);
 }
 result.insert("listed",wallets.size());
 result.insert("loaded",loaded);
 result.insert("service_named",!service.isEmpty());
 if(!service.isEmpty()){result.insert("service_loaded",manager->isLoaded(service));result.insert("service_listed",listed);}
 result.insert("folder_exists",QFileInfo(manager->walletDirectory()).isDir());
 return result;
}
// How long the end of the node is waited for. A stop it has not accepted may be lost, or the node may be too busy; one it
// has accepted takes the time its disk needs to write the chain. Giving up earlier left Horizon open on a node that went
// away all the same (24 Dec 2026).
struct CoreStopPatience{qint64 unanswered,accepted;bool startAgain{};};
static constexpr CoreStopPatience PatientClose{300000,900000},PatientRestart{60000,900000},UpdaterClose{60000,60000,true};
static void stopVerifiedWalletCore(WalletCoreView* view,std::function<void(QString)> done,const QString& timeoutMessage,CoreStopPatience patience,bool silent=false){
 const QPointer<pgn::wallet::CoreRuntime> core(view->networkRuntime());
 // A later stop takes back the start promised by an earlier one: closing Horizon must not leave a new node behind.
 const int round=core->property("pgn_stop_round").toInt()+1;core->setProperty("pgn_stop_round",round);
 core->suspendRecoveryForMaintenance();
 if(core->startPending()){done("Core startup or ownership recovery is still in progress");return;}
 if(!core->processId()){done({});return;}
 if(!core->connected()&&!silent){done("Core is not verified and connected; no shutdown was attempted");return;}
 auto settled=std::make_shared<bool>(false);auto* timer=new QTimer(core);const auto previous=core->onStopped;
 core->onStopped=[core,timer,settled,previous,done]{
  if(*settled)return;*settled=true;timer->stop();timer->deleteLater();
  // Restore after this std::function returns, so its captures stay alive.
  QTimer::singleShot(0,core.data(),[core,previous,done]{if(core)core->onStopped=previous;if(previous)previous();done({});});
 };
 QElapsedTimer waited;waited.start();
 QObject::connect(timer,&QTimer::timeout,core.data(),[core,timer,settled,previous,done,timeoutMessage,patience,waited,round]{
  if(*settled||waited.elapsed()<(core->stopAccepted()?patience.accepted:patience.unanswered))return;
  *settled=true;timer->stop();timer->deleteLater();core->withdrawStop();core->onStopped=previous;
  if(patience.startAgain)core->onStopped=[core,previous,round]{
   QTimer::singleShot(0,core.data(),[core,previous,round]{
    if(previous)previous();
    if(core->property("pgn_stop_round").toInt()!=round)return;
    core->onStopped=previous;if(!core->startPending())core->launch();
   });
  };
  done(timeoutMessage);
 });
 timer->start(250);core->stop(); // asked again every few seconds while Core is busy
}
void stopWalletCoreForUpdate(QWidget* widget,std::function<void(QString)> done){
 auto* view=dynamic_cast<WalletCoreView*>(widget);if(!view){done("Wallet runtime is unavailable");return;}
 stopVerifiedWalletCore(view,std::move(done),QStringLiteral("Core did not confirm a graceful shutdown; update was held"),UpdaterClose);
}
void stopWalletCoreForClose(QWidget* widget,std::function<void(QString)> done,std::function<void(QString)> waiting,bool forUpdate){
 auto* view=dynamic_cast<WalletCoreView*>(widget);if(!view){done("Wallet runtime is unavailable");return;}
 view->setCoreClosing(true);
 auto* core=view->networkRuntime();
 auto* timer=new QTimer(view);
 timer->setInterval(100);
 QElapsedTimer wait;
 wait.start();
 const auto finish=[view,done=std::move(done)](QString error){
  if(!error.isEmpty())view->setCoreClosing(false);
  done(error);
 };
 if(waiting){
  auto* notice=new QTimer(view);notice->setInterval(500);
  QObject::connect(notice,&QTimer::timeout,view,[view,core,notice,wait,waiting=std::move(waiting)]{
   if(!view->coreClosing()||!core->processId()){notice->stop();notice->deleteLater();return;}
   if(wait.elapsed()<5000)return;
   const auto text=core->stopAccepted()?QStringLiteral("The node is saving the chain. Horizon closes by itself when it is done.")
     :QStringLiteral("The node is still working. Horizon asks it to stop, then closes by itself.");
   if(text!=notice->property("told").toString()){notice->setProperty("told",text);waiting(text);}
  });
  notice->start();
 }
 // Let an existing launch finish ownership verification. Cancelling it here
 // could discard the only route to a detached Core before it is identified.
 const qint64 readingLimit=forUpdate?30000:600000;
 const auto check=[view,core,timer,wait,finish,readingLimit,forUpdate]{
  if(!timer->isActive())return;
  if(core->startPending()||(core->processId()&&!core->connected())){
   // A node that runs but does not answer yet is reading its chain, or rebuilding it after a cut: it answers, or ends.
   if(wait.elapsed()<(core->processId()&&!core->startPending()?readingLimit:30000))return;
   timer->stop();timer->deleteLater();
   finish(QStringLiteral("Core startup or ownership verification has not finished. Horizon is still open. Retry closing once Core is ready."));
   return;
  }
  timer->stop();timer->deleteLater();
  stopVerifiedWalletCore(view,finish,QStringLiteral("Core did not confirm a graceful shutdown. Horizon is still open. Retry closing once Core is ready."),
    forUpdate?UpdaterClose:PatientClose);
 };
 QObject::connect(timer,&QTimer::timeout,view,check);
 timer->start();
 QTimer::singleShot(0,timer,check);
}
void backUpWalletCore(QWidget* widget,const QString& place,std::function<void(QJsonObject)> consume){
 if(auto* view=dynamic_cast<WalletCoreView*>(widget))view->backUpTo(place,std::move(consume));
 else consume({{"done",false},{"reason","A Light Miner has no PGN Core wallet: only a Full Node does."}});
}
void restartWalletCore(QWidget* widget,std::function<void(QString)> done){
 auto* view=dynamic_cast<WalletCoreView*>(widget);if(!view){done("Wallet runtime is unavailable");return;}
 const QPointer<pgn::wallet::CoreRuntime> core(view->networkRuntime());
 // A node that no longer answers is the reason to restart it: it is asked to stop until it does.
 stopVerifiedWalletCore(view,[core,done=std::move(done)](QString error){
  if(core&&!core->startPending())core->launch(); // held stop: the same node stays, its watch resumes
  done(error);
 },QStringLiteral("The node is still busy and did not stop. It was left running; try again in a minute."),PatientRestart,true);
}
void readWalletSigningIdentity(QWidget* widget,const QString& address,std::function<void(QJsonValue,QString)> consume){if(auto* view=dynamic_cast<WalletCoreView*>(widget))view->networkRuntime()->serviceWalletRequest("getaddressinfo",{address},std::move(consume));else consume({},"Wallet signing identity unavailable");}
QString walletSocialBinding(QWidget* widget){auto* view=dynamic_cast<WalletCoreView*>(widget);return view&&view->networkRuntime()->connected()?view->networkRuntime()->walletBinding():QString{};}
void readWalletSocialContext(QWidget* widget,const QString& address,std::function<void(QJsonObject,QString)> consume){
 auto* view=dynamic_cast<WalletCoreView*>(widget);if(!view){consume({},"Wallet Social view unavailable");return;}
 const QPointer<pgn::wallet::CoreRuntime> core(view->networkRuntime());const auto binding=core->walletBinding();
 if(address.isEmpty()){core->readSocialIdentity(std::move(consume));return;}
 core->readLocalConnection([core,binding,address,consume](QJsonObject local,QString error){
  if(!core||binding!=core->walletBinding()||!error.isEmpty()){consume({},error.isEmpty()?QString("Wallet Social binding changed"):error);return;}
  const auto genesis=local.value("genesis").toString();core->serviceWalletRequest("getaddressinfo",{address},[core,binding,address,genesis,consume](QJsonValue value,QString error){
   if(!core||binding!=core->walletBinding()||!error.isEmpty()){consume({},error.isEmpty()?QString("Wallet Social binding changed"):error);return;}
   const auto info=value.toObject();const auto script=info.value("scriptPubKey").toString();
   if(!info.value("ismine").toBool()||!QRegularExpression("^0014[0-9a-f]{40}$").match(script).hasMatch()||genesis!=core->networkGenesis()){consume({},"Social address is not owned by this verified wallet");return;}
   consume(QJsonObject{{"genesis",genesis},{"address",address},{"script",script},{"binding",binding}},{});
  });
 });
}
void requestWalletDisplayLink(QWidget* widget,const QString& method,const QJsonArray& args,std::function<void(QJsonValue,QString)> done){if(auto* view=dynamic_cast<WalletCoreView*>(widget))view->networkRuntime()->socialDisplayRequest(method,args,std::move(done));else done({},"Verified display-link connection unavailable");}
void readWalletPublicNameIdentity(QWidget* widget,std::function<void(QJsonObject,QString)> done){if(auto* view=dynamic_cast<WalletCoreView*>(widget))view->networkRuntime()->readPublicNameIdentity(std::move(done));else done({},"Verified wallet required for the public name");}
void signWalletDisplayLink(QWidget* widget,const QString& session,const QString& genesis,pgn::social::NameLinkSide side,const QString& script,const QByteArray& source,std::function<void(QString,QString)> done){if(auto* view=dynamic_cast<WalletCoreView*>(widget))view->networkRuntime()->signSocialDisplayConsent(session,genesis,side,script,source,std::move(done));else done({},"Verified display-link signer unavailable");}
void requestWalletSocial(QWidget* widget,const QString& method,const QJsonArray& params,std::function<void(QJsonValue,QString)> consume){if(auto* view=dynamic_cast<WalletCoreView*>(widget))view->networkRuntime()->socialRequest(method,params,std::move(consume));else consume({},"Wallet Social connection unavailable");}
void signWalletSocial(QWidget* widget,const QString& address,const QString& genesis,const QString& script,const QByteArray& message,std::function<void(QJsonValue,QString)> consume){if(auto* view=dynamic_cast<WalletCoreView*>(widget))view->networkRuntime()->signSocialEnvelope(address,genesis,script,message,std::move(consume));else consume({},"Wallet Social signer unavailable");}
void verifyWalletSocial(QWidget* widget,const QString& genesis,const QString& script,const QByteArray& message,const QString& signature,std::function<void(bool,QString)> consume){if(auto* view=dynamic_cast<WalletCoreView*>(widget))view->networkRuntime()->verifySocialEnvelope(genesis,script,message,signature,std::move(consume));else consume(false,"Wallet Social verifier unavailable");}
void inspectWalletBlock(QWidget* widget,const QString& hash){if(auto* view=dynamic_cast<WalletCoreView*>(widget))view->inspectBlock(hash);}
void inspectWalletReference(QWidget* widget,const QString& reference){if(auto* view=dynamic_cast<WalletCoreView*>(widget))view->inspectReference(reference);}
std::optional<pgn::wallet::GoldBlockReading> walletGoldBlockReading(const QWidget* widget,
    const pgn::wallet::ChainObservation& tip,const QDateTime& now){
 if(const auto* view=dynamic_cast<const WalletCoreView*>(widget))return view->goldBlockReading(tip,now);
 return {};
}
void bindWalletPeerNetworkPlaces(QWidget* widget,std::function<QString()> places){
 if(auto* view=dynamic_cast<WalletCoreView*>(widget);view&&view->networkPeers)view->networkPeers->networkPlaces=std::move(places);
}
void bindWalletNetworkMetrics(QWidget* widget,QWidget* owner,std::function<void(const QJsonObject&,const QString&)> receive){if(auto* view=dynamic_cast<WalletCoreView*>(widget))view->observeNetworkMetrics(owner,std::move(receive));else receive({},"Wallet network view unavailable");}
NetworkMetricsHub* walletNetworkMetrics(QWidget* widget){auto* view=dynamic_cast<WalletCoreView*>(widget);return view?view->networkMetrics():nullptr;}
void observeWalletGatewaySearch(QWidget* widget,const QString& tip,const QJsonObject& sample){if(auto* view=dynamic_cast<WalletCoreView*>(widget))view->observeGatewaySearch(tip,sample);}

}
