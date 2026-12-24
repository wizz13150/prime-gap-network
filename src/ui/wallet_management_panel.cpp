#include "ui/wallet_management_panel.h"
#include "ui/wallet_style.h"
#include <QCheckBox>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QFontDatabase>
#include <QGroupBox>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>
#include <QRegularExpression>
#include <QSet>
#include <QResizeEvent>
#include <QSpinBox>
#include <QTableWidget>
#include <QToolButton>
#include <QVBoxLayout>
#include <algorithm>
namespace pgn::ui {
WalletManagementPanel::WalletManagementPanel(pgn::wallet::WalletManager* manager,QWidget* parent,const QString& genesis):QWidget(parent),manager_(manager){
 setObjectName("pgn-wallet-management");auto textFont=QFontDatabase::systemFont(QFontDatabase::GeneralFont);
#ifdef Q_OS_WIN
 textFont.setFamily("Segoe UI");
#endif
 textFont.setPointSize(10);setFont(textFont);
 setStyleSheet("QLabel,QComboBox,QGroupBox{font-size:10pt;font-weight:400;font-family:'"+textFont.family()+"';}QGroupBox{border:1px solid #285662;border-radius:8px;margin-top:12px;padding:10px;}QGroupBox::title{subcontrol-origin:margin;left:12px;}QPushButton,QToolButton{font-size:10pt;font-weight:400;font-family:'"+textFont.family()+"';min-height:32px;padding:0 10px;}QToolButton{background:#0b3939;color:#69efc5;border:1px solid #4bc9b0;border-radius:7px;}QToolButton:disabled{color:#52757d;border-color:#23424a;background:#06171e;}");
 auto* outer=new QVBoxLayout(this);outer->setContentsMargins(0,0,0,4);outer->setSpacing(12);
 walletGroup_=new QGroupBox("Wallets");walletGroup_->setObjectName("pgn-wallet-management-wallets");outer->addWidget(walletGroup_);
 auto* walletGroupBox=new QVBoxLayout(walletGroup_);walletGroupBox->setSpacing(8);
 maintenance_=new QBoxLayout(QBoxLayout::TopToBottom);maintenance_->setSpacing(12);outer->addLayout(maintenance_);
 auto* group=new QGroupBox("PGN Core");group->setObjectName("pgn-wallet-management-core");maintenance_->addWidget(group,1,Qt::AlignTop);
 auto* box=new QVBoxLayout(group);box->setSpacing(8);
 auto* note=new QLabel("This Core node stores one copy of the blockchain for all your wallets.");note->setWordWrap(true);box->addWidget(note);
 location_=new QLabel;location_->setObjectName("pgn-wallet-core-location");location_->setTextFormat(Qt::PlainText);location_->setWordWrap(true);location_->setTextInteractionFlags(Qt::TextSelectableByMouse);box->addWidget(location_);
 auto* configuration=new QHBoxLayout;configure_=new QPushButton("Set up Core…");configure_->setObjectName("pgn-wallet-setup");configuration->addWidget(configure_);cancelChange_=new QPushButton("Cancel folder change");cancelChange_->setObjectName("pgn-wallet-cancel-folder-change");cancelChange_->hide();configuration->addWidget(cancelChange_);reload_=new QPushButton("Refresh wallets");reload_->setObjectName("pgn-wallet-list-refresh");configuration->addStretch();box->addLayout(configuration);
 setupFields_=new QWidget;setupFields_->setObjectName("pgn-wallet-location-fields");auto* setupBox=new QVBoxLayout(setupFields_);setupBox->setContentsMargins(0,0,0,0);auto* setupForm=new QFormLayout;
 directory_=new QLineEdit(pgn::wallet::defaultCoreDataDirectory(genesis));directory_->setObjectName("pgn-wallet-data-directory");auto* pathRow=new QHBoxLayout;pathRow->addWidget(directory_,1);auto* browse=new QPushButton("Browse…");pathRow->addWidget(browse);setupForm->addRow("Core data folder",pathRow);
 setupWallet_=new QLineEdit("PGN");setupWallet_->setObjectName("pgn-wallet-name");setupWallet_->setMaxLength(64);setupForm->addRow("Wallet name",setupWallet_);setupBox->addLayout(setupForm);
 disableWallet_=new QCheckBox("Run an existing Core without a wallet");
 disableWallet_->setObjectName("pgn-wallet-disabled");
 // The suggested folder and name suit nearly everyone: the two unusual choices stay folded.
 more_=new QToolButton;more_->setObjectName("pgn-wallet-setup-more");more_->setText("More options");more_->setCheckable(true);
 more_->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);more_->setArrowType(Qt::RightArrow);
 more_->setStyleSheet("QToolButton{border:0;background:transparent;color:#9fc4c4;padding:0;}QToolButton:hover{color:#e8fffb;}");
 setupBox->addWidget(more_,0,Qt::AlignLeft);
 options_=new QWidget;options_->setObjectName("pgn-wallet-setup-options");auto* optionBox=new QVBoxLayout(options_);optionBox->setContentsMargins(0,0,0,0);
 options_->hide();setupBox->addWidget(options_);
 connect(more_,&QToolButton::toggled,this,[this](bool open){options_->setVisible(open);more_->setArrowType(open?Qt::DownArrow:Qt::RightArrow);});
 optionBox->addWidget(disableWallet_);
 preserveNetwork_=new QCheckBox("Keep existing Core network settings");
 preserveNetwork_->setObjectName("pgn-wallet-use-existing-network");
 optionBox->addWidget(preserveNetwork_);
 auto* networkFields=new QWidget;
 auto* networkForm=new QFormLayout(networkFields);
 networkForm->setContentsMargins(0,0,0,0);
 existingRpcPort_=new QSpinBox;
 existingRpcPort_->setObjectName("pgn-wallet-existing-rpc-port");
 existingPeerPort_=new QSpinBox;
 existingPeerPort_->setObjectName("pgn-wallet-existing-peer-port");
 for(auto* port:{existingRpcPort_,existingPeerPort_}) {
  port->setRange(0,65535);
  port->setSpecialValueText("Choose a port");
 }
 existingPeers_=new QLineEdit;
 existingPeers_->setObjectName("pgn-wallet-existing-peers");
 existingPeers_->setPlaceholderText("host:port [IPv6]:port");
 existingPeers_->setMaxLength(16704);
 networkForm->addRow("Local RPC port",existingRpcPort_);
 networkForm->addRow("P2P port",existingPeerPort_);
 networkForm->addRow("Peer endpoints",existingPeers_);
 localPeerListener_=new QCheckBox("Listen for peers on this machine only");
 localPeerListener_->setObjectName("pgn-wallet-local-peer-listener");
 networkForm->addRow(localPeerListener_);
 auto* networkNote=new QLabel("Enter the existing settings. Close the previous Core before opening its folder.");
 networkNote->setWordWrap(true);
 networkForm->addRow(networkNote);
 optionBox->addWidget(networkFields);
 networkFields->hide();
 connect(preserveNetwork_,&QCheckBox::toggled,networkFields,&QWidget::setVisible);
 auto* setupActions=new QHBoxLayout;applySetup_=new QPushButton("Create node and wallet");applySetup_->setObjectName("pgn-wallet-create-initial");
 connect(preserveNetwork_,&QCheckBox::toggled,this,&WalletManagementPanel::updateSetupActions);
 connect(disableWallet_,&QCheckBox::toggled,this,&WalletManagementPanel::updateSetupActions);
 existingSetup_=new QPushButton("Open existing Core folder…");existingSetup_->setObjectName("pgn-wallet-open-core");setupActions->addWidget(applySetup_);setupActions->addWidget(existingSetup_);setupActions->addStretch();setupBox->addLayout(setupActions);box->addWidget(setupFields_);
 walletControls_=new QWidget;auto* walletBox=new QVBoxLayout(walletControls_);walletBox->setContentsMargins(0,0,0,0);walletGroupBox->addWidget(walletControls_);
 // Every wallet in one list: what it is called, whether Core has it open, what uses it. The buttons act on the chosen row.
 wallets_=new QTableWidget(0,3);wallets_->setObjectName("pgn-wallet-selector");wallets_->setAccessibleName("Wallets of this PGN Core");
 wallets_->setHorizontalHeaderLabels({"Name","State","Used for"});wallets_->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft|Qt::AlignVCenter);
 wallets_->horizontalHeader()->setHighlightSections(false);wallets_->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);wallets_->horizontalHeader()->setSectionResizeMode(2,QHeaderView::Stretch);
 wallets_->verticalHeader()->hide();wallets_->verticalHeader()->setDefaultSectionSize(32);wallets_->setShowGrid(false);wallets_->setAlternatingRowColors(true);wallets_->setWordWrap(false);
 wallets_->setEditTriggers(QAbstractItemView::NoEditTriggers);wallets_->setSelectionBehavior(QAbstractItemView::SelectRows);wallets_->setSelectionMode(QAbstractItemView::SingleSelection);wallets_->setTabKeyNavigation(false);
 wallets_->setStyleSheet("QTableWidget{font:13px 'Segoe UI';background:#061b22;alternate-background-color:#0a2830;color:#e8fffb;border:1px solid #17434d;border-radius:8px;outline:0;}"
  "QTableWidget::item{padding:5px 8px;border:0;}QTableWidget::item:selected{background:#0d4948;color:#ffffff;border:0;}"
  "QHeaderView::section{font:600 12px 'Segoe UI';color:#9fc4c4;background:#0a2830;border:0;border-bottom:1px solid #17434d;padding:7px 8px;}");
 walletBox->addWidget(wallets_);
 auto* chosen=new QHBoxLayout;select_=new QPushButton("Show in Wallet");select_->setObjectName("pgn-wallet-select");load_=new QPushButton("Open");load_->setObjectName("pgn-wallet-load");load_->setToolTip("Open this wallet in PGN Core.");
 close_=new QPushButton("Close");close_->setObjectName("pgn-wallet-close");backup_=new QPushButton("Back up wallet…");backup_->setObjectName("pgn-wallet-manage-back-up");
 for(auto* button:{select_,load_,close_,backup_})chosen->addWidget(button);chosen->addStretch();walletBox->addLayout(chosen);
 auto* actions=new QHBoxLayout;create_=new QPushButton("Create wallet…");create_->setObjectName("pgn-wallet-create");open_=new QToolButton;open_->setText("Open another wallet…");open_->setObjectName("pgn-wallet-open");open_->setPopupMode(QToolButton::InstantPopup);auto* menu=new QMenu(open_);auto* folder=menu->addAction("Open wallet folder…");auto* file=menu->addAction("Open wallet .dat file…");auto* restore=menu->addAction("Restore from a backup…");restore->setObjectName("pgn-wallet-restore");menu->addSeparator();auto* watch=menu->addAction("Watch addresses (read only)…");watch->setObjectName("pgn-wallet-watch");open_->setMenu(menu);
 actions->addWidget(create_);actions->addWidget(open_);actions->addWidget(reload_);actions->addStretch();walletBox->addLayout(actions);
 mining_=new QLabel("Your Mining wallet isn't in this list: its key is protected apart on this computer. No backup made here contains it, and Horizon can't back it up yet.");
 mining_->setObjectName("pgn-wallet-manage-mining");mining_->setWordWrap(true);mining_->setStyleSheet("color:#ffd9a6;background:#1a1408;border-left:3px solid #ffad4a;padding:7px 12px;");mining_->hide();walletGroupBox->addWidget(mining_);
 service_=new QLabel;service_->setObjectName("pgn-wallet-service-binding");service_->setTextFormat(Qt::PlainText);service_->setWordWrap(true);walletGroupBox->addWidget(service_);
 auto* software=new QHBoxLayout;auto* components=new QPushButton("Components…");components->setObjectName("pgn-wallet-components");software->addWidget(components);software->addStretch();box->addLayout(software);connect(components,&QPushButton::clicked,this,[this]{if(onComponents)onComponents();});
 bootstrapGroup_=new QGroupBox("Blockchain sync");bootstrapGroup_->setObjectName("pgn-wallet-management-sync");
 maintenance_->addWidget(bootstrapGroup_,1,Qt::AlignTop);bootstrapGroup_->hide();
 auto* syncBox=new QVBoxLayout(bootstrapGroup_);syncBox->setSpacing(8);
 auto* syncNote=new QLabel("On the first testnet sync, Horizon downloads a set of blocks for Core to verify. Use the button below to retry the download.");
 syncNote->setWordWrap(true);syncBox->addWidget(syncNote);
 bootstrap_=new QPushButton("Apply testnet bootstrap");bootstrap_->setObjectName("pgn-wallet-chain-bootstrap");syncBox->addWidget(bootstrap_,0,Qt::AlignLeft);
 bootstrapStatus_=new QLabel;bootstrapStatus_->setObjectName("pgn-wallet-chain-bootstrap-status");
 bootstrapStatus_->setTextFormat(Qt::PlainText);bootstrapStatus_->setWordWrap(true);bootstrapStatus_->hide();syncBox->addWidget(bootstrapStatus_);
 connect(bootstrap_,&QPushButton::clicked,this,[this]{if(onChainBootstrap)onChainBootstrap();});
 message_=new QLabel;message_->setObjectName("pgn-wallet-management-status");message_->setTextFormat(Qt::PlainText);message_->setWordWrap(true);message_->setAccessibleName("Wallet management status");outer->addWidget(message_);outer->addStretch();
 connect(configure_,&QPushButton::clicked,this,[this]{setupFields_->setVisible(setupFields_->isHidden());});connect(reload_,&QPushButton::clicked,this,[this]{manager_->refresh();});
 connect(browse,&QPushButton::clicked,this,[this]{const auto path=QFileDialog::getExistingDirectory(this,"Choose PGN Core data folder",directory_->text());if(!path.isEmpty())directory_->setText(path);});
 const auto apply=[this](bool existing){
  if(setupBusy_||pending_||!onApplySetup)return;
  setupBusy_=true;
  setupError_.clear();
  setupFields_->setEnabled(false);
  message_->setText("Checking PGN Core files…");
  const bool walletDisabled=disableWallet_->isChecked();
  onApplySetup({QDir::cleanPath(directory_->text().trimmed()),
                walletDisabled?QString{}:setupWallet_->text().trimmed(),existing,walletDisabled});
 };
 apply_=apply;
 connect(applySetup_,&QPushButton::clicked,this,[this,apply]{apply(configured_);});
 connect(existingSetup_,&QPushButton::clicked,this,[this,apply]{const auto path=QFileDialog::getExistingDirectory(this,"Open existing PGN Core data folder",directory_->text());if(path.isEmpty())return;directory_->setText(path);apply(true);});
 connect(cancelChange_,&QPushButton::clicked,this,[this]{if(onCancelChange)onCancelChange();});
 chooseBackup=[this]{return QFileDialog::getOpenFileName(this,"Choose the backup of a PGN Core wallet",{},"Wallet backup (*.dat *.bak *.sqlite);;All files (*)");};
 nameRestored=[this](const QString& suggested){bool okay=false;
  const auto name=QInputDialog::getText(this,"Restore a wallet","Name of the restored wallet (letters, digits, _ or -).\nThe backup file stays as it is, and no wallet already here is replaced.",QLineEdit::Normal,suggested,&okay);return okay?name.trimmed():QString{};};
 connect(restore,&QAction::triggered,this,[this]{
  const auto path=chooseBackup();if(path.isEmpty())return;
  // The name of the file, made into a wallet name nobody uses here yet.
  auto base=QFileInfo(path).completeBaseName();base.replace(QRegularExpression("[^A-Za-z0-9_-]+"),"-");base.remove(QRegularExpression("^-+|-+$"));base=base.left(48);if(base.isEmpty()||base=="wallet")base="restored";
  QSet<QString> used;for(const auto& row:manager_->wallets())used.insert(row.toObject().value("name").toString().toLower());
  auto suggested=base;for(int i=2;used.contains(suggested.toLower());++i)suggested=base+"-"+QString::number(i);
  const auto name=nameRestored(suggested);if(!name.isEmpty())manager_->restore(name,path);
 });
 connect(create_,&QPushButton::clicked,this,[this]{bool okay=false;const auto name=QInputDialog::getText(this,"Create PGN wallet","Wallet name (letters, digits, _ or -)",QLineEdit::Normal,{},&okay);if(okay)manager_->create(name.trimmed());});
 connect(folder,&QAction::triggered,this,[this]{const auto path=QFileDialog::getExistingDirectory(this,"Open existing PGN wallet folder",manager_->walletDirectory());if(!path.isEmpty())manager_->open(path);});
 // Task WA: a wallet with no private key that only watches public addresses (another computer's mining address).
 connect(watch,&QAction::triggered,this,[this]{
  bool okay=false;const auto name=QInputDialog::getText(this,"Watch addresses (read only)","Name of the read-only wallet (letters, digits, _ or -)",QLineEdit::Normal,"watched",&okay);if(!okay)return;
  const auto text=QInputDialog::getMultiLineText(this,"Watch addresses (read only)","Public addresses to watch, one per line (up to 20).\nNo private key is asked or stored: this wallet can show balances and rewards, never send.",{},&okay);if(!okay)return;
  manager_->watch(name.trimmed(),text.split(QLatin1Char('\n'),Qt::SkipEmptyParts));
 });
 connect(file,&QAction::triggered,this,[this]{const auto path=QFileDialog::getOpenFileName(this,"Open existing PGN wallet file",manager_->walletDirectory(),"Core wallet (*.dat)");if(!path.isEmpty())manager_->open(path);});
 connect(load_,&QPushButton::clicked,this,[this]{manager_->load(chosenWallet());});connect(select_,&QPushButton::clicked,this,[this]{manager_->select(chosenWallet());});connect(close_,&QPushButton::clicked,this,[this]{manager_->unload(chosenWallet());});
 connect(backup_,&QPushButton::clicked,this,[this]{if(onBackup)onBackup(chosenWallet());});
 connect(wallets_,&QTableWidget::itemSelectionChanged,this,[this]{updateWalletActions();});
 refresh();
}
void WalletManagementPanel::updateSetupActions(){
 const bool walletDisabled=disableWallet_->isChecked();
 setupWallet_->setEnabled(!walletDisabled);
 applySetup_->setEnabled(!preserveNetwork_->isChecked()&&(configured_||!walletDisabled));
 applySetup_->setText(configured_?(walletDisabled!=walletDisabled_?"Save Core settings":"Save Core folder"):"Create node and wallet");
}
void WalletManagementPanel::present(const QString& network,const QString& directory,bool configured,bool pending,const QString& pendingDirectory,const QString& savedWallet,bool walletDisabled,const QString& walletDirectory){
 bootstrapGroup_->setVisible(configured&&bool(onChainBootstrap));
 const bool changed=configured_!=configured||walletDisabled_!=walletDisabled;
 configured_=configured;
 pending_=pending;
 walletDisabled_=walletDisabled;
 if(changed)disableWallet_->setChecked(walletDisabled);
 if(changed&&walletDisabled)more_->setChecked(true);
 // A profile may keep its wallets outside the chain folder (Core -walletdir): show the folder really used.
 const auto wallets=walletDirectory.isEmpty()?QDir(directory).filePath(network=="test"?"testnet/wallets":"wallets"):QDir::cleanPath(walletDirectory);
 location_->setText(configured?QString("Network: %1\nCurrent Core data folder: %2\n%3: %4").arg(network,QDir::toNativeSeparators(directory),QString(walletDirectory.isEmpty()?"Default wallet folder":"Wallet folder"),QDir::toNativeSeparators(wallets)):"To get started, click Create node and wallet. You can use the suggested folder as it is. To reuse an existing node, choose Open existing Core folder. Existing wallet files are preserved.");
 if(configured&&walletDisabled)
  location_->setText(QString("Network: %1\nCurrent Core data folder: %2\nWallet disabled").arg(network,directory));
 configure_->setText(walletDisabled?"Change Core settings…":"Change Core folder…");
 configure_->setVisible(configured);
 configure_->setToolTip("Choose the Core data folder and wallet mode. Existing files are preserved.");
 walletGroup_->setVisible(configured&&!walletDisabled);
 if(!configured||changed)setupFields_->setVisible(!configured);
 setupFields_->setEnabled(!pending&&!setupBusy_);
 existingSetup_->setVisible(!configured);
 if(configured)preserveNetwork_->setChecked(false);
 preserveNetwork_->setVisible(!configured);
 updateSetupActions();
 if(configured&&!directory.isEmpty()){directory_->setText(directory);if(!savedWallet.isEmpty())setupWallet_->setText(savedWallet);else if(!manager_->serviceWallet().isEmpty())setupWallet_->setText(manager_->serviceWallet());}
 configure_->setEnabled(!pending);cancelChange_->setVisible(pending);
 if(pending)location_->setText(location_->text()+"\nScheduled Core data folder: "+pendingDirectory+"\nWaiting for the current Core to stop cleanly. Reopening Horizon while Core is still running keeps the current folder.");
}
std::optional<pgn::wallet::ExistingCoreNetworkSelection> WalletManagementPanel::existingNetworkSettings() const
{
 if(configured_||!preserveNetwork_->isChecked())return std::nullopt;
 return pgn::wallet::ExistingCoreNetworkSelection{existingRpcPort_->value(),existingPeerPort_->value(),
  existingPeers_->text().split(QRegularExpression("\\s+"),Qt::SkipEmptyParts),localPeerListener_->isChecked()};
}
void WalletManagementPanel::resizeEvent(QResizeEvent* event){
 const auto direction=event->size().width()>=880?QBoxLayout::LeftToRight:QBoxLayout::TopToBottom;
 if(maintenance_->direction()!=direction)maintenance_->setDirection(direction);
 QWidget::resizeEvent(event);
}
void WalletManagementPanel::setChainBootstrapStatus(const QString& status,bool finished){
 bootstrap_->setEnabled(finished);bootstrapStatus_->setText(status);bootstrapStatus_->setVisible(!status.isEmpty());
}
void WalletManagementPanel::showConnectionIssue(const QString& reason){setupFields_->setVisible(true);message_->setText("The existing wallet could not be reconnected. "+reason);}
bool WalletManagementPanel::createSuggested(){
 if(configured_||pending_||setupBusy_||!apply_||!onApplySetup||preserveNetwork_->isChecked()||disableWallet_->isChecked()||
    !applySetup_->isEnabled()||directory_->text().trimmed().isEmpty()||setupWallet_->text().trimmed().isEmpty())return false;
 apply_(false);return true;
}
void WalletManagementPanel::finishSetup(const QString& error){setupBusy_=false;setupError_=error;setupFields_->setEnabled(!pending_);message_->setText(error);}
void WalletManagementPanel::refresh(){
 const auto rows=manager_->wallets();const bool had=wallets_->currentRow()>=0;const auto previous=chosenWallet();
 {
  const QSignalBlocker quiet(wallets_);wallets_->setRowCount(rows.size());int chosen=-1,displayed=-1;
  for(int at=0;at<rows.size();++at){
   const auto row=rows[at].toObject();const auto name=row.value("name").toString();QStringList uses;
   if(row.value("displayed").toBool())uses.append("Shown in Wallet");
   if(row.value("service").toBool())uses.append("Mining and audits");
   const QStringList cells{name.isEmpty()?QString("(default wallet)"):name,row.value("loaded").toBool()?"Open":"Closed",uses.join(" · ")};
   for(int column=0;column<3;++column){auto* item=wallets_->item(at,column);if(!item)wallets_->setItem(at,column,item=new QTableWidgetItem);if(item->text()!=cells[column])item->setText(cells[column]);item->setToolTip(plainTip(cells[column]));
    if(column==0)item->setData(Qt::UserRole,name);if(column==1)item->setForeground(row.value("loaded").toBool()?QColor("#69efc5"):QColor("#9fc4c4"));}
   if(had&&name==previous)chosen=at;if(name==manager_->displayWallet())displayed=at;
  }
  if(chosen<0)chosen=displayed;
  if(chosen>=0)wallets_->selectRow(chosen);else{wallets_->setCurrentCell(-1,-1);wallets_->clearSelection();}
  // Up to eight wallets are read without scrolling; a longer list scrolls.
  wallets_->setFixedHeight(wallets_->horizontalHeader()->sizeHint().height()+4+32*int(std::clamp<qsizetype>(rows.size(),2,8)));
 }
 updateWalletActions();
 service_->setText(manager_->ready()?QString("Mining / audit service wallet: %1. %2").arg(manager_->serviceWallet().isEmpty()?"(default wallet)":manager_->serviceWallet(),manager_->isLoaded(manager_->serviceWallet())?"Display selection leaves this binding unchanged.":"Not loaded. Services wait for this wallet; displaying another wallet keeps the original binding."):"The service wallet is established only after Core verifies the network and genesis.");
 message_->setText(setupError_.isEmpty()?manager_->message():setupError_);
}
QString WalletManagementPanel::chosenWallet()const{const auto* item=wallets_->currentRow()<0?nullptr:wallets_->item(wallets_->currentRow(),0);return item?item->data(Qt::UserRole).toString():QString{};}
void WalletManagementPanel::setMiningWalletPresent(bool present){mining_->setVisible(present);}
void WalletManagementPanel::updateWalletActions(){
 const auto selected=chosenWallet();const bool known=wallets_->currentRow()>=0,loaded=known&&manager_->isLoaded(selected);
 const bool available=manager_->ready()&&!manager_->busy();for(auto* button:{reload_,create_})button->setEnabled(available);open_->setEnabled(available);
 select_->setEnabled(available&&loaded&&selected!=manager_->displayWallet());load_->setEnabled(available&&known&&!loaded);close_->setEnabled(available&&loaded&&selected!=manager_->serviceWallet()&&selected!=manager_->displayWallet());
 backup_->setVisible(bool(onBackup));backup_->setEnabled(available&&loaded);backup_->setToolTip(loaded?"Save a copy of this wallet to a file.":"Open this wallet first: PGN Core writes the copy itself.");
 close_->setToolTip(selected==manager_->serviceWallet()?"The mining and audit service wallet stays loaded to preserve signed work.":selected==manager_->displayWallet()?"Select another wallet before closing this wallet.":"Unload this wallet from Core; its files remain intact.");
}
}
