#include "app/horizon_user_paths.h"
// MIT. Genuine local Core key custody and explicitly selected public-only workers.
#include "ui/vanity_view.h"
#include "ui/vanity_runtime.h"
#include "mining/ssh_snapshot_transport.h"
#include "ui/panel_style.h"
#include <QDirIterator>
#include <QStyledItemDelegate>
#include <QPainter>
#include <QPainterPath>
#include <QStyle>
#include <QMouseEvent>
#include <QKeyEvent>
#include "ui/vanity_batch.h"
#include "ui/vanity_import_count.h"
#include "ui/vanity_device_picker.h"
#include "wallet/vanity_result_store.h"
#include "wallet/core_runtime.h"
#include <QFileDialog>
#include <QInputDialog>
#include <QPointer>
#include <bit>
#include <QSysInfo>
#ifdef Q_OS_WIN
#include <windows.h>
#endif
#include <QSpinBox>
#include <QProgressBar>
#include "ui/vanity_estimate.h"
#include "ui/wallet_style.h"
#include "ui/render/chart_chip.h"
#include <QTableWidget>
#include <QHeaderView>
#include <QButtonGroup>
#include <QDateTime>
#include <QStandardPaths>
#include <QSignalBlocker>
#include <QWidget>
#include <QFrame>
#include <QResizeEvent>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QGridLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QCheckBox>
#include <QMessageBox>
#include <QProcess>
#include <QFile>
#include <QSaveFile>
#include <QFileInfo>
#include <QDir>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QCryptographicHash>
#include <QTimer>
#include <QUuid>
#include <QRegularExpression>
#include <QCoreApplication>
#include <QSet>
#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrentRun>
#include <QElapsedTimer>
#include <atomic>
#include <functional>
#include <memory>
#include <vector>
namespace pgn::ui {
namespace {
void paintVanityCheck(QPainter& painter,QRectF area,bool checked,bool enabled){
 painter.save();painter.setRenderHint(QPainter::Antialiasing);painter.setPen(QPen(enabled?QColor("#4d9898"):QColor("#35535b"),1));painter.setBrush(checked?QColor("#247f70"):QColor("#08242d"));painter.drawRoundedRect(area,3,3);
 if(checked){QPainterPath tick;tick.moveTo(area.left()+3,area.center().y());tick.lineTo(area.left()+6,area.bottom()-3);tick.lineTo(area.right()-2,area.top()+3);painter.setPen(QPen(QColor("#effff7"),1.7,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));painter.drawPath(tick);}painter.restore();
}
class VanityCheckDelegate final:public QStyledItemDelegate {
public:
 explicit VanityCheckDelegate(QObject* parent):QStyledItemDelegate(parent){}
 void paint(QPainter* painter,const QStyleOptionViewItem& option,const QModelIndex& index)const override{
  QStyleOptionViewItem background(option);initStyleOption(&background,index);background.features&=~QStyleOptionViewItem::HasCheckIndicator;background.text.clear();option.widget->style()->drawControl(QStyle::CE_ItemViewItem,&background,painter,option.widget);
  paintVanityCheck(*painter,QRectF(option.rect.center().x()-7,option.rect.center().y()-7,14,14),index.data(Qt::CheckStateRole).toInt()==Qt::Checked,option.state&QStyle::State_Enabled);
 }
 bool editorEvent(QEvent* event,QAbstractItemModel* model,const QStyleOptionViewItem& option,const QModelIndex& index)override{
  bool toggle=false;if(event->type()==QEvent::MouseButtonRelease){const auto* mouse=static_cast<QMouseEvent*>(event);toggle=mouse->button()==Qt::LeftButton&&option.rect.contains(mouse->position().toPoint());}
  else if(event->type()==QEvent::KeyPress)toggle=static_cast<QKeyEvent*>(event)->key()==Qt::Key_Space;
  if(!toggle||!(index.flags()&Qt::ItemIsEnabled)||!(index.flags()&Qt::ItemIsUserCheckable))return false;
  return model->setData(index,index.data(Qt::CheckStateRole).toInt()==Qt::Checked?Qt::Unchecked:Qt::Checked,Qt::CheckStateRole);
 }
};
// The saved address with what was asked for in the accent: the network prefix
// is quiet, the chosen start and end stand out. No vanity tool surveyed does it.
class VanityAddressDelegate final:public QStyledItemDelegate {
public:
 enum Role {FixedLength=Qt::UserRole+10,StartLength,EndLength};
 using QStyledItemDelegate::QStyledItemDelegate;
 void paint(QPainter* painter,const QStyleOptionViewItem& option,const QModelIndex& index)const override{
  QStyleOptionViewItem cell(option);initStyleOption(&cell,index);const QString text=cell.text;cell.text.clear();option.widget->style()->drawControl(QStyle::CE_ItemViewItem,&cell,painter,option.widget);
  const QFontMetrics metrics(cell.font);const QRect area=option.rect.adjusted(8,0,-8,0);painter->save();painter->setFont(cell.font);
  if(metrics.horizontalAdvance(text)>area.width()){painter->setPen(QColor("#e8fffb"));painter->drawText(area,Qt::AlignVCenter|Qt::AlignLeft,metrics.elidedText(text,Qt::ElideMiddle,area.width()));painter->restore();return;}
  const int fixed=index.data(FixedLength).toInt(),start=index.data(StartLength).toInt(),end=index.data(EndLength).toInt();
  const std::pair<QString,const char*> parts[]{{text.left(fixed),"#6f9296"},{text.mid(fixed,start),"#69efc5"},{text.mid(fixed+start,text.size()-fixed-start-end),"#e8fffb"},{text.right(end),"#69efc5"}};
  int x=area.left();for(const auto& [part,colour]:parts){painter->setPen(QColor(colour));painter->drawText(QRect(x,area.top(),area.right()-x,area.height()),Qt::AlignVCenter|Qt::AlignLeft,part);x+=metrics.horizontalAdvance(part);}
  painter->restore();
 }
};
// The wallet's own styles (wallet_style.h): outline buttons, one pgn_primary button, its
// tables and captions; the chips of its charts; the progress bar of the versions window.
// Only the pattern field is specific: one standard field holding the fixed prefix and two inputs.
QString vanityStyle(){return dataPanelStyle()+WalletAccountStyle()+QStringLiteral(
 "QLabel#pgn-vanity-title{font:600 15px 'Segoe UI';letter-spacing:1px;color:#e8fffb;}"
 "QLabel[vanityRole=step]{font:600 13px 'Segoe UI';color:#e8fffb;} QLabel[vanityRole=status]{color:#e8fffb;}"
 "QLabel[vanityRole=quiet]{font:12px 'Segoe UI';color:#6f9296;}"
 "QFrame#pgn-vanity-prefix-field{background:#08242d;border:1px solid #286d73;border-radius:7px;}"
 "QFrame#pgn-vanity-prefix-field[focused=true]{border-color:#69efc5;}"
 "QFrame#pgn-vanity-fixed-prefix{background:transparent;border:0;}"
 "QLabel#pgn-vanity-fixed-namespace,QLabel#pgn-vanity-pattern-join{font:15px 'Segoe UI';color:#6f9296;}"
 "QLineEdit#pgn-vanity-prefix,QLineEdit#pgn-vanity-suffix{font:600 15px 'Segoe UI';color:#e8fffb;background:transparent;border:0;padding:10px 2px;}"
 "QSpinBox#pgn-vanity-count{background:#08242d;color:#e8fffb;border:1px solid #286d73;border-radius:7px;padding:3px 6px;}"
 "QSpinBox#pgn-vanity-count:disabled{color:#6f9296;border-color:#17434d;} QSpinBox QLineEdit{border:0;background:transparent;padding:0;}"
 "QLabel#pgn-vanity-found-count{color:#69efc5;font:600 13px 'Segoe UI';}"
 "QProgressBar#pgn-vanity-chance{background:#0d303a;color:#e3ffff;border:1px solid #2b6570;border-radius:5px;text-align:center;font-size:12px;font-weight:600;}"
 "QProgressBar#pgn-vanity-chance::chunk{background:#207d73;border-radius:4px;}"
 "QCheckBox{background:transparent;padding:2px;color:#c5d4dd;}"
 "QCheckBox::indicator{width:14px;height:14px;border:1px solid #65828d;border-radius:3px;background:#07111b;}"
 "QCheckBox::indicator:checked{background:#70caa4;border-color:#b2f1d4;}"
 "QCheckBox::indicator:disabled{background:#16232a;border-color:#33444d;}");}
QLabel* label(const QString& text,const char* role){auto* item=new QLabel(text);item->setProperty("vanityRole",role);item->setWordWrap(qstrcmp(role,"step")!=0);
 if(qstrcmp(role,"caption")==0)item->setStyleSheet(WalletCaptionStyle());else if(qstrcmp(role,"hint")==0)item->setStyleSheet(WalletHintStyle());return item;}
struct Segment {int id;QString text,name;};
// Exclusive choices as the wallet chart's chips (Prefix, Suffix, Both; 1, 5, 10, Continuous).
QHBoxLayout* chips(QButtonGroup* group,std::initializer_list<Segment> choices,int checked){
 group->setExclusive(true);auto* row=new QHBoxLayout;row->setSpacing(6);
 for(const auto& choice:choices){auto* chip=new ChartChip(choice.text);chip->setObjectName(choice.name);chip->setChecked(choice.id==checked);group->addButton(chip,choice.id);row->addWidget(chip);}
 return row;
}
QLineEdit* patternInput(const char* name,const QString& placeholder,const QString& accessible,int length){
 auto* input=new QLineEdit;input->setObjectName(name);input->setAccessibleName(accessible);input->setMaxLength(length);input->setPlaceholderText(placeholder);
 auto palette=input->palette();palette.setColor(QPalette::PlaceholderText,QColor(159,196,196,120));input->setPalette(palette);return input;
}
class VanityView final:public QWidget {
 struct Device {QCheckBox* box;QString host,mask;};
 // hashed and elapsed count since the device started: the page shows their average speed (keys tried / time).
 struct Worker {QProcess* process{};QString host,id;QByteArray pending;bool finished{};quint64 hashed{};qint64 elapsed{};};
 QString root_,directory_,helper_,remote_,gpuLease_,vaultDirectory_;pgn::mining::SshObservationEndpoint sshEndpoint_;QJsonObject profile_,job_,winner_;QList<Device> devices_;QList<std::shared_ptr<Worker>> workers_;
 QLineEdit* prefix_{};QLineEdit* suffix_{};QLineEdit* address_{};QLabel* state_{};VanityDevicePicker* devicePicker_{};QPushButton* generate_{};QPushButton* cancel_{};QCheckBox* gpu_{};
 QButtonGroup* patternModes_{};QLabel* patternFeedback_{};QLabel* patternJoin_{};QTimer* patternValidation_{};quint64 patternRevision_{};bool patternReady_{};
 bool testnet_{};QPointer<pgn::wallet::CoreRuntime> runtime_;QPushButton *export_{},*import_{},*importFile_{},*importKey_{};bool keyOperation_{};
 std::shared_ptr<bool> callbacksAlive_{std::make_shared<bool>(true)};
 std::shared_ptr<std::atomic_bool> commandsStopped_{std::make_shared<std::atomic_bool>(false)};
 VanityBatch batch_;std::uint64_t item_{},preparingToken_{};QSpinBox* count_{};QButtonGroup* countChoices_{};QLabel* batchCount_{};QTableWidget* results_{};QPushButton* older_{};QPushButton* newer_{};
 QBoxLayout *composer_{},*keyActions_{};QFrame* patternField_{};QLabel *preview_{},*stats_{},*saved_{},*empty_{};QProgressBar* chance_{};
 double lastRate_{},searchDifficulty_{1};int addressLength_{};
 VanityGpuServices gpuServices_;bool closing_{};std::function<void()> drained_;
 std::unique_ptr<pgn::wallet::VanityResultStore> store_;QSet<QString> checked_,imported_;QString importedBinding_;int pageOffset_{};bool devicePrepared_{};
 QSet<QString> cancelling_;bool busy_{},cancelled_{},resume_{},finalizing_{},polling_{};int waitCount_{};
 using Done=std::function<void(QJsonObject)>;
 struct RuntimeVerdict {QJsonObject profile;QString error;};
 struct RuntimeWaiter {std::function<void()> ready;std::function<void(QString)> failed;};
 std::vector<RuntimeWaiter> runtimeWaiters_,queuedRuntimeWaiters_;bool runtimeChecking_{},runtimeCheckFull_{},queuedRuntimeFull_{};
 std::uint64_t startCheck_{},startCheckSerial_{};
public:
 explicit VanityView(QString root,pgn::wallet::CoreRuntime* runtime,QString vaultDirectory,bool testnet):root_(std::move(root)),vaultDirectory_(std::move(vaultDirectory)),testnet_(testnet),runtime_(runtime){
  setObjectName("pgn-vanity-generator");setStyleSheet(vanityStyle());
  auto* layout=new QVBoxLayout(this);layout->setContentsMargins(20,14,20,14);layout->setSpacing(12);
  // What the page does, and on which network.
  auto* heading=new QHBoxLayout;heading->setSpacing(12);auto* titles=new QVBoxLayout;titles->setSpacing(2);
  auto* title=new QLabel("VANITY ADDRESS");title->setObjectName("pgn-vanity-title");titles->addWidget(title);
  titles->addWidget(label(QString("Choose how your %1 address starts or ends. Horizon searches for it and keeps its private key protected on this PC.").arg(testnet_?"testnet":"mainnet"),"hint"));
  heading->addLayout(titles,1);layout->addLayout(heading);
  composer_=new QBoxLayout(QBoxLayout::LeftToRight);composer_->setSpacing(28);layout->addLayout(composer_);

  // Step 1, the pattern: one field that reads as the address itself, fixed network
  // prefix, chosen start, random middle (…), chosen end. Odds and time follow the typing.
  auto* pattern=card("pgn-vanity-pattern-card",3);
  auto* patternHeading=new QHBoxLayout;auto* patternTitle=label("1 · Pattern","step");patternTitle->setMinimumHeight(26);patternHeading->addWidget(patternTitle);patternHeading->addStretch();
  patternModes_=new QButtonGroup(this);patternHeading->addLayout(chips(patternModes_,{{0,"Prefix","pgn-vanity-mode-prefix"},{1,"Suffix","pgn-vanity-mode-suffix"},{2,"Both","pgn-vanity-mode-both"}},0));pattern->addLayout(patternHeading);
  patternField_=new QFrame;patternField_->setObjectName("pgn-vanity-prefix-field");auto* field=new QHBoxLayout(patternField_);field->setContentsMargins(12,0,8,0);field->setSpacing(0);
  auto* fixedGroup=new QFrame;fixedGroup->setObjectName("pgn-vanity-fixed-prefix");fixedGroup->setProperty("addressPrefix",fixedPrefix());auto* fixedLayout=new QHBoxLayout(fixedGroup);fixedLayout->setContentsMargins(0,0,0,0);
  auto* fixed=new QLabel(fixedPrefix());fixed->setObjectName("pgn-vanity-fixed-namespace");fixed->setAccessibleName(testnet_?"Fixed testnet network prefix tpgn":"Fixed mainnet network prefix PGN");fixed->setToolTip(QString("Every PGN %1 address starts with %2.").arg(testnet_?"testnet":"mainnet",fixedPrefix()));fixedLayout->addWidget(fixed);field->addWidget(fixedGroup);
  prefix_=patternInput("pgn-vanity-prefix","Prefix","Characters after the fixed network prefix",32);patternTitle->setBuddy(prefix_);field->addWidget(prefix_,1);
  patternJoin_=new QLabel("…");patternJoin_->setObjectName("pgn-vanity-pattern-join");patternJoin_->setToolTip("Random characters");field->addWidget(patternJoin_);
  suffix_=patternInput("pgn-vanity-suffix","Suffix","Address ending",testnet_?38:32);suffix_->setAlignment(Qt::AlignRight|Qt::AlignVCenter);field->addWidget(suffix_,1);pattern->addWidget(patternField_);
  preview_=label({},"quiet");preview_->setObjectName("pgn-vanity-preview");preview_->setTextFormat(Qt::RichText);pattern->addWidget(preview_);
  patternFeedback_=label({},"hint");patternFeedback_->setObjectName("pgn-vanity-pattern-feedback");patternFeedback_->setTextFormat(Qt::PlainText);pattern->addWidget(patternFeedback_);
  pattern->addStretch();
  pattern->addWidget(label(testnet_?"Case-sensitive Base58: letters and digits except 0, O, I and l. After tpgn comes G to Z or a to g.":"Case-sensitive Base58: letters and digits except 0, O, I and l.","quiet"));

  // Step 2, the search: devices, how many addresses, then the one filled button of the page.
  auto* search=card("pgn-vanity-quantity-card",2);auto* searchTitle=label("2 · Search","step");searchTitle->setMinimumHeight(26);search->addWidget(searchTitle);
  auto* options=new QGridLayout;options->setHorizontalSpacing(12);options->setVerticalSpacing(10);options->setColumnStretch(1,1);
  options->addWidget(label("Devices","caption"),0,0);devicePicker_=new VanityDevicePicker;options->addWidget(devicePicker_,0,1);
  gpu_=devicePicker_->addDevice("gpu-source","GPU · no qualified worker attached",VanityDevicePicker::Kind::Gpu,false,false);gpu_->setObjectName("pgn-vanity-gpu-wizz-3090");devicePicker_->selectionChanged=[this]{updateKeyActions();};
  options->addWidget(label("Addresses","caption"),1,0);countChoices_=new QButtonGroup(this);
  auto* quantity=chips(countChoices_,{{1,"1","pgn-vanity-count-1"},{5,"5","pgn-vanity-count-5"},{10,"10","pgn-vanity-count-10"},{0,"Continuous","pgn-vanity-count-0"}},1);
  quantity->addSpacing(8);count_=new QSpinBox;count_->setRange(1,1000);count_->setValue(1);count_->setObjectName("pgn-vanity-count");count_->setAccessibleName("Number of addresses");count_->setToolTip("Custom quantity: 1–1,000 addresses");count_->setFixedWidth(80);quantity->addWidget(count_);quantity->addStretch();options->addLayout(quantity,1,1);
  search->addLayout(options);search->addStretch();
  connect(countChoices_,&QButtonGroup::idClicked,this,[this](int n){count_->setEnabled(n!=0&&!busy_);if(n){const QSignalBlocker block(count_);count_->setValue(n);}showPatternReady();});
  connect(count_,qOverload<int>(&QSpinBox::valueChanged),this,[this](int n){countChoices_->setExclusive(false);for(auto* button:countChoices_->buttons())button->setChecked(countChoices_->id(button)==n);countChoices_->setExclusive(true);showPatternReady();});
  auto* actions=new QHBoxLayout;actions->setSpacing(8);generate_=new QPushButton("Find addresses");generate_->setObjectName("pgn-vanity-generate");generate_->setProperty("pgn_primary",true);cancel_=new QPushButton("Stop");cancel_->setObjectName("pgn-vanity-cancel");cancel_->setToolTip("Stop the search. Addresses already found are kept.");cancel_->setEnabled(false);actions->addWidget(generate_,1);actions->addWidget(cancel_);search->addLayout(actions);

  // The search as it runs: what it does, the chance a match turned up so far, the speed.
  auto* progress=new QFrame;progress->setObjectName("pgn-vanity-progress");auto* progressLayout=new QGridLayout(progress);progressLayout->setContentsMargins(0,0,0,0);progressLayout->setHorizontalSpacing(12);progressLayout->setVerticalSpacing(6);
  state_=label("Finding this computer's processors…","hint");state_->setObjectName("pgn-vanity-status");progressLayout->addWidget(state_,0,0);
  batchCount_=new QLabel("0 found");batchCount_->setObjectName("pgn-vanity-found-count");progressLayout->addWidget(batchCount_,0,1,Qt::AlignRight|Qt::AlignTop);
  chance_=new QProgressBar;chance_->setObjectName("pgn-vanity-chance");chance_->setRange(0,1000);chance_->setFormat("%p% chance so far");chance_->setFixedHeight(22);chance_->setAccessibleName("Chance that the current address was found");chance_->hide();progressLayout->addWidget(chance_,1,0,1,2);
  stats_=label({},"quiet");stats_->setObjectName("pgn-vanity-stats");stats_->hide();progressLayout->addWidget(stats_,2,0,1,2);progressLayout->setColumnStretch(0,1);layout->addWidget(progress);
  address_=new QLineEdit;address_->setReadOnly(true);address_->setObjectName("pgn-vanity-address");address_->setPlaceholderText("Generated address");address_->hide();layout->addWidget(address_);

  // Your addresses: kept on this PC, selectable for export or for the wallet.
  auto* paging=new QHBoxLayout;paging->setSpacing(8);paging->addWidget(label("Your addresses","step"));saved_=label({},"quiet");paging->addWidget(saved_);paging->addStretch();
  newer_=new QPushButton("Newer");older_=new QPushButton("Older");newer_->hide();older_->hide();paging->addWidget(newer_);paging->addWidget(older_);layout->addLayout(paging);
  results_=new QTableWidget;results_->setObjectName("pgn-vanity-results");results_->setColumnCount(6);results_->setHorizontalHeaderLabels({"✓","Address","Pattern","Network","Created","Private key"});results_->setEditTriggers(QAbstractItemView::NoEditTriggers);results_->setSelectionBehavior(QAbstractItemView::SelectRows);results_->setAlternatingRowColors(true);results_->verticalHeader()->hide();results_->verticalHeader()->setDefaultSectionSize(34);results_->setShowGrid(false);results_->setWordWrap(false);
  results_->setItemDelegateForColumn(0,new VanityCheckDelegate(results_));results_->setItemDelegateForColumn(1,new VanityAddressDelegate(results_));results_->horizontalHeaderItem(0)->setToolTip("Select or clear this page");results_->horizontalHeader()->setSectionResizeMode(QHeaderView::Fixed);results_->horizontalHeader()->setSectionResizeMode(1,QHeaderView::Stretch);results_->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft|Qt::AlignVCenter);results_->setTextElideMode(Qt::ElideMiddle);layout->addWidget(results_,1);
  empty_=new QLabel("Addresses you find appear here.\nTheir private keys stay protected on this PC, also after Horizon restarts.",results_->viewport());empty_->setObjectName("pgn-vanity-empty");empty_->setAlignment(Qt::AlignCenter);empty_->setWordWrap(true);
  keyActions_=new QBoxLayout(QBoxLayout::LeftToRight);keyActions_->setSpacing(8);auto* ownKeys=new QHBoxLayout;ownKeys->setSpacing(8);auto* otherKeys=new QHBoxLayout;otherKeys->setSpacing(8);export_=new QPushButton("Export selected…");export_->setObjectName("pgn-vanity-export-selected");import_=new QPushButton("I&mport selected into wallet");import_->setObjectName("pgn-vanity-import-selected");importFile_=new QPushButton("Import key &file…");importKey_=new QPushButton("Import &private key…");
  ownKeys->addWidget(export_);ownKeys->addWidget(import_);ownKeys->addStretch();auto* elsewhere=label("Keys from elsewhere:","quiet");elsewhere->setWordWrap(false);otherKeys->addStretch();otherKeys->addWidget(elsewhere);otherKeys->addWidget(importFile_);otherKeys->addWidget(importKey_);
  keyActions_->addLayout(ownKeys);keyActions_->addLayout(otherKeys);layout->addLayout(keyActions_);
  connect(export_,&QPushButton::clicked,this,[this]{exportSelected();});connect(import_,&QPushButton::clicked,this,[this]{importSelected();});connect(importFile_,&QPushButton::clicked,this,[this]{importFile();});connect(importKey_,&QPushButton::clicked,this,[this]{importPrivateKey();});
  connect(results_,&QTableWidget::itemChanged,this,[this](QTableWidgetItem* item){if(item->column()!=0)return;const auto id=item->data(Qt::UserRole).toString();if(item->checkState()==Qt::Checked)checked_.insert(id);else checked_.remove(id);updateKeyActions();});
  connect(results_->horizontalHeader(),&QHeaderView::sectionClicked,this,[this](int column){if(column!=0)return;bool all=true;for(int row=0;row<results_->rowCount();++row)all&=results_->item(row,0)->checkState()==Qt::Checked;for(int row=0;row<results_->rowCount();++row)results_->item(row,0)->setCheckState(all?Qt::Unchecked:Qt::Checked);});
  connect(newer_,&QPushButton::clicked,this,[this]{pageOffset_=std::max(0,pageOffset_-1000);loadResults();});connect(older_,&QPushButton::clicked,this,[this]{pageOffset_+=1000;loadResults();});
  for(auto* input:{prefix_,suffix_})input->installEventFilter(this);
  if(QFileInfo::exists(vaultRoot()+"/index/addresses.sqlite")){ensureStore();loadResults();}

