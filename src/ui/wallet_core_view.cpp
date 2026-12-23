#include "app/horizon_gold_host_config.h"
#include "app/horizon_user_paths.h"
#include "ui/wallet_console_view.h"
#include "ui/loading_outline.h"
#include "wallet/exact_rpc_money.h"
#include "ui/wallet_core_view.h"
#include "ui/wallet_peers_view.h"
#include "ui/wallet_management_panel.h"
#include "ui/wallet_history_view.h"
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
#include "wallet/chain_bootstrap_import.h"
#include "ui/network_metrics_view.h"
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
#include <QInputDialog>
#include <QClipboard>
#include <QScrollArea>
#include <QLocale>
#include <QTimer>
#include <QElapsedTimer>
#include <QPointer>
#include <QComboBox>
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
// The wallet is a native Horizon widget tree. The separately owned Core remains
// the authority for balances, keys, addresses and transactions; no foreign HWND
// is used as a substitute for an integrated interface.
class WalletAccountPanel final:public QWidget {
public:
 explicit WalletAccountPanel(pgn::wallet::CoreRuntime* runtime,NetworkMetricsHub* metrics,bool testnet,QWidget* parent)
 :WalletAccountPanel([runtime](const QString& method,const QJsonArray& args,auto done){runtime->walletRequest(method,args,std::move(done));},
    [runtime]{return runtime->connected()&&!runtime->walletManager()->busy();},metrics,testnet,false,parent){}
 WalletAccountPanel(WalletAccountRequest request,std::function<bool()> ready,NetworkMetricsHub* metrics,
                    bool testnet,bool light,QWidget* parent):QWidget(parent),request_(std::move(request)),ready_(std::move(ready)),
                    unit_(pgn::wallet::currencyTicker(testnet)),light_(light){
  setObjectName("pgn-wallet-account");auto* box=new QVBoxLayout(this);box->setContentsMargins(20,4,20,8);box->setSpacing(6);
  setStyleSheet(WalletAccountStyle());
  account_=new QLabel("Reading the verified wallet…");account_->setObjectName("pgn-wallet-account-status");account_->setWordWrap(true);box->addWidget(account_);
  tabs_=new QTabWidget;auto* overview=new QWidget;auto* overviewBox=new QVBoxLayout(overview);
  overviewBox->setContentsMargins(4,8,4,4);overviewBox->setSpacing(8);
  // The available balance is the one large thing on the page, and Send the one filled button.
  auto* hero=new QHBoxLayout;hero->setSpacing(12);auto* heroText=new QVBoxLayout;heroText->setSpacing(2);
  auto* availableCaption=new QLabel("Available");availableCaption->setStyleSheet(WalletCaptionStyle());heroText->addWidget(availableCaption);
  balances_[0]=new QLabel("— "+unit_);balances_[0]->setObjectName("pgn-wallet-balance-available");balances_[0]->setStyleSheet(WalletBalanceStyle());
  balances_[0]->setTextInteractionFlags(Qt::TextSelectableByMouse);heroText->addWidget(balances_[0]);hero->addLayout(heroText);hero->addStretch();
  auto* goSend=new QPushButton("Send");goSend->setObjectName("pgn-wallet-go-send");goSend->setProperty("pgn_primary",true);
  auto* goReceive=new QPushButton("Receive");goReceive->setObjectName("pgn-wallet-go-receive");
  hero->addWidget(goSend,0,Qt::AlignBottom);hero->addWidget(goReceive,0,Qt::AlignBottom);overviewBox->addLayout(hero);
  auto* controls=new QHBoxLayout;controls->setSpacing(10);
  for(int i=1;i<3;++i){
   auto* caption=new QLabel(i==1?"Pending":"Immature");caption->setStyleSheet(WalletCaptionStyle());
   caption->setToolTip(i==1?"Received, but not yet confirmed by a block.":"Mining rewards the network has not released yet.");
   balances_[i]=new QLabel("— "+unit_);balances_[i]->setObjectName(i==1?"pgn-wallet-balance-pending":"pgn-wallet-balance-immature");
   balances_[i]->setStyleSheet(WalletFigureStyle());
   controls->addWidget(caption);controls->addWidget(balances_[i]);controls->addSpacing(18);
  }
  controls->addStretch();
  auto* refresh=new QPushButton("Refresh wallet");auto* unlock=new QPushButton("Unlock…");auto* lock=new QPushButton("Lock wallet");
  controls->addWidget(refresh);controls->addWidget(unlock);controls->addWidget(lock);overviewBox->addLayout(controls);
  // Says why there is no figure yet, or what to do with an empty wallet.
  balanceHint_=new QLabel("Waiting for the node. Your balance appears here as soon as it answers.");
  balanceHint_->setObjectName("pgn-wallet-balance-hint");balanceHint_->setStyleSheet(WalletHintStyle());balanceHint_->setWordWrap(true);overviewBox->addWidget(balanceHint_);
  overviewBox->addWidget(createNetworkMetricsView(metrics),1);tabs_->addTab(overview,"Balances");
  unlock_=unlock;
  lock_=lock;
  auto* sendPage=new QWidget;auto* sendBox=new QFormLayout(sendPage);sendBox->setContentsMargins(4,18,4,4);sendBox->setVerticalSpacing(12);sendBox->setHorizontalSpacing(14);
  sendAvailable_=new QLabel("Available to send: — "+unit_);sendAvailable_->setObjectName("pgn-wallet-send-available");sendAvailable_->setStyleSheet(WalletHintStyle());sendBox->addRow(sendAvailable_);
  recipient_=new QLineEdit;recipient_->setPlaceholderText("Recipient "+unit_+" address");amount_=new QLineEdit;amount_->setPlaceholderText("Amount in "+unit_);send_=new QPushButton("Review payment…");send_->setEnabled(false);send_->setProperty("pgn_primary",true);sendBox->addRow("Recipient",recipient_);sendBox->addRow("Amount",amount_);
  auto* sendRow=new QHBoxLayout;sendRow->addWidget(send_);sendRow->addWidget(new QLabel("Nothing leaves the wallet before you confirm the review."),1);sendBox->addRow(sendRow);
  retry_=new QPushButton("Retry saved payment");
  retry_->hide();
  sendBox->addRow(retry_);
  connect(retry_,&QPushButton::clicked,this,[this]{
   const auto provider=providerGeneration_;
   const QPointer<WalletAccountPanel> weak(this);request_("retryPayment",{},[weak,provider](QJsonValue,QString error){
    if(!weak||weak->providerGeneration_!=provider)return;
    if(!error.isEmpty())weak->showError(error);
    weak->refreshWallet();
   });
  });
  tabs_->addTab(sendPage,"Send");
  connect(goSend,&QPushButton::clicked,this,[this,sendPage]{tabs_->setCurrentWidget(sendPage);recipient_->setFocus(Qt::OtherFocusReason);});
  connect(goReceive,&QPushButton::clicked,this,[this]{showReceivingSetup();});
  auto* receivePage=new QWidget;auto* receiveBox=new QVBoxLayout(receivePage);receiveBox->setContentsMargins(4,18,4,4);receiveBox->setSpacing(12);auto* receiveRow=new QHBoxLayout;label_=new QLineEdit;label_->setPlaceholderText("Optional address label");auto* generate=new QPushButton("Create receiving address");receiveRow->addWidget(label_,1);receiveRow->addWidget(generate);receiveBox->addLayout(receiveRow);auto* addressRow=new QHBoxLayout;address_=new QLineEdit;address_->setReadOnly(true);address_->setPlaceholderText("Select an address below, or create one");auto* copy=new QPushButton("Copy address");addressRow->addWidget(address_,1);addressRow->addWidget(copy);receiveBox->addLayout(addressRow);
  generate_=generate;
  receivePage_=receivePage;
  addressesEmpty_=emptyState("pgn-wallet-addresses-empty");receiveBox->addWidget(addressesEmpty_);
  addresses_=table({"Label","Receiving address","Received · "+unit_});receiveBox->addWidget(addresses_,1);tabs_->addTab(receivePage,"Receive");
  auto* historyPage=new QWidget;auto* historyBox=new QVBoxLayout(historyPage);historyBox->setContentsMargins(4,14,4,4);historyBox->setSpacing(10);historyStatus_=new QLabel("Latest wallet entries · newest first · dates in local time");historyStatus_->setObjectName("pgn-wallet-history-status");historyBox->addWidget(historyStatus_);transactions_=table({"Date · local","Type","Address","Amount · "+unit_,"Confirmations"});transactions_->setObjectName("pgn-wallet-transactions");historyEmpty_=emptyState("pgn-wallet-history-empty");historyBox->addWidget(historyEmpty_);historyBox->addWidget(transactions_,1);tabs_->addTab(historyPage,"History");box->addWidget(tabs_,1);
  connect(tabs_,&QTabWidget::currentChanged,this,[this](int){refreshWallet();});
  connect(refresh,&QPushButton::clicked,this,[this]{asked_=true;refreshWallet();});
  new LoadingOutline(refresh,[this]{if(!pending_)asked_=false;const bool first=!property("pgn_wallet_account_observed").toBool();return first&&!ready_()?QString("Waiting for the node\u2026"):pending_&&(first||asked_)?QString("Reading the wallet\u2026"):QString{};});connect(copy,&QPushButton::clicked,this,[this]{if(!address_->text().isEmpty())QGuiApplication::clipboard()->setText(address_->text());});
  connect(addresses_,&QTableWidget::cellClicked,this,[this](int row,int){if(auto* item=addresses_->item(row,1))address_->setText(item->text());});
  connect(generate,&QPushButton::clicked,this,[this,generate]{
   generate->setEnabled(false);
   const auto provider=providerGeneration_;
   const QPointer<WalletAccountPanel> weak(this);
   request_("getnewaddress",{label_->text(),"bech32"},[weak,generate,provider](QJsonValue value,QString error){
    if(!weak||weak->providerGeneration_!=provider)return;
    generate->setEnabled(true);
    if(!error.isEmpty())return weak->showError(error);
    if(!value.isString()||value.toString().isEmpty())return weak->showError("Wallet did not return an address");
    weak->address_->setText(value.toString());
    weak->refreshWallet();
   });
  });
  connect(unlock,&QPushButton::clicked,this,[this]{bool okay=false;QString secret=QInputDialog::getText(this,"Unlock PGN wallet","Wallet passphrase",QLineEdit::Password,{},&okay);if(!okay||secret.isEmpty())return;const QPointer<WalletAccountPanel> weak(this);request_("walletpassphrase",{secret,60},[weak](QJsonValue,QString error){if(!weak)return;if(!error.isEmpty())weak->showError(error);weak->refreshWallet();});secret.fill(QChar(0));});
  connect(lock,&QPushButton::clicked,this,[this]{const QPointer<WalletAccountPanel> weak(this);request_("walletlock",{},[weak](QJsonValue,QString error){if(!weak)return;if(!error.isEmpty())weak->showError(error);weak->refreshWallet();});});
  updateProviderControls();
  connect(send_,&QPushButton::clicked,this,[this]{reviewPayment();});clock_.setInterval(5000);connect(&clock_,&QTimer::timeout,this,[this]{if(isVisible())refreshWallet();});clock_.start();
 }
 int pageCount()const{return tabs_->count();}
 void showReceivingSetup(){
  tabs_->setCurrentWidget(receivePage_);
  generate_->setFocus(Qt::OtherFocusReason);
 }
 void selectProvider(WalletAccountRequest request,std::function<bool()> ready,bool light){
  request_=std::move(request);
  ready_=std::move(ready);
  light_=light;
  updateProviderControls();
  resetDisplayedWallet();
 }
  void resetDisplayedWallet(){
   ++refreshGeneration_;
   ++providerGeneration_;
   pending_=0;available_=0;send_->setEnabled(false);
   generate_->setEnabled(true);retry_->hide();
   setProperty("pgn_wallet_account_observed",false);
   setProperty("pgn_wallet_protected_address_fingerprint",QVariant{});
   address_->clear();label_->clear();recipient_->clear();amount_->clear();
   addresses_->setRowCount(0);transactions_->setRowCount(0);
   for(auto* balance:balances_)balance->setText("— "+unit_);
   sendAvailable_->setText("Available to send: — "+unit_);
   showHint(balanceHint_,"Reading the selected wallet…");showHint(addressesEmpty_,Reading);showHint(historyEmpty_,Reading);
   account_->setText("Reading the selected wallet…");
   refreshWallet();
  }
 void refreshWallet(){
  if(pending_)return;
  if(!ready_()){
   // Nothing can be read: say so instead of leaving bare dashes.
   if(!property("pgn_wallet_account_observed").toBool())showHint(balanceHint_,"Waiting for the node. Your balance appears here as soon as it answers.");
   return;
  }
  pending_=4;const auto generation=++refreshGeneration_;const QPointer<WalletAccountPanel> weak(this);
  request_("getwalletinfo",{},[weak,generation](QJsonValue value,QString error){if(!weak||weak->refreshGeneration_!=generation)return;--weak->pending_;if(!error.isEmpty()){weak->account_->setText(error);weak->send_->setEnabled(false);return;}const auto data=value.toObject();const bool encrypted=data.contains("unlocked_until");const bool locked=encrypted&&data.value("unlocked_until").toInteger()==0;
   weak->account_->setText(data.value("account_status").isString()?data.value("account_status").toString():QString("Wallet %1 · %2 · %3 transactions").arg(data.value("walletname").toString(),locked?"Locked":encrypted?"Unlocked":"Not encrypted").arg(data.value("txcount").toInteger()));weak->setProperty("pgn_wallet_account_observed",true);
   if(weak->retry_)weak->retry_->setVisible(data.value("payment_pending").toBool());
  });
  request_("getbalances",{},[weak,generation](QJsonValue value,QString error){if(!weak||weak->refreshGeneration_!=generation)return;--weak->pending_;if(!error.isEmpty()){weak->account_->setText(error);weak->send_->setEnabled(false);return;}const auto mine=value.toObject().value("mine").toObject();const QStringList keys{"trusted","untrusted_pending","immature"};
   bool complete=true,funded=false;for(int i=0;i<3;++i){const auto amount=pgn::wallet::exactAtomicField(mine,keys[i]);complete&=amount&&*amount>=0;weak->balances_[i]->setText(amount?pgn::wallet::formatAtomicPgn(*amount)+" "+weak->unit_:"— "+weak->unit_);funded|=amount&&*amount>0;
    // Money on its way is the one figure worth a warning colour.
    if(i==1){const auto style=WalletFigureStyle(amount&&*amount>0);if(weak->balances_[i]->styleSheet()!=style)weak->balances_[i]->setStyleSheet(style);}}
   weak->sendAvailable_->setText("Available to send: "+weak->balances_[0]->text());
   showHint(weak->balanceHint_,!complete?QString("The node did not give exact balances. Nothing is shown rather than a guess."):QString{});// Alex 13 Dec 2026: no "Nothing received yet" line.
   weak->available_=complete||weak->light_?pgn::wallet::exactAtomicField(mine,"trusted").value_or(0):0;weak->send_->setEnabled(weak->available_>0);if(!complete&&!weak->light_)weak->account_->setText("Exact native wallet balances are unavailable");
  });
  request_("listtransactions",walletHistoryParameters(),[weak,generation](QJsonValue value,QString error){if(!weak||weak->refreshGeneration_!=generation)return;--weak->pending_;if(!error.isEmpty()){weak->historyStatus_->setText("History could not refresh: "+error);return;}if(!value.isArray()||!presentWalletHistory(weak->transactions_,value.toArray())){weak->historyStatus_->setText("History response is invalid; the last verified entries are retained.");return;}weak->historyStatus_->setText(QString("%1 latest entries · newest first · dates in local time").arg(value.toArray().size()));showHint(weak->historyEmpty_,value.toArray().isEmpty()?QString("No transactions yet. Payments you receive or send are listed here."):QString{});weak->setProperty("pgn_wallet_history_rows",value.toArray().size());});
  request_("listreceivedbyaddress",{0,true},[weak,generation](QJsonValue value,QString error){
   if(!weak||weak->refreshGeneration_!=generation)return;
   --weak->pending_;
   if(!error.isEmpty())return;
   const auto rows=value.toArray();
   if(weak->light_&&rows.size()==1){
    const auto address=rows.first().toObject().value("address").toString().toUtf8();
    if(!address.isEmpty())
     weak->setProperty("pgn_wallet_protected_address_fingerprint",
         QString::fromLatin1(QCryptographicHash::hash(address,QCryptographicHash::Sha256).toHex()));
   }
   weak->addresses_->setRowCount(rows.size());
   showHint(weak->addressesEmpty_,rows.isEmpty()?QString("No receiving address yet. Create one above to be paid."):QString{});
   for(int row=0;row<rows.size();++row){
    const auto v=rows[row].toObject();
    const auto amount=pgn::wallet::exactAtomicField(v,"amount");
    const QStringList columns{v.value("label").toString(),v.value("address").toString(),
         amount?pgn::wallet::formatAtomicPgn(*amount):QString("—")};
    for(int column=0;column<columns.size();++column)
     weak->addresses_->setItem(row,column,new QTableWidgetItem(columns[column]));
   }
  });
 }
private:
 void updateProviderControls(){
  unlock_->setVisible(!light_);
  lock_->setVisible(!light_);
  label_->setVisible(!light_);
  generate_->setText(light_?"Set up receiving address":"Create receiving address");
  generate_->setEnabled(true);
  retry_->hide();
  setProperty("pgn_wallet_account_provider",light_?"protected":"core");
 }
 static QTableWidget* table(const QStringList& labels){auto* out=new QTableWidget(0,labels.size());out->setHorizontalHeaderLabels(labels);out->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);out->horizontalHeader()->setStretchLastSection(true);out->verticalHeader()->hide();out->setEditTriggers(QAbstractItemView::NoEditTriggers);out->setSelectionBehavior(QAbstractItemView::SelectRows);return out;}
 static inline const QString Reading=QStringLiteral("Reading the wallet…");
 // A line shown in place of an empty list or a missing figure; empty text hides it.
 static QLabel* emptyState(const char* name){auto* out=new QLabel(Reading);out->setObjectName(name);out->setStyleSheet(WalletHintStyle());out->setWordWrap(true);return out;}
 static void showHint(QLabel* label,const QString& text){if(label->text()!=text)label->setText(text);label->setVisible(!text.isEmpty());}
 void showError(const QString& error){QMessageBox::warning(this,"PGN wallet",error.left(500));}
 void reviewPayment(){
  const auto recipient=recipient_->text().trimmed(),amount=amount_->text().trimmed();const auto number=pgn::wallet::parsePgnTransfer(amount);
  if(recipient.isEmpty()||!number||*number<=0||*number>available_)return showError("Enter a recipient and a positive amount within the available balance.");
  send_->setEnabled(false);const QPointer<WalletAccountPanel> weak(this);
  const auto provider=providerGeneration_;
  if(light_){
   const auto atomicAmount=QString::number(*number);
   request_("quotePayment",{recipient,atomicAmount},[weak,provider,recipient,amount,atomicAmount](QJsonValue value,QString error){
    if(!weak||weak->providerGeneration_!=provider)return;
    weak->send_->setEnabled(weak->available_>0);if(!error.isEmpty())return weak->showError(error);
    const auto quote=value.toObject();bool valid=false;const auto fee=quote.value("fee_atomic").toString().toLongLong(&valid);
    if(!valid||fee<0||quote.value("recipient")!=recipient||quote.value("amount_atomic")!=atomicAmount)return weak->showError("The wallet returned an invalid fee quote.");
    if(QMessageBox::question(weak,"Confirm "+weak->unit_+" payment","Send "+amount+" "+weak->unit_+" to\n"+recipient+"\nNetwork fee "+pgn::wallet::formatAtomicPgn(fee)+" "+weak->unit_+".",QMessageBox::Yes|QMessageBox::Cancel,QMessageBox::Cancel)!=QMessageBox::Yes)return;
    if(!weak||weak->providerGeneration_!=provider)return;
    weak->send_->setEnabled(false);weak->request_("commitPayment",{quote},[weak,provider](QJsonValue result,QString failure){if(!weak||weak->providerGeneration_!=provider)return;weak->send_->setEnabled(weak->available_>0);if(!failure.isEmpty())return weak->showError(failure);QMessageBox::information(weak,"Payment submitted","Transaction: "+result.toString());weak->refreshWallet();});
   });
   return;
  }
  request_("validateaddress",{recipient},[weak,provider,recipient,amount](QJsonValue value,QString error){if(!weak||weak->providerGeneration_!=provider)return;weak->send_->setEnabled(weak->available_>0);if(!error.isEmpty())return weak->showError(error);if(!value.toObject().value("isvalid").toBool())return weak->showError("Core rejected this "+weak->unit_+" address.");
   if(QMessageBox::question(weak,"Confirm "+weak->unit_+" payment","Send "+amount+" "+weak->unit_+" to\n"+recipient+"?\nThe native wallet determines the transaction fee.",QMessageBox::Yes|QMessageBox::Cancel,QMessageBox::Cancel)!=QMessageBox::Yes)return;
   if(!weak||weak->providerGeneration_!=provider)return;
   weak->send_->setEnabled(false);weak->request_("sendtoaddress",{recipient,amount},[weak,provider](QJsonValue result,QString failure){if(!weak||weak->providerGeneration_!=provider)return;weak->send_->setEnabled(weak->available_>0);if(!failure.isEmpty())return weak->showError(failure);QMessageBox::information(weak,"Payment submitted","Transaction: "+result.toString());weak->refreshWallet();});
  });
 }
 WalletAccountRequest request_;std::function<bool()> ready_;const QString unit_;bool light_{};QLabel *account_{},*historyStatus_{},*balanceHint_{},*sendAvailable_{},*historyEmpty_{},*addressesEmpty_{};QLabel* balances_[3]{};QTabWidget* tabs_{};QWidget* receivePage_{};QLineEdit *recipient_{},*amount_{},*label_{},*address_{};QPushButton *send_{},*retry_{},*unlock_{},*lock_{},*generate_{};QTableWidget *addresses_{},*transactions_{};QTimer clock_;int pending_{};bool asked_{};quint64 refreshGeneration_{},providerGeneration_{};qint64 available_{};
};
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
 void inspectBlock(const QString& hash){if(networkPages_)networkPages_->setCurrentWidget(networkExplorer_);networkExplorer_->inspectHash(hash); }
 explicit WalletCoreView(const QString& root,WalletObservationSink observe,bool testnet,
                        WalletAccountRequest protectedWallet,bool hasProtectedWallet){
  setObjectName("pgn-wallet-core-view");setProperty("pgn_wallet_frontend_loaded",false);
  auto* layout=new QVBoxLayout(this);layout->setContentsMargins(0,0,0,0);layout->setSpacing(0);
  auto* header=new QWidget(this);auto* headerBox=new QVBoxLayout(header);headerBox->setContentsMargins(20,8,20,4);layout->addWidget(header);
  auto* heading=new QLabel("PGN WALLET",this);
  heading->setStyleSheet("font:600 15px 'Segoe UI';letter-spacing:1px;color:#e8fffb");auto* headingRow=new QHBoxLayout;headingRow->addWidget(heading);headingRow->addStretch();auto* manageWallets=new QPushButton("Manage wallets…");manageWallets->setObjectName("pgn-wallet-manage");headingRow->addWidget(manageWallets);headerBox->addLayout(headingRow);
  status_=new QLabel("No wallet is connected yet. Click Create node and wallet below to use the suggested folder and connect.",this);
  status_->setStyleSheet("color:#ffad4a;font:13px 'Segoe UI'");status_->setWordWrap(true);headerBox->addWidget(status_);
  auto* workspace=new QTabWidget;workspace->setObjectName("pgn-wallet-subtabs");auto* walletPage=new QWidget;auto* walletPageBox=new QVBoxLayout(walletPage);walletPageBox->setContentsMargins(0,0,0,0);auto* walletScroll=new QScrollArea;walletScroll->setObjectName("pgn-wallet-content-scroll");walletScroll->setWidgetResizable(true);walletScroll->setFrameShape(QFrame::NoFrame);auto* walletContent=new QWidget;viewport_=new QVBoxLayout(walletContent);viewport_->setContentsMargins(0,0,0,0);walletScroll->setWidget(walletContent);auto* walletPages=new QStackedWidget(walletPage);walletPages->setObjectName("pgn-wallet-pages");walletPageBox->addWidget(walletPages);walletPages->addWidget(walletScroll);auto* managementScroll=new QScrollArea;managementScroll->setObjectName("pgn-wallet-management-scroll");managementScroll->setWidgetResizable(true);managementScroll->setFrameShape(QFrame::NoFrame);managementScroll->setAlignment(Qt::AlignTop);auto* managementContent=new QWidget;auto* managementBox=new QVBoxLayout(managementContent);managementBox->setContentsMargins(20,8,20,16);managementBox->setSpacing(10);auto* backToOverview=new QPushButton("← Back to overview");backToOverview->setObjectName("pgn-wallet-overview");managementBox->addWidget(backToOverview,0,Qt::AlignLeft);managementScroll->setWidget(managementContent);walletPages->addWidget(managementScroll);walletPages->setCurrentIndex(0);connect(manageWallets,&QPushButton::clicked,this,[walletPages]{walletPages->setCurrentIndex(1);});connect(backToOverview,&QPushButton::clicked,this,[walletPages]{walletPages->setCurrentIndex(0);});workspace->addTab(walletPage,"Wallet");
  runtime_=new pgn::wallet::CoreRuntime(root,this,testnet,pgn::wallet::coreRuntimeDirectory(root,testnet));metrics_=new NetworkMetricsHub([this](int span,auto consume){runtime_->readNetworkMetrics(span,std::move(consume));},this);metrics_->setFinestSpan(3600);networkExplorer_=new BlockExplorerView(runtime_);
  networkPages_=new QTabWidget;networkPages_->setObjectName("pgn-wallet-network-tabs");networkPages_->setStyleSheet(WalletTabStyle());networkPages_->addTab(networkExplorer_,"Block Explorer");networkPages_->addTab(networkPeers=new WalletPeersView([runtime=QPointer(runtime_)](auto done){if(runtime)runtime->readPeerSnapshot(std::move(done));else done({},"Core is unavailable");},consoleWorkPeerReader(QPointer(runtime_))),"Peers");networkPages_->addTab(new WalletConsoleView([runtime=QPointer(runtime_)](QString method,QByteArray params,bool wallet,auto done){if(runtime)runtime->consoleRequest(method,params,wallet,std::move(done));else done({},"Core is unavailable");}),"Console");if(!testnet)networkPages_->addTab(new AuditExplorerView(runtime_),"Audit reports");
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
   management_=new WalletManagementPanel(runtime_->walletManager(),managementContent,pgn::wallet::installedCoreGenesis(root,testnet));managementBox->addWidget(management_);managementBox->addStretch();
   management_->onComponents=[this,root,testnet]{
    if(openUpdates_){openUpdates_();return;}
    if(componentDialog_){componentDialog_->show();componentDialog_->raise();componentDialog_->activateWindow();return;}
    componentDialog_=new ComponentVersionsDialog(walletComponentVersionsContext(root,runtime_->runtimeDirectory(),testnet),this);
    componentDialog_->setAttribute(Qt::WA_DeleteOnClose);componentDialog_->open();
   };
   // The published bootstrap belongs to one old testnet chain; on any other chain the panel stays hidden.
   if(testnet&&pgn::wallet::installedCoreGenesis(root,testnet)==pgn::wallet::ChainBootstrapGenesis){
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
  QComboBox* accountPicker=nullptr;
  if(protectedWallet){
   accountPicker=new QComboBox(header);
   accountPicker->setObjectName("pgn-wallet-account-picker");
   accountPicker->setAccessibleName("Wallet account provider");
   // Two names nobody understood (Alex, 9 Dec): say which wallet each is.
   accountPicker->addItems({"PGN Core wallet (this computer)","Mining wallet (your mining key)"});
   accountPicker->setItemData(0,QStringLiteral("The wallet file of your own PGN Core: send, receive and history."),Qt::ToolTipRole);
   accountPicker->setItemData(1,QStringLiteral("The address your mining key is paid to: mining rewards arrive here. "
       "The key stays protected on this computer and never leaves it."),Qt::ToolTipRole);
   accountPicker->setCurrentIndex(hasProtectedWallet?1:0);
   headingRow->insertWidget(2,accountPicker);
  }
  placeholder_=new QLabel("Connecting the verified native wallet…",this);
  qobject_cast<QLabel*>(placeholder_)->setWordWrap(true);
  viewport_->addWidget(placeholder_,1);
  workspace->addTab(createVanityView(root,runtime_,{},testnet),"Vanity");
  const auto contextualHeader=[heading,manageWallets,workspace,walletPages,accountPicker](int){const int page=workspace->currentIndex();const bool managing=page==0&&walletPages->currentIndex()==1;heading->setText(managing?"Wallet management":"PGN WALLET");heading->setVisible(page==0);manageWallets->setVisible(page==0&&!managing);if(accountPicker)accountPicker->setVisible(page==0&&!managing);};connect(workspace,&QTabWidget::currentChanged,this,contextualHeader);connect(walletPages,&QStackedWidget::currentChanged,this,contextualHeader);contextualHeader(workspace->currentIndex());
  auto* navigation=HorizonCoinNavigation(workspace,{
   {"01 WALLET","BALANCES + PAYMENTS"},{"02 NETWORK","BLOCKS + ACTIVITY"},
   {"03 VANITY","PERSONAL ADDRESS"}},this);
  navigation->setProperty("pgn_navigation_role","wallet");layout->insertWidget(0,navigation);

  accountPanel_=new WalletAccountPanel(runtime_,metrics_,testnet,walletPage);accountPanel_->setEnabled(false);viewport_->addWidget(accountPanel_,1);placeholder_->hide();
  if(accountPicker){
   const auto chooseAccount=[this,protectedWallet=std::move(protectedWallet)](int index){
    protectedAccountSelected_=index==1;
    if(protectedAccountSelected_){
     accountPanel_->selectProvider(protectedWallet,[]{return true;},true);
    }else{
     accountPanel_->selectProvider(
         [this](const QString& method,const QJsonArray& args,auto done){runtime_->walletRequest(method,args,std::move(done));},
         [this]{return runtime_->connected()&&!runtime_->walletManager()->busy();},false);
    }
    updateAccountAvailability();
   };
   connect(accountPicker,&QComboBox::currentIndexChanged,this,chooseAccount);
   if(hasProtectedWallet)chooseAccount(1);
  }
   displayGeneration_=runtime_->walletManager()->displayGeneration();
   runtime_->walletManager()->onChanged=[this]{
    management_->refresh();const auto generation=runtime_->walletManager()->displayGeneration();
    if(generation!=displayGeneration_){
      displayGeneration_=generation;
      if(!protectedAccountSelected_)accountPanel_->resetDisplayedWallet();
    }
     updateAccountAvailability();
     if(accountPanel_->isEnabled())accountPanel_->refreshWallet();
   };
  setProperty("pgn_core_link_state","starting");
  runtime_->onLinkState=[this](pgn::wallet::CoreLinkState state,const QString& detail){
   const auto key=pgn::wallet::coreLinkKey(state);
   setProperty("pgn_core_link_state",key);setProperty("pgn_core_link_detail",detail);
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
   refreshBlockStorage(anchor);
   if(anchor&&anchor->tipHash!=networkDone_&&!networkBusy_)refreshNetwork(anchor->owner);
   if(anchor)metrics_->observeTip(anchor->genesis,anchor->tipHash,anchor->height);
   if(anchor)difficultyFeed_->observe(*anchor);
  };
  runtime_->onStatus=[this](const QString& text){const bool unconfigured=!QFileInfo::exists(runtime_->runtimeDirectory()+"/wallet-core.json");const auto setupError=management_->setupError();status_->setText(unconfigured?(!setupError.isEmpty()?setupError:setupOpen_?QString("Checking PGN Core files…"):QString("No wallet is connected yet. Click Create node and wallet below to use the suggested folder and connect.")):text);status_->setStyleSheet(runtime_->connected()?"color:#69efc5;font:11px monospace":"color:#ffbd69;font:11px monospace");};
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
  else QTimer::singleShot(0,runtime_,[this]{launchCore();});
 }
 // The feed keeps a raw pointer to the store: it goes first, before the store (a member) and
 // before runtime_ (a child), so no late Core answer can reach a destroyed store (audit W2).
 ~WalletCoreView() override { delete difficultyFeed_; difficultyFeed_=nullptr; }
 void setOpenUpdates(std::function<void()> open){openUpdates_=std::move(open);}
 void setCoreClosing(bool closing){coreClosing_=closing;}
private:
 void launchCore(){if(!coreClosing_)runtime_->launch();}
 bool coreClosing_{};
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
 BlockExplorerView* networkExplorer_{};QTabWidget* networkPages_{};bool networkBusy_{};QString networkDone_;
 pgn::wallet::GoldBlockStatus goldStatus_;
 std::function<void()> openUpdates_;
 QVBoxLayout* viewport_{};WalletAccountPanel* accountPanel_{};WalletManagementPanel* management_{};QPointer<ComponentVersionsDialog> componentDialog_;bool setupOpen_{},protectedAccountSelected_{};quint64 displayGeneration_{};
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
                              WalletAccountRequest protectedWallet,bool hasProtectedWallet){
 return new WalletCoreView(root,std::move(observe),testnet,std::move(protectedWallet),hasProtectedWallet);
}
QWidget* createLightWalletAccountView(WalletAccountRequest request,NetworkMetricsHub* metrics,bool testnet){
 auto* panel=new WalletAccountPanel(std::move(request),[]{return true;},metrics,testnet,true,nullptr);
 QTimer::singleShot(0,panel,[panel]{panel->refreshWallet();});
 return panel;
}
bool showProtectedWalletReceive(QWidget* widget){
 if(!widget)return false;
 if(auto* panel=dynamic_cast<WalletAccountPanel*>(widget)){
  panel->showReceivingSetup();
  return true;
 }
 auto* picker=widget->findChild<QComboBox*>("pgn-wallet-account-picker");
 auto* panel=dynamic_cast<WalletAccountPanel*>(widget->findChild<QWidget*>("pgn-wallet-account"));
 if(!picker||!panel)return false;
 const auto protectedIndex=picker->count()>1?1:-1;
 if(protectedIndex<0)return false;
 if(auto* tabs=widget->findChild<QTabWidget*>("pgn-wallet-subtabs"))tabs->setCurrentIndex(0);
 if(auto* pages=widget->findChild<QStackedWidget*>("pgn-wallet-pages"))pages->setCurrentIndex(0);
 picker->setCurrentIndex(protectedIndex);
 panel->showReceivingSetup();
 return true;
}
void bindWalletUpdates(QWidget* widget,std::function<void()> open){if(auto* view=dynamic_cast<WalletCoreView*>(widget))view->setOpenUpdates(std::move(open));}
void readWalletTicketPage(QWidget* widget,int offset,std::function<void(QJsonObject,QString)> consume){if(auto* view=dynamic_cast<WalletCoreView*>(widget))view->networkRuntime()->readTicketPage(offset,std::move(consume));else consume({},"Wallet network view unavailable");}
pgn::wallet::CoreRuntime* walletNetworkRuntime(QWidget* widget){auto* view=dynamic_cast<WalletCoreView*>(widget);return view?view->networkRuntime():nullptr;}
void readWalletPublicTicketView(QWidget* widget,int offset,std::function<void(QJsonObject,QString)> consume){if(auto* view=dynamic_cast<WalletCoreView*>(widget))view->networkRuntime()->readPublicTicketView(offset,std::move(consume));else consume({},"Wallet network view unavailable");}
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
void readWalletAuditDetails(QWidget* widget,const QString& id,std::function<void(QJsonObject,QString)> consume){if(auto* view=dynamic_cast<WalletCoreView*>(widget))view->networkRuntime()->readAuditDetails(id,std::move(consume));else consume({},"Wallet audit view unavailable");}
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
static void stopVerifiedWalletCore(WalletCoreView* view,std::function<void(QString)> done,const QString& timeoutMessage,bool silent=false){
 const QPointer<pgn::wallet::CoreRuntime> core(view->networkRuntime());
 core->suspendRecoveryForMaintenance();
 if(core->startPending()){done("Core startup or ownership recovery is still in progress");return;}
 if(!core->processId()){done({});return;}
 if(!core->connected()&&!silent){done("Core is not verified and connected; no shutdown was attempted");return;}
 auto settled=std::make_shared<bool>(false);auto* timer=new QTimer(core);timer->setSingleShot(true);const auto previous=core->onStopped;
 core->onStopped=[core,timer,settled,previous,done]{
  if(*settled)return;*settled=true;timer->stop();timer->deleteLater();
  // Restore after this std::function returns, so its captures stay alive.
  QTimer::singleShot(0,core.data(),[core,previous,done]{if(core)core->onStopped=previous;if(previous)previous();done({});});
 };
 QObject::connect(timer,&QTimer::timeout,core.data(),[core,timer,settled,previous,done,timeoutMessage]{
  if(*settled)return;*settled=true;timer->deleteLater();if(core){core->withdrawStop();core->onStopped=previous;}done(timeoutMessage);
 });
 timer->start(60000);core->stop(); // asked again every few seconds while Core is busy
}
void stopWalletCoreForUpdate(QWidget* widget,std::function<void(QString)> done){
 auto* view=dynamic_cast<WalletCoreView*>(widget);if(!view){done("Wallet runtime is unavailable");return;}
 stopVerifiedWalletCore(view,std::move(done),QStringLiteral("Core did not confirm a graceful shutdown; update was held"));
}
void stopWalletCoreForClose(QWidget* widget,std::function<void(QString)> done){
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
 // Let an existing launch finish ownership verification. Cancelling it here
 // could discard the only route to a detached Core before it is identified.
 const auto check=[view,core,timer,wait,finish]{
  if(!timer->isActive())return;
  if(core->startPending()||(core->processId()&&!core->connected())){
   if(wait.elapsed()<30000)return;
   timer->stop();timer->deleteLater();
   finish(QStringLiteral("Core startup or ownership verification has not finished. Horizon is still open. Retry closing once Core is ready."));
   return;
  }
  timer->stop();timer->deleteLater();
  stopVerifiedWalletCore(view,finish,QStringLiteral("Core did not confirm a graceful shutdown. Horizon is still open. Retry closing once Core is ready."));
 };
 QObject::connect(timer,&QTimer::timeout,view,check);
 timer->start();
 QTimer::singleShot(0,timer,check);
}
void restartWalletCore(QWidget* widget,std::function<void(QString)> done){
 auto* view=dynamic_cast<WalletCoreView*>(widget);if(!view){done("Wallet runtime is unavailable");return;}
 const QPointer<pgn::wallet::CoreRuntime> core(view->networkRuntime());
 // A node that no longer answers is the reason to restart it: it is asked to stop until it does.
 stopVerifiedWalletCore(view,[core,done=std::move(done)](QString error){
  if(core&&!core->startPending())core->launch(); // held stop: the same node stays, its watch resumes
  done(error);
 },QStringLiteral("The node is still busy and did not stop. It was left running; try again in a minute."),true);
}
void readWalletSigningIdentity(QWidget* widget,const QString& address,std::function<void(QJsonValue,QString)> consume){if(auto* view=dynamic_cast<WalletCoreView*>(widget))view->networkRuntime()->serviceWalletRequest("getaddressinfo",{address},std::move(consume));else consume({},"Wallet signing identity unavailable");}
void requestWalletAudit(QWidget* widget,const QString& method,const QJsonArray& params,std::function<void(QJsonValue,QString)> consume){if(auto* view=dynamic_cast<WalletCoreView*>(widget))view->networkRuntime()->auditRequest(method,params,std::move(consume));else consume({},"Wallet audit view unavailable");}
void signWalletAudit(QWidget* widget,const QString& address,const QString& challenge,std::function<void(QJsonValue,QString)> consume){if(auto* view=dynamic_cast<WalletCoreView*>(widget))view->networkRuntime()->signAuditChallenge(address,challenge,std::move(consume));else consume({},"Wallet audit view unavailable");}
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
void signWalletSocialAccess(QWidget* widget,const QString& session,const QString& genesis,const QString& script,const QString& community,const QByteArray& source,std::function<void(QString,QString)> done){if(auto* view=dynamic_cast<WalletCoreView*>(widget))view->networkRuntime()->signSocialAccessConsent(session,genesis,script,community,source,std::move(done));else done({},"Verified community signer unavailable");}
void signWalletSocial(QWidget* widget,const QString& address,const QString& genesis,const QString& script,const QByteArray& message,std::function<void(QJsonValue,QString)> consume){if(auto* view=dynamic_cast<WalletCoreView*>(widget))view->networkRuntime()->signSocialEnvelope(address,genesis,script,message,std::move(consume));else consume({},"Wallet Social signer unavailable");}
void verifyWalletSocial(QWidget* widget,const QString& genesis,const QString& script,const QByteArray& message,const QString& signature,std::function<void(bool,QString)> consume){if(auto* view=dynamic_cast<WalletCoreView*>(widget))view->networkRuntime()->verifySocialEnvelope(genesis,script,message,signature,std::move(consume));else consume(false,"Wallet Social verifier unavailable");}
void inspectWalletBlock(QWidget* widget,const QString& hash){if(auto* view=dynamic_cast<WalletCoreView*>(widget))view->inspectBlock(hash);}
std::optional<pgn::wallet::GoldBlockReading> walletGoldBlockReading(const QWidget* widget,
    const pgn::wallet::ChainObservation& tip,const QDateTime& now){
 if(const auto* view=dynamic_cast<const WalletCoreView*>(widget))return view->goldBlockReading(tip,now);
 return {};
}
void bindWalletPeerNetworkPlaces(QWidget* widget,std::function<QString()> places){
 if(auto* view=dynamic_cast<WalletCoreView*>(widget);view&&view->networkPeers)view->networkPeers->networkPlaces=std::move(places);
}
void bindWalletNetworkMetrics(QWidget* widget,QWidget* owner,std::function<void(const QJsonObject&,const QString&)> receive){if(auto* view=dynamic_cast<WalletCoreView*>(widget))view->observeNetworkMetrics(owner,std::move(receive));else receive({},"Wallet network view unavailable");}
void observeWalletGatewaySearch(QWidget* widget,const QString& tip,const QJsonObject& sample){if(auto* view=dynamic_cast<WalletCoreView*>(widget))view->observeGatewaySearch(tip,sample);}

}