  patternValidation_=new QTimer(this);patternValidation_->setSingleShot(true);patternValidation_->setInterval(140);connect(patternValidation_,&QTimer::timeout,this,[this]{validatePattern();});connect(prefix_,&QLineEdit::textChanged,this,[this]{patternInputChanged();});connect(suffix_,&QLineEdit::textChanged,this,[this]{patternInputChanged();});connect(patternModes_,&QButtonGroup::idClicked,this,[this](int){patternInputChanged();});patternInputChanged();
  connect(generate_,&QPushButton::clicked,this,[this]{begin();});connect(cancel_,&QPushButton::clicked,this,[this]{if(startCheck_){startCheck_=0;cancelled_=true;state_->setText("Search cancelled before it started.");busy(false);return;}batch_.stop();cancelled_=true;state_->setText("Cancelling selected workers safely…");stopWorkers();if(workers_.isEmpty()&&!polling_&&!preparingToken_)finish();});
  auto* cancellationClock=new QTimer(this);cancellationClock->setInterval(1500);connect(cancellationClock,&QTimer::timeout,this,[this]{if(busy_&&(cancelled_||!winner_.isEmpty()))stopWorkers();});cancellationClock->start();
  QTimer::singleShot(0,this,[this,accepted=callbacksAlive_]{if(*accepted){inventory();updateKeyActions();}});auto* keyClock=new QTimer(this);keyClock->setInterval(1000);connect(keyClock,&QTimer::timeout,this,[this]{updateKeyActions();});keyClock->start();
 }
 ~VanityView()override{
  *callbacksAlive_=false;*commandsStopped_=true;closing_=true;
  for(auto* timer:findChildren<QTimer*>())timer->stop();
  for(auto* child:findChildren<QObject*>())QObject::disconnect(child,nullptr,this,nullptr);
  for(const auto& worker:workers_)if(!worker->finished&&worker->host=="local"&&!directory_.isEmpty()){QFile cancel(directory_+"/cpu.cancel");if(cancel.open(QIODevice::WriteOnly))cancel.write("stop\n");}
  // All asked to end first, then waited for together: 1.5 s in all, not 1.5 s for each worker.
  const auto workers=findChildren<QProcess*>();QElapsedTimer ending;ending.start();
  for(auto* process:workers)if(process->state()!=QProcess::NotRunning)process->kill();
  for(auto* process:workers)if(process->state()!=QProcess::NotRunning)process->waitForFinished(int(qMax<qint64>(1,1500-ending.elapsed())));
 }
 void setGpuServices(const VanityGpuServices& services){gpuServices_=services;auto label=services.label;label.remove("NVIDIA GeForce ");gpu_->setText(label+" · GPU");gpu_->setToolTip(services.label);gpu_->setChecked(true);gpu_->setEnabled(!busy_);devicePicker_->refresh();}
 bool drainForClose(std::function<void()> done){
  if(!busy_)return false;
  if(startCheck_){startCheck_=0;busy(false);return false;} // Nothing started yet: nothing to drain.
  closing_=true;resume_=false;drained_=std::move(done);batch_.stop();cancelled_=true;state_->setText("Closing · stopping the selected vanity workers…");stopWorkers();if(workers_.isEmpty()&&!polling_&&!preparingToken_)finish();return true;
 }
protected:
 void resizeEvent(QResizeEvent* event)override{QWidget::resizeEvent(event);if(composer_){const bool compact=width()<800;composer_->setDirection(compact?QBoxLayout::TopToBottom:QBoxLayout::LeftToRight);composer_->setStretch(0,compact?0:3);composer_->setStretch(1,compact?0:2);keyActions_->setDirection(width()<1000?QBoxLayout::TopToBottom:QBoxLayout::LeftToRight);}QTimer::singleShot(0,this,[this]{arrangeResults();});}
 // The pattern field is drawn around two inputs: it shows the focus of either.
 bool eventFilter(QObject* watched,QEvent* event)override{
  if((watched==prefix_||watched==suffix_)&&(event->type()==QEvent::FocusIn||event->type()==QEvent::FocusOut)){
   patternField_->setProperty("focused",event->type()==QEvent::FocusIn);patternField_->style()->unpolish(patternField_);patternField_->style()->polish(patternField_);
  }
  return QWidget::eventFilter(watched,event);
 }
private:
 QVBoxLayout* card(const char* name,int stretch){auto* frame=new QFrame;frame->setObjectName(name);auto* inner=new QVBoxLayout(frame);inner->setContentsMargins(0,0,0,0);inner->setSpacing(10);composer_->addWidget(frame,stretch);return inner;}
 QString fixedPrefix()const{return testnet_?QString("tpgn"):QString("PGN");}
 QString patternPrefix()const{return fixedPrefix()+(patternModes_->checkedId()==1?QString{}:prefix_->text());}
 QString patternSuffix()const{return patternModes_->checkedId()==0?QString{}:suffix_->text();}
 void patternInputChanged(){
  ++patternRevision_;patternReady_=false;setProperty("pgn_vanity_pattern_ready",false);patternValidation_->stop();prefix_->setVisible(patternModes_->checkedId()!=1);suffix_->setVisible(patternModes_->checkedId()!=0);updatePreview();updateKeyActions();
  const QString alphabet=QString("123456789ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz");const auto editable=(patternModes_->checkedId()==1?QString{}:prefix_->text())+patternSuffix();
  for(const auto c:editable)if(!alphabet.contains(c)){patternFeedback_->setStyleSheet(WalletHintStyle()+"color:#ffad4a;");patternFeedback_->setText("Use Base58 letters and digits only: no 0, O, I, l, spaces or symbols.");setProperty("pgn_vanity_validation_pending",false);return;}
  patternFeedback_->setStyleSheet(WalletHintStyle()+"color:#9fc4c4;");patternFeedback_->setText("Checking pattern…");setProperty("pgn_vanity_validation_pending",true);patternValidation_->start();
 }
 void validatePattern(){
  // Runs after each pause in typing: reuse the generator verification of the
  // unchanged files instead of re-reading them for every keystroke.
  const auto revision=patternRevision_;
  verifyRuntime(VanityRuntimeCheck::ReuseVerified,[this,revision]{if(revision==patternRevision_)planPattern(revision);},[this,revision](const QString&){
   if(revision!=patternRevision_)return;setProperty("pgn_vanity_validation_pending",false);patternFeedback_->clear(); // the status line below says why, once
  });
 }
 void planPattern(quint64 revision){
  const auto prefix=patternPrefix(),suffix=patternSuffix();local({"--plan",prefix,network(),suffix},[this,revision,prefix,suffix](const QJsonObject& reply){if(revision!=patternRevision_)return;patternReady_=reply.value("status")=="pattern_ready"&&reply.value("prefix")==prefix&&reply.value("suffix")==suffix&&reply.value("pattern_modes").toArray().contains("both");setProperty("pgn_vanity_pattern_ready",patternReady_);setProperty("pgn_vanity_validation_pending",false);
   if(reply.value("address_length").toInt()>0){addressLength_=reply.value("address_length").toInt();updatePreview();}
   if(patternReady_)showPatternReady();else{patternFeedback_->setStyleSheet(WalletHintStyle()+"color:#ffad4a;");patternFeedback_->setText(reply.value("error").toString("This generator cannot search the requested pattern."));}updateKeyActions();});
 }
 int chosenStart()const{return int(patternPrefix().size()-fixedPrefix().size());}
 // The address as it will look: network prefix, the chosen characters, random ones as dots.
 void updatePreview(){
  const int start=chosenStart(),end=int(patternSuffix().size()),middle=std::max(0,(addressLength_?addressLength_:testnet_?37:35)-int(fixedPrefix().size())-start-end);
  preview_->setText(QString("<span>Your address&nbsp;&nbsp;</span><span style=\"color:#9fc4c4\">%1</span><span style=\"color:#69efc5\">%2</span><span style=\"color:#3f6268\">%3</span><span style=\"color:#69efc5\">%4</span>")
   .arg(fixedPrefix(),patternPrefix().mid(fixedPrefix().size()).toHtmlEscaped(),QString(middle,QChar(0x2022)),patternSuffix().toHtmlEscaped()));
 }
 // Odds of the pattern and the time to expect at the last measured speed, as vanity tools show them.
 void showPatternReady(){
  if(!patternReady_)return;patternFeedback_->setStyleSheet(WalletHintStyle()+"color:#8fdcc0;");
  const int start=chosenStart(),end=int(patternSuffix().size());
  if(!start&&!end){patternFeedback_->setText("Ready · no pattern: any address matches, found at once.");return;}
  const double odds=vanityDifficulty(start,end,testnet_);const bool several=countChoices_->checkedId()==0||count_->value()>1;
  const auto time=lastRate_<=0?QString(" · the time appears once a search has measured this PC's speed")
   :several?QString(" · about %1 per address at %2").arg(vanityDuration(odds/lastRate_),vanityRate(lastRate_))
   :QString(" · 50% chance within %1 at %2").arg(vanityDuration(vanityTriesFor(0.5,odds)/lastRate_),vanityRate(lastRate_));
  patternFeedback_->setText(QString("Ready · about 1 address in %1 matches").arg(vanityCount(odds))+time);
 }
 void showFound(){batchCount_->setText(QString::number(batch_.found())+(batch_.target()?QString(" / %1 found").arg(batch_.target()):QString(" found")));}
 // Progress as a probability (1-(1-1/d)^n), never a fake bar; the next target moves on once passed.
 void showProgress(quint64 tried,double rate,qint64 ms){
  const double chance=vanityChance(double(tried),searchDifficulty_);chance_->setValue(int(std::lround(chance*1000)));
  QString next;for(const double target:{0.5,0.9,0.99})if(chance<target){if(rate>0)next=QString(" · %1% within %2").arg(int(target*100)).arg(vanityDuration((vanityTriesFor(target,searchDifficulty_)-double(tried))/rate));break;}
  stats_->setText(QString("%1 · %2 tried · %3 elapsed").arg(vanityRate(rate),vanityCount(double(tried)),vanityDuration(ms/1000.))+next);stats_->show();
  state_->setText(batch_.target()?QString("Searching for address %1 of %2…").arg(batch_.found()+1).arg(batch_.target()):QString("Searching for address %1 · continues until you stop…").arg(batch_.found()+1));
 }
 void busy(bool b){busy_=b;updateKeyActions();count_->setEnabled(!b&&countChoices_->checkedId()!=0);for(auto* button:countChoices_->buttons())button->setEnabled(!b);generate_->setEnabled(!b&&!keyOperation_);prefix_->setEnabled(!b);suffix_->setEnabled(!b);for(auto* mode:patternModes_->buttons())mode->setEnabled(!b);gpu_->setEnabled(!b&&bool(gpuServices_.pause));for(const auto& d:devices_)d.box->setEnabled(!b);cancel_->setEnabled(b);chance_->setVisible(b);if(b)chance_->setValue(0);else{stats_->hide();showPatternReady();}setProperty("pgn_vanity_busy",b);setProperty("pgn_vanity_resume_pending",resume_);}
 // The generator and its GPU module (up to 192 MiB) are hashed on a worker
 // thread. Every action that runs the generator waits for the verdict before
 // it starts; a search and every private-key operation require a full re-read.
 // Requests made while a check runs share it when it is enough for them.
 void verifyRuntime(VanityRuntimeCheck check,std::function<void()> ready,std::function<void(QString)> failed={}){
  const bool full=check==VanityRuntimeCheck::Full;RuntimeWaiter waiter{std::move(ready),std::move(failed)};
  if(runtimeChecking_&&(runtimeCheckFull_||!full)){runtimeWaiters_.push_back(std::move(waiter));return;}
  if(runtimeChecking_){queuedRuntimeFull_=true;queuedRuntimeWaiters_.push_back(std::move(waiter));return;}
  runtimeWaiters_.push_back(std::move(waiter));startRuntimeCheck(full);
 }
 void startRuntimeCheck(bool full){
  runtimeChecking_=true;runtimeCheckFull_=full;setProperty("pgn_vanity_runtime_checking",true);
  auto* watcher=new QFutureWatcher<RuntimeVerdict>(this);
  connect(watcher,&QFutureWatcherBase::finished,this,[this,watcher,accepted=callbacksAlive_]{
   const auto verdict=watcher->result();watcher->deleteLater();if(!*accepted)return;
   runtimeChecking_=false;setProperty("pgn_vanity_runtime_checking",false);
   auto waiters=std::move(runtimeWaiters_);runtimeWaiters_.clear();
   const auto error=verdict.error.isEmpty()?adoptRuntime(verdict.profile):verdict.error;
   if(!error.isEmpty()){helper_.clear();remote_.clear();state_->setText(error);}
   if(!queuedRuntimeWaiters_.empty()){
    runtimeWaiters_=std::move(queuedRuntimeWaiters_);queuedRuntimeWaiters_.clear();
    const bool queuedFull=queuedRuntimeFull_;queuedRuntimeFull_=false;startRuntimeCheck(queuedFull);
   }
   for(auto& waiter:waiters){
    if(!*accepted)return;
    if(error.isEmpty()){if(waiter.ready)waiter.ready();}else if(waiter.failed)waiter.failed(error);
   }
  });
  watcher->setFuture(QtConcurrent::run([codeRoot=root_,dataRoot=pgn::app::mutableDataRoot(root_),application=QCoreApplication::applicationDirPath(),
     check=full?VanityRuntimeCheck::Full:VanityRuntimeCheck::ReuseVerified]{
   try{return RuntimeVerdict{loadVanityRuntime(codeRoot,dataRoot,application,check),{}};}
   catch(const std::exception& error){return RuntimeVerdict{{},QString::fromUtf8(error.what())};}
  }));
 }
 // Private keys pass through the generator: re-read it completely first.
 void verifyBeforeKeyOperation(std::function<void()> next){
  keyOperation_=true;updateKeyActions();const auto previous=state_->text();const QString checking("Checking the address generator…");state_->setText(checking);
  verifyRuntime(VanityRuntimeCheck::Full,[this,previous,checking,next=std::move(next)]{
   keyOperation_=false;if(state_->text()==checking)state_->setText(previous);updateKeyActions();next();
  },[this](const QString& error){endKeyOperation(error);});
 }
 QString adoptRuntime(const QJsonObject& profile){
  try {
   profile_=profile;
   helper_=profile_.value("executable").toString();remote_=profile_.value("remote_executable").toString();
   if(!remote_.isEmpty()){
    const auto endpoint=gpuServices_.remoteEndpoint.isEmpty()?profile_.value("remote_endpoint").toObject():gpuServices_.remoteEndpoint;
    sshEndpoint_.executable=gpuServices_.sshProgram.isEmpty()?ssh():gpuServices_.sshProgram;
    sshEndpoint_.keyFile=endpoint.value("key_file").toString();sshEndpoint_.host=endpoint.value("host").toString();sshEndpoint_.user=endpoint.value("user").toString();
    const int port=endpoint.value("port").toInt();if(port<1||port>65535)throw std::runtime_error("Remote generator port is invalid.");
    sshEndpoint_.port=quint16(port);sshEndpoint_.hostKeyAlias=endpoint.value("host_key_alias").toString();
    (void)pgn::mining::makeSshConnectionCommand(sshEndpoint_,remote_+" --cpu-inventory");
   }
   return {};
  }catch(const std::exception& error){return QString::fromUtf8(error.what());}
 }
 // A generator or ssh command runs on a worker thread and answers on this one.
 // Windows scans a newly installed generator when it first starts it (0.7 to 2 s
 // measured): that start must never wait on the page. Closing the page stops it.
 void execute(const QString& program,const QStringList& args,const QByteArray& input,Done done,int timeout=20000){
  auto* watcher=new QFutureWatcher<QJsonObject>(this);
  connect(watcher,&QFutureWatcherBase::finished,this,[watcher,done=std::move(done),accepted=callbacksAlive_]{const auto o=watcher->result();watcher->deleteLater();if(*accepted)done(o);});
  watcher->setFuture(QtConcurrent::run([program,args,input,timeout,stopped=commandsStopped_]{
   QProcess p;
#ifdef Q_OS_WIN
   p.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* a){a->flags|=CREATE_NO_WINDOW;});
#endif
   bool timedOut=false;QElapsedTimer clock;clock.start();p.start(program,args);
   if(p.waitForStarted(timeout)){
    if(!input.isEmpty())p.write(input+"\n");p.closeWriteChannel();
    while(!p.waitForFinished(100)&&p.state()!=QProcess::NotRunning)
     if(*stopped||clock.elapsed()>=timeout){timedOut=!*stopped;p.kill();p.waitForFinished(1500);break;}
   }else timedOut=p.state()!=QProcess::NotRunning;
   const auto bytes=p.readAllStandardOutput();auto o=bytes.size()<=32768?QJsonDocument::fromJson(bytes.trimmed()).object():QJsonObject{};
   if(o.isEmpty())o={{"status","error"},{"error",timedOut?"Device operation timed out.":"Device returned no valid bounded result."}};
   return o;
  }));
 }
 void local(const QStringList& a,Done done,const QByteArray& input={}){execute(helper_,a,input,std::move(done));}
 QStringList sshArgs(const QString& command)const{return pgn::mining::makeSshConnectionCommand(sshEndpoint_,command).arguments;}
 QString ssh()const{return qEnvironmentVariable("SystemRoot","C:/Windows")+"/System32/OpenSSH/ssh.exe";}
 void remote(const QString& cmd,Done done){execute(sshEndpoint_.executable,sshArgs(cmd),{},std::move(done));}
 void inventory(){
  state_->setText("Checking the address generator…");
  verifyRuntime(VanityRuntimeCheck::Full,[this]{
   local({"--cpu-inventory"},[this](const auto& o){addCpus("local",QSysInfo::machineHostName(),o);state_->setText("Choose the processors and the number of addresses to find.");recoverEarlierResults();});
   if(!remote_.isEmpty())remote(remote_+" --cpu-inventory",[this](const auto& o){addCpus("remote","Remote",o);});
  });
 }
 void addCpus(const QString& host,const QString& label,const QJsonObject& o){for(const auto& value:o.value("packages").toArray()){const auto v=value.toObject();const auto mask=v.value("mask").toString();if(!QRegularExpression("^[0-9a-f]{1,16}$").match(mask).hasMatch())continue;auto* box=devicePicker_->addDevice("cpu-"+host+"-"+v.value("id").toString(),QString("%1 · CPU %2 · %3 threads").arg(label).arg(v.value("id").toString().toInt()+1).arg(v.value("logical").toInt()),VanityDevicePicker::Kind::Cpu,!busy_,false);box->setObjectName("pgn-vanity-cpu-"+host+"-"+v.value("id").toString());box->setEnabled(!busy_);if(std::none_of(devices_.begin(),devices_.end(),[box](const auto& existing){return existing.box==box;}))devices_.append({box,host,mask});}devicePicker_->refresh();setProperty("pgn_vanity_cpu_packages",devices_.size());}

 void arrangeResults(){if(!results_)return;const int available=std::max(0,results_->viewport()->width()-32);results_->setColumnWidth(0,32);results_->setColumnWidth(2,available*13/100);results_->setColumnWidth(3,available*10/100);results_->setColumnWidth(4,available*16/100);results_->setColumnWidth(5,available*18/100);empty_->setGeometry(results_->viewport()->rect().adjusted(24,0,-24,0));}
 using KeyDone=std::function<void(QJsonArray,QString)>;
 void updateKeyActions(){
  if(!export_||!results_)return;setProperty("pgn_vanity_key_operation",keyOperation_);const bool ready=runtime_&&runtime_->walletReady();devicePicker_->setEnabled(!busy_&&!keyOperation_);
  const auto binding=ready?runtime_->walletBinding():QString{};
  if(binding!=importedBinding_){importedBinding_=binding;imported_.clear();}
  export_->setText(QString("Export selected (%1)…").arg(checked_.size()));export_->setEnabled(!keyOperation_&&!checked_.isEmpty());import_->setEnabled(!keyOperation_&&!checked_.isEmpty()&&ready);
  importFile_->setEnabled(!keyOperation_&&ready);importKey_->setEnabled(!keyOperation_&&ready);generate_->setEnabled(!busy_&&!keyOperation_&&patternReady_&&devicePicker_->selectedCount()>0);
 }
 QJsonArray selectedRecords(){
  QJsonArray selected;if(!store_)return selected;const auto count=store_->count();if(count<0||count>10000){state_->setText("Address index count is unavailable or exceeds its safety bound.");return selected;}
  for(int offset=0;offset<count;offset+=1000){const auto rows=store_->page(offset);if(!store_->pageError().isEmpty()){state_->setText(store_->pageError());return {};}for(const auto& value:rows)if(checked_.contains(value.toObject().value("session_id").toString()))selected.append(value);}
  return selected;
 }
 void collectKeys(QJsonArray records,int index,QJsonArray packets,KeyDone done){
  if(index>=records.size()){done(std::move(packets),{});return;}
  const auto record=records[index].toObject();const auto id=record.value("session_id").toString();
  if(QUuid(id).isNull()||QUuid(id).toString(QUuid::WithoutBraces)!=id){done({},"Stored key session identity is invalid.");return;}
  state_->setText(QString("Reading selected protected keys · %1 / %2").arg(index+1).arg(records.size()));
  local({"--export-key",vaultRoot()+"/jobs/"+id},[this,records,index,record,packets=std::move(packets),done=std::move(done)](const QJsonObject& response)mutable{
   if(response.value("schema")!="PGN_PRIVATE_KEY_V1"||response.value("address")!=record.value("address")||response.value("network").toString()!=record.value("network").toString("main")){done({},response.value("error").toString("Protected key does not match its saved address."));return;}
   auto packet=response;packet.insert("session_id",record.value("session_id"));packet.insert("created",record.value("created"));packet.insert("prefix",record.value("prefix"));packet.insert("suffix",record.value("suffix").toString());packets.append(packet);collectKeys(records,index+1,std::move(packets),std::move(done));
  });
 }
 void endKeyOperation(const QString& message){keyOperation_=false;state_->setText(message);updateKeyActions();}
 void exportSelected(){if(!keyOperation_)verifyBeforeKeyOperation([this]{exportVerified();});}
 void exportVerified(){
  if(keyOperation_)return;const auto records=selectedRecords();if(records.isEmpty())return;
  const auto path=QFileDialog::getSaveFileName(this,"Export private keys",QDir::homePath()+"/PGN-private-keys.pgnkeys.json","PGN private key file (*.pgnkeys.json)");if(path.isEmpty())return;
  keyOperation_=true;updateKeyActions();collectKeys(records,0,{},[this,path](QJsonArray packets,QString error){
   if(!error.isEmpty()){endKeyOperation(error);return;}
   QJsonObject file{{"schema","PGN_PRIVATE_KEYS_FILE_V1"},{"network","PGN"},{"genesis",runtime_&&runtime_->walletReady()&&!packets.isEmpty()&&packets.first().toObject().value("network")==network()?runtime_->networkGenesis():QString{}},{"created",QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},{"keys",packets}};
   const auto bytes=QJsonDocument(file).toJson(QJsonDocument::Indented);if(bytes.size()>8*1024*1024){endKeyOperation("Private key export exceeds8MiB; export a smaller selection.");return;}
   QSaveFile output(path);if(!output.open(QIODevice::WriteOnly)||!output.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner)||output.write(bytes)!=bytes.size()||!output.commit()){endKeyOperation("Private key file could not be saved. Protected originals are retained.");return;}
   endKeyOperation(QString("%1 private keys exported. This file can spend their funds; keep it protected.").arg(packets.size()));
  });
 }
 void importSelected(){if(!keyOperation_&&runtime_&&runtime_->walletReady())verifyBeforeKeyOperation([this]{importSelectedVerified();});}
 void importSelectedVerified(){
  if(keyOperation_||!runtime_||!runtime_->walletReady())return;const auto records=selectedRecords();if(records.isEmpty())return;
  for(const auto& record:records)if(record.toObject().value("network").toString("main")!=network()){state_->setText("Select addresses from the same network as the open wallet.");return;}
  const auto binding=runtime_->walletBinding();keyOperation_=true;updateKeyActions();collectKeys(records,0,{},[this,binding](QJsonArray packets,QString error){if(!error.isEmpty()){endKeyOperation(error);return;}importPackets(std::move(packets),0,0,binding,false);});
 }
 void importPackets(QJsonArray packets,int offset,int succeeded,const QString& binding,bool history,QSet<QString> succeededAddresses={}){
  if(!runtime_||!runtime_->walletReady()||runtime_->walletBinding()!=binding){endKeyOperation("Wallet changed. Review the selected wallet before retrying the import.");return;}
  if(offset>=packets.size()){loadResults();endKeyOperation((succeeded==1?QString("1 address imported into the wallet. Make a new wallet backup."):QString("%1 addresses imported into the wallet. Make a new wallet backup.").arg(succeeded)));return;}
  const int count=std::min(1000,int(packets.size())-offset);QJsonArray descriptors;for(int i=0;i<count;++i){const auto packet=packets[offset+i].toObject();if(packet.value("network").toString()!=network()){endKeyOperation("Private keys are presented for another PGN network; no further imports sent.");return;}descriptors.append(packet.value("descriptor"));}
  state_->setText(QString("Importing into the wallet · %1 / %2").arg(offset).arg(packets.size()));
  const QPointer<VanityView> alive(this);const auto accepted=callbacksAlive_;runtime_->importPrivateDescriptors(descriptors,history,[this,alive,accepted,packets,offset,count,succeeded,binding,history,succeededAddresses=std::move(succeededAddresses)](QJsonValue value,QString error)mutable{
   if(!*accepted||!alive)return;
   if(!error.isEmpty()){loadResults();endKeyOperation(error);return;}
   const auto results=value.toArray();QString firstFailure;
   for(int i=0;i<count;++i){const auto result=results[i].toObject();if(result.value("success").toBool()){const auto address=packets[offset+i].toObject().value("address").toString();if(rememberVanityImportedAddress(succeededAddresses,address))++succeeded;const auto id=packets[offset+i].toObject().value("session_id").toString();if(!id.isEmpty())imported_.insert(id);}else if(firstFailure.isEmpty())firstFailure=result.value("error").toObject().value("message").toString("Core refused an imported address.");}
   if(!firstFailure.isEmpty()){loadResults();endKeyOperation(QString("%1 imported; remaining keys retained. %2").arg(succeeded).arg(firstFailure));return;}
   importPackets(packets,offset+count,succeeded,binding,history,std::move(succeededAddresses));
  });
 }
 void inspectImportedKeys(QJsonArray keys,int index,QJsonArray packets,const QString& binding){
  if(index>=keys.size()){importPackets(std::move(packets),0,0,binding,true);return;}
  const auto key=keys[index].toObject().value("private_key").toString();const auto expectedAddress=keys[index].toObject().value("address").toString();const auto sourceNetwork=keys[index].toObject().value("network").toString(expectedAddress.startsWith("PGN")?QString("main"):network());
  if(key.size()!=67){endKeyOperation("A private key in this file has an invalid format.");return;}
  state_->setText(QString("Checking private keys · %1 / %2").arg(index+1).arg(keys.size()));
  local({"--inspect-private-key"},[this,keys,index,packets=std::move(packets),binding](const QJsonObject& response)mutable{
   if(response.value("schema")!="PGN_PRIVATE_KEY_V1"){endKeyOperation(response.value("error").toString("Private key verification failed."));return;}
   const auto expected=keys[index].toObject().value("address").toString();if(!expected.isEmpty()&&expected!=response.value("address").toString()){endKeyOperation("An address in this file does not match its key in the selected PGN network.");return;}
   auto packet=response;if(store_){const auto id=store_->sessionFor(response.value("address").toString(),response.value("network").toString());if(!id.isEmpty())packet.insert("session_id",id);}packets.append(packet);inspectImportedKeys(keys,index+1,std::move(packets),binding);
  },QJsonDocument(QJsonObject{{"private_key",key},{"network",sourceNetwork}}).toJson(QJsonDocument::Compact));
 }
 void importFile(){if(!keyOperation_&&runtime_&&runtime_->walletReady())verifyBeforeKeyOperation([this]{importFileVerified();});}
 void importFileVerified(){
  if(keyOperation_||!runtime_||!runtime_->walletReady())return;
  const auto path=QFileDialog::getOpenFileName(this,"Import PGN private keys",QDir::homePath(),"PGN private key file (*.pgnkeys.json *.json)");if(path.isEmpty())return;
  QFile file(path);if(!file.open(QIODevice::ReadOnly)||file.size()>8*1024*1024){state_->setText("Private key file is unavailable or larger than8MiB.");return;}
  const auto data=QJsonDocument::fromJson(file.readAll()).object();const auto keys=data.value("keys").toArray();const auto genesis=data.value("genesis").toString();
  if(data.value("schema")!="PGN_PRIVATE_KEYS_FILE_V1"||data.value("network")!="PGN"||keys.isEmpty()||keys.size()>10000){state_->setText("Unsupported or empty PGN private key file.");return;}
  if(!genesis.isEmpty()&&genesis!=runtime_->networkGenesis()){state_->setText("This file belongs to another PGN network; no key was imported.");return;}
  const auto binding=runtime_->walletBinding();keyOperation_=true;updateKeyActions();inspectImportedKeys(keys,0,{},binding);
 }
 void importPrivateKey(){if(!keyOperation_&&runtime_&&runtime_->walletReady())verifyBeforeKeyOperation([this]{importPrivateKeyVerified();});}
 void importPrivateKeyVerified(){
  if(keyOperation_||!runtime_||!runtime_->walletReady())return;bool okay=false;
  auto secret=QInputDialog::getText(this,"Import PGN private key","Native PGN private key",QLineEdit::Password,{},&okay);if(!okay||secret.isEmpty())return;
  const auto binding=runtime_->walletBinding();keyOperation_=true;updateKeyActions();inspectImportedKeys({QJsonObject{{"private_key",secret}}},0,{},binding);secret.fill(QChar(0));
 }
 void recoverEarlierResults(){
  const QDir earlier(pgn::app::mutableDataRoot(root_)+"/runtime/vanity/jobs");if(!earlier.exists())return;
  QStringList sessions;QDirIterator entries(earlier.absolutePath(),QDir::Dirs|QDir::NoDotAndDotDot);int examined=0;while(entries.hasNext()&&examined++<10000&&sessions.size()<1000){entries.next();const auto name=entries.fileName();if(!QUuid(name).isNull()&&QFileInfo::exists(entries.filePath()+"/key.dpapi"))sessions.append(name);}sessions.sort();
  if(sessions.isEmpty()||!ensureStore())return;
  keyOperation_=true;updateKeyActions();recoverEarlierSession(sessions,0);
 }
 void recoverEarlierSession(QStringList sessions,int index){
  if(index>=sessions.size()){loadResults();endKeyOperation("Earlier protected addresses are available.");return;}
  const auto source=pgn::app::mutableDataRoot(root_)+"/runtime/vanity/jobs/"+sessions[index];
  local({"--inspect-session",source},[this,sessions,index,source](const QJsonObject& response){
   if(response.value("schema")!="PGN_PROTECTED_SESSION_V1"){setProperty("pgn_vanity_recovery_error",response.value("error"));endKeyOperation("Earlier protected session could not be checked. Original files retained.");return;}
   const auto destination=vaultRoot()+"/jobs/"+sessions[index];if(!QDir().mkpath(destination)){endKeyOperation("Recovery directory unavailable. Original keys retained.");return;}
   qint64 bytes=0;
   for(const auto* name:{"seed.dpapi","key.dpapi","public.json","address.json"}){
    QFile input(source+"/"+name);if(!input.open(QIODevice::ReadOnly)||input.size()>16384){endKeyOperation("Protected recovery input unavailable or oversized.");return;}const auto content=input.readAll();bytes+=content.size();
    QFile existing(destination+"/"+name);if(existing.exists()){if(!existing.open(QIODevice::ReadOnly)||existing.size()>16384||existing.readAll()!=content){endKeyOperation("Recovery would overwrite a different session; both originals retained.");return;}continue;}
    QSaveFile output(destination+"/"+name);if(!output.open(QIODevice::WriteOnly)||!output.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner)||output.write(content)!=content.size()||!output.commit()){endKeyOperation("Protected recovery copy failed; originals retained.");return;}
   }
   const auto error=store_->append(response,bytes);if(!error.isEmpty()){endKeyOperation(error);return;}
   recoverEarlierSession(sessions,index+1);
  });
 }
 QString network()const{return testnet_?QString("test"):QString("main");}
 QString vaultRoot()const{return vaultDirectory_.isEmpty()?pgn::app::horizonStateRoot()+"/vanity":vaultDirectory_;}
 bool ensureStore(){if(!store_)store_=std::make_unique<pgn::wallet::VanityResultStore>(vaultRoot()+"/index");if(!store_->error().isEmpty()){state_->setText(store_->error());return false;}return true;}
 void loadResults(){
  updateKeyActions();if(!store_)return;const auto rows=store_->page(pageOffset_);if(!store_->pageError().isEmpty()){state_->setText(store_->pageError());return;}
  const QSignalBlocker block(results_);results_->setRowCount(rows.size());
  QFont mono=results_->font();mono.setFamilies({"Cascadia Mono","Consolas","DejaVu Sans Mono"});mono.setStyleHint(QFont::Monospace);
  for(int row=0;row<rows.size();++row){
   const auto record=rows[row].toObject();const auto id=record.value("session_id").toString();const bool test=record.value("network").toString("main")=="test";
   auto* check=new QTableWidgetItem;check->setFlags(Qt::ItemIsEnabled|Qt::ItemIsSelectable|Qt::ItemIsUserCheckable);check->setData(Qt::UserRole,id);check->setData(Qt::UserRole+1,record);check->setCheckState(checked_.contains(id)?Qt::Checked:Qt::Unchecked);results_->setItem(row,0,check);
   const QString fixed=test?"tpgn":"PGN",prefix=record.value("prefix").toString(),start=prefix.startsWith(fixed)?prefix.mid(fixed.size()):prefix,end=record.value("suffix").toString();
   const QStringList values{record.value("address").toString(),start.isEmpty()&&end.isEmpty()?QString("Random"):start+"…"+end,test?QString("Testnet"):QString("Mainnet"),
    QDateTime::fromString(record.value("created").toString(),Qt::ISODateWithMs).toLocalTime().toString("yyyy-MM-dd HH:mm"),imported_.contains(id)?QString("In the wallet"):QString("Protected on this PC")};
   for(int column=0;column<values.size();++column){auto* cell=new QTableWidgetItem(values[column]);cell->setTextAlignment(Qt::AlignLeft|Qt::AlignVCenter);cell->setToolTip(values[column]);results_->setItem(row,column+1,cell);}
   auto* address=results_->item(row,1);address->setFont(mono);address->setToolTip(values[0]+(test?"\nPGN testnet":"\nPGN mainnet"));
   address->setData(VanityAddressDelegate::FixedLength,int(fixed.size()));address->setData(VanityAddressDelegate::StartLength,int(start.size()));address->setData(VanityAddressDelegate::EndLength,int(end.size()));
  }
  const auto saved=store_->count();saved_->setText(saved==1?QString("1 saved on this PC"):QString("%1 saved on this PC").arg(saved));empty_->setVisible(rows.isEmpty());
  newer_->setVisible(pageOffset_>0||saved>1000);older_->setVisible(newer_->isVisible());newer_->setEnabled(pageOffset_>0);older_->setEnabled(saved>pageOffset_+rows.size());
  setProperty("pgn_vanity_saved_results",saved);arrangeResults();updateKeyActions();
 }

 void begin(){
  if(busy_||keyOperation_||!patternReady_)return;bool selected=gpu_->isChecked();for(const auto& device:devices_)selected|=device.box->isChecked();if(!selected){state_->setText("Select at least one CPU or GPU.");return;}
  if(!ensureStore())return;
  // The search runs the generator: re-read it completely before the first
  // worker starts. The page stays responsive and "Stop search" stays usable.
  const int target=countChoices_->checkedId()==0?0:count_->value();
  batchCount_->setText(target?QString("0 / %1 found").arg(target):QString("0 found"));
  searchDifficulty_=vanityDifficulty(chosenStart(),int(patternSuffix().size()),testnet_);const auto token=++startCheckSerial_;startCheck_=token;cancelled_=false;resume_=false;busy(true);
  state_->setText("Checking the address generator before the search…");
  verifyRuntime(VanityRuntimeCheck::Full,[this,token,target]{
   if(startCheck_!=token)return;startCheck_=0;
   if(!patternReady_||!batch_.start(target)){state_->setText("The search could not start. Check the pattern and try again.");busy(false);return;}
   showFound();
   devicePrepared_=false;prepareItem();
  },[this,token](const QString&){if(startCheck_!=token)return;startCheck_=0;busy(false);});
 }
 void prepareItem(){
  item_=batch_.beginItem();if(!item_){restoreMining();return;}const auto token=item_;preparingToken_=token;
  finalizing_=false;workers_.clear();winner_={};directory_.clear();address_->clear();chance_->setValue(0);stats_->hide();state_->setText("Preparing a protected local key session…");
  local({"--prepare",vaultRoot()+"/jobs",patternPrefix(),network(),patternSuffix()},[this,token](const auto& response){
   if(preparingToken_==token)preparingToken_=0;if(token!=item_)return;
   if(response.value("status")!="prepared"){batch_.fail(token);state_->setText(response.value("error").toString());restoreMining();return;}
   directory_=response.value("directory").toString();job_=response.value("job").toObject();if(cancelled_){finish();return;}
   if(!response.value("local_match").toObject().isEmpty()){winner_=response.value("local_match").toObject();finish();return;}
   if(gpu_->isChecked()&&profile_.value(gpuServices_.host=="local"?"local_gpu_module":"remote_gpu_module").toString().isEmpty()){batch_.fail(token);state_->setText("This GPU has no qualified vanity runtime configured.");restoreMining();return;}
   if(gpu_->isChecked()&&!devicePrepared_)checkMining();else launchWorkers();
  });
 }
 bool saveResult(const QJsonObject& response){
  const auto id=QFileInfo(directory_).fileName();if(response.value("network").toString()!=network()||response.value("session_id").toString()!=id||!QFileInfo(directory_+"/key.dpapi").isFile()||QFileInfo(directory_+"/key.dpapi").size()>8192){state_->setText("Protected key receipt is missing or inconsistent; generation paused.");return false;}QJsonObject record{{"network",network()},{"session_id",id},{"address",response.value("address")},{"prefix",job_.value("prefix")},{"suffix",job_.value("suffix").toString()},{"created",QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)}};
  qint64 bytes=0;for(const auto* file:{"seed.dpapi","key.dpapi","public.json","address.json","cpu.cancel"})bytes+=QFileInfo(directory_+"/"+file).size();
  const auto error=store_->append(record,bytes);if(!error.isEmpty()){state_->setText(error);return false;}checked_.insert(id);pageOffset_=0;loadResults();return true;
 }
 void endBatch(){batch_.finish();showFound();busy(false);if(closing_&&drained_){auto done=std::move(drained_);QTimer::singleShot(0,this,std::move(done));}}
 void checkMining(){
  if(!gpuServices_.state||!gpuServices_.pause||!gpuServices_.release){batch_.fail(item_);state_->setText("GPU ownership controller is unavailable. No GPU worker started.");endBatch();return;}
  const auto state=gpuServices_.state();if(state!="on"&&state!="off"){batch_.fail(item_);state_->setText("GPU control is settling. Retry after its current transition.");endBatch();return;}
  const bool wasRunning=state=="on";
  if(wasRunning&&QMessageBox::question(this,"GPU is mining","Pause this GPU's mining while generating the selected addresses, then resume its saved ticket?",QMessageBox::Yes|QMessageBox::No,QMessageBox::Yes)!=QMessageBox::Yes){batch_.fail(item_);state_->setText("Generation cancelled; mining continues.");endBatch();return;}
  gpuLease_=QUuid::createUuid().toString(QUuid::WithoutBraces);resume_=wasRunning;polling_=true;persist("pause_requested");const QPointer<VanityView> alive(this);
  gpuServices_.pause(gpuLease_,[this,alive,lease=gpuLease_,token=item_,accepted=callbacksAlive_](QString error){
   if(!*accepted||!alive||gpuLease_!=lease||item_!=token||!polling_)return;polling_=false;
   if(!error.isEmpty()){resume_=false;gpuLease_.clear();batch_.fail(item_);state_->setText(error);endBatch();return;}
   devicePrepared_=true;persist("paused_checkpoint_retained");if(cancelled_)finish();else launchWorkers();
  });
 }
 void persist(const QString& state){QSaveFile f(vaultRoot()+"/broker.json");QDir().mkpath(vaultRoot());if(f.open(QIODevice::WriteOnly)){QJsonArray ids;for(const auto& w:workers_)if(w->host=="remote")ids.append(w->id);f.write(QJsonDocument(QJsonObject{{"schema","pgn-vanity-broker-2"},{"state",state},{"resume_mining",resume_},{"lease_token",gpuLease_},{"directory",directory_},{"ui_pid",QString::number(QCoreApplication::applicationPid())},{"remote_workers",ids}}).toJson(QJsonDocument::Compact));f.commit();}}
 void launchWorkers(){devicePrepared_=true;if(cancelled_){finish();return;}QStringList localMasks,remoteMasks;for(const auto& d:devices_)if(d.box->isChecked())(d.host=="local"?localMasks:remoteMasks).append(d.mask);
  if(!localMasks.isEmpty())launch("local",localMasks.join(','),0,false);
  if(!remoteMasks.isEmpty())launch("remote",remoteMasks.join(','),quint64(1)<<56,false);
  if(gpu_->isChecked())launch(gpuServices_.host.isEmpty()?QString("remote"):gpuServices_.host,{},quint64(2)<<56,true);
  persist("searching");state_->setText("Initializing the selected devices · keys stay local.");if(workers_.isEmpty())finish();
 }
 void launch(const QString& host,const QString& masks,quint64 base,bool gpu){
  auto w=std::make_shared<Worker>();w->host=host;w->id=QUuid::createUuid().toString(QUuid::WithoutBraces);auto job=job_;job["id"]=w->id;job["step_base"]=QString::number(base);job["remote_worker"]=host=="remote";job["cancel_path"]=directory_+"/cpu.cancel";quint64 selectedMask{};for(const auto& mask:masks.split(','))selectedMask|=mask.toULongLong(nullptr,16);job["cpu_thread_limit"]=std::max(1,std::min(2,int(std::popcount(selectedMask))));if(gpu)job["gpu_lease_file"]=profile_.value(host=="local"?"local_gpu_lease_file":"remote_gpu_lease_file").toString();auto* p=new QProcess(this);
#ifdef Q_OS_WIN
  p->setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* args){args->flags|=CREATE_NO_WINDOW;});
#endif
  w->process=p;workers_.append(w);
  const auto args=gpu?QStringList{"--worker",profile_.value(host=="local"?"local_gpu_module":"remote_gpu_module").toString(),gpuServices_.device,"0"}:QStringList{"--cpu-worker",masks,"0"};
  p->setProgram(host=="local"?helper_:sshEndpoint_.executable);p->setArguments(host=="local"?args:sshArgs(remote_+" "+args.join(' ')));
  connect(p,&QProcess::started,p,[p,job]{p->write(QJsonDocument(job).toJson(QJsonDocument::Compact)+"\n");p->closeWriteChannel();});
  connect(p,&QProcess::readyReadStandardOutput,this,[this,w,token=item_]{if(token!=item_||w->finished)return;w->pending+=w->process->readAllStandardOutput();if(w->pending.size()>32768){cancelled_=true;state_->setText("Worker exceeded its response bound; cancelling safely.");stopWorkers();return;}while(w->pending.contains('\n')){const auto n=w->pending.indexOf('\n');const auto o=QJsonDocument::fromJson(w->pending.left(n)).object();w->pending.remove(0,n+1);if(o.value("status")=="initializing"&&winner_.isEmpty()&&!cancelled_){state_->setText("Initializing selected processor…");}else if(o.value("status")=="match"&&winner_.isEmpty()&&!cancelled_){winner_=o;state_->setText("Match found · stopping the remaining workers before exact verification…");stopWorkers();}else if(o.value("status")=="searching"&&winner_.isEmpty()&&!cancelled_){const auto n=o.value("hashed").toString().toULongLong();const auto ms=qint64(o.value("elapsed_ms").toDouble());w->hashed=n;w->elapsed=ms;quint64 total{};double rate{};for(const auto& x:workers_){total+=x->hashed;if(!x->finished&&x->elapsed>0)rate+=double(x->hashed)*1000./double(x->elapsed);}if(rate>0)lastRate_=rate;showProgress(total,rate,ms);setProperty("pgn_vanity_rate_keys_s",rate);setProperty("pgn_vanity_candidates",QString::number(total));}else if(o.value("status")=="error")state_->setText(o.value("error").toString());}});
  auto completed=[this,w]{if(w->finished)return;w->finished=true;w->process->deleteLater();for(const auto& other:workers_)if(!other->finished)return;finish();};
  connect(p,qOverload<int,QProcess::ExitStatus>(&QProcess::finished),this,[completed](int,QProcess::ExitStatus){completed();});connect(p,&QProcess::errorOccurred,this,[p,completed](auto){if(p->state()==QProcess::NotRunning)completed();});p->start();
 }
 void stopWorkers(){if(directory_.isEmpty())return;QFile f(directory_+"/cpu.cancel");if(f.open(QIODevice::WriteOnly))f.write("stop\n");for(const auto& w:workers_)if(w->host=="remote"&&!w->finished&&!cancelling_.contains(w->id)){cancelling_.insert(w->id);remote(remote_+" --cancel-worker "+w->id,[this,id=w->id](const auto&){cancelling_.remove(id);});}}
 void finish(){if(finalizing_)return;for(const auto& w:workers_)if(!w->finished)return;finalizing_=true;checkRemoteFinished(0);}
 void checkRemoteFinished(int index){if(index>=workers_.size()){completeResult();return;}const auto w=workers_[index];if(w->host!="remote"){checkRemoteFinished(index+1);return;}remote(remote_+" --cancel-worker "+w->id,[this,w,index](const auto&){remote(remote_+" --worker-state "+w->id,[this,index](const auto& o){if(o.value("status")=="finished"||o.value("status")=="absent"){checkRemoteFinished(index+1);return;}state_->setText("Waiting for selected worker shutdown before mining resumes…");QTimer::singleShot(1200,this,[this,index]{checkRemoteFinished(index);});});});}
 void completeResult(){
  const auto token=item_;
  if(!winner_.isEmpty()&&!cancelled_){local({"--complete",directory_},[this,token](const auto& response){
   if(token!=item_)return;
   if(response.value("status")=="generated"){
    address_->setText(response.value("address").toString());setProperty("pgn_vanity_generated",true);
    const auto completion=batch_.accept(token);if(completion==VanityBatch::Completion::Ignored)return;
    const bool saved=saveResult(response);showFound();
    if(!saved)batch_.stop();else state_->setText("Address verified and protected locally.");
    if(saved&&completion==VanityBatch::Completion::Next){QTimer::singleShot(0,this,[this,accepted=callbacksAlive_]{if(*accepted)prepareItem();});return;}
   }else{batch_.fail(token);state_->setText(response.value("error").toString());}
   restoreMining();
  },QJsonDocument(winner_).toJson(QJsonDocument::Compact));}
  else{batch_.fail(token);state_->setText(cancelled_?"Search cancelled. Completed addresses are retained.":"Workers stopped before a verified match. Protected sessions retained.");restoreMining();}
 }
 void restoreMining(){
  if(gpuLease_.isEmpty()){persist("finished");endBatch();return;}
  persist("resume_pending");state_->setText(state_->text()+" Releasing the GPU…");const auto lease=gpuLease_;const QPointer<VanityView> alive(this);
  if(!gpuServices_.release){state_->setText("Vanity workers stopped. GPU ownership controller unavailable; mining remains paused.");gpuLease_.clear();endBatch();return;}
  gpuServices_.release(lease,resume_&&!closing_,[this,alive,lease,accepted=callbacksAlive_](QString error){
   if(!*accepted||!alive||gpuLease_!=lease)return;gpuLease_.clear();resume_=false;persist(error.isEmpty()?"finished_gpu_released":"released_resume_attention");
   state_->setText(state_->text()+(error.isEmpty()?QString(" GPU released."):QString(" ")+error));endBatch();
  });
 }

};
}
QWidget* createVanityView(const QString& root,pgn::wallet::CoreRuntime* runtime,const QString& vaultDirectory,bool testnet){return new VanityView(root,runtime,vaultDirectory,testnet);}
void bindVanityGpu(QWidget* wallet,const VanityGpuServices& services){if(wallet)if(auto* view=dynamic_cast<VanityView*>(wallet->findChild<QWidget*>("pgn-vanity-generator")))view->setGpuServices(services);}
bool drainVanityForClose(QWidget* wallet,std::function<void()> done){if(wallet)if(auto* view=dynamic_cast<VanityView*>(wallet->findChild<QWidget*>("pgn-vanity-generator")))return view->drainForClose(std::move(done));return false;}

}
