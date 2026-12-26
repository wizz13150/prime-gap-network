#include "ui/wallet_management_panel.h"
#include "ui/date_text.h"
#include "ui/wallet_style.h"
#include "ui/loading_outline.h"
#include "ui/motion.h"
#include "ui/panel_style.h"
#include "ui/refresh_button.h"
#include "ui/render/series_columns.h"
#include "wallet/currency_units.h"
#include "wallet/exact_rpc_money.h"
#include <QAbstractTextDocumentLayout>
#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QCheckBox>
#include <QDir>
#include <QFileDialog>
#include <QFontDatabase>
#include <QFormLayout>
#include <QGridLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QSignalBlocker>
#include <QPushButton>
#include <QRegularExpression>
#include <QSet>
#include <QShortcut>
#include <QResizeEvent>
#include <QSpinBox>
#include <QStyledItemDelegate>
#include <QStyleOptionViewItem>
#include <QTableWidget>
#include <QTextEdit>
#include <QTimer>
#include <QtMath>
#include <QToolButton>
#include <QVBoxLayout>
#include <algorithm>
#include <limits>
namespace pgn::ui {
namespace {
const QString Missing = QStringLiteral("—");
constexpr int RowHeight = 32;
constexpr int SideBySideWidth = 1180; // room for the seven columns and the detail actions
constexpr int ActivityCount = 3;

QString shown(const QString& text) { return text.isEmpty() ? Missing : text; }

QString walletName(const QJsonObject& row)
{
 const auto name=row.value("name").toString();
 return name.isEmpty()?QStringLiteral("(default wallet)"):name;
}

QString walletKind(const QJsonObject& row)
{
 if(row.value("mining").toBool())return QStringLiteral("Mining");
 const auto readOnly=row.value("readOnly");
 if(!readOnly.isBool())return Missing;
 return readOnly.toBool()?QStringLiteral("Read only"):QStringLiteral("Core");
}

std::optional<qint64> atomicAmount(const QJsonObject& row,const QString& field)
{
 bool okay=false;
 const auto amount=row.value(field).toString().toLongLong(&okay);
 return okay?std::optional<qint64>(amount):std::nullopt;
}

QString walletAmount(std::optional<qint64> amount,bool testnet)
{
 if(!amount)return Missing;
 const auto formatted=wallet::formatAtomicPgn(*amount,true);
 return formatted==Missing?Missing:formatted+QLatin1Char(' ')+QString::fromLatin1(wallet::currencyTicker(testnet));
}

QString columnAmount(qint64 amount)
{
 auto text=wallet::formatAtomicPgn(amount);
 const auto decimal=text.indexOf(QLatin1Char('.'));
 const int first=text.startsWith(QLatin1Char('-'))?1:0;
 // Group the whole part without replacing the decimal separator or changing precision.
 for(auto column=decimal-3;column>first;column-=3)text.insert(column,QChar(0x202f));
 return text;
}

qint64 dateSeconds(const QJsonValue& value)
{
 if(!value.isString())return value.toInteger();
 const auto text=value.toString();
 auto date=QDateTime::fromString(text,Qt::ISODate);
 if(!date.isValid())date=QDateTime::fromString(text,"yyyy-MM-dd HH:mm");
 return date.isValid()?date.toSecsSinceEpoch():0;
}

QString activityDate(const QJsonValue& value)
{
 const auto seconds=dateSeconds(value);
 return seconds>0?localDateText(seconds):Missing;
}

bool backupNeedsAttention(const QJsonObject& row)
{
 const auto backup=dateSeconds(row.value("lastBackup"));
 return backup<=0||backup<dateSeconds(row.value("lastOperation"));
}

QString backupDate(const QJsonValue& value)
{
 const auto seconds=dateSeconds(value);
 return seconds>0?localDateText(seconds):QStringLiteral("Never");
}

QFont amountFont(int pixelSize)
{
 auto font=QFontDatabase::systemFont(QFontDatabase::FixedFont);
 if(QFontDatabase::families().contains(QStringLiteral("Consolas")))font.setFamily(QStringLiteral("Consolas"));
 font.setPixelSize(pixelSize);
 return font;
}

struct BalanceSum {
 qint64 atoms{};
 bool observed{},incomplete{},overflow{};

 void add(std::optional<qint64> amount){
  if(!amount||*amount<0){incomplete=true;return;}
  observed=true;
  if(atoms>std::numeric_limits<qint64>::max()-*amount){overflow=true;return;}
  atoms+=*amount;
 }
 QString display(bool testnet)const{
  return walletAmount(observed&&!overflow?std::optional<qint64>(atoms):std::nullopt,testnet);
 }
};

QString operationDirection(const QJsonObject& entry,qint64 amount)
{
 const auto category=entry.value("category").toString();
 if(entry.value("confirmations").toInt()<0||category=="orphan")return QStringLiteral("Conflicted");
 if(category=="immature")return QStringLiteral("Mining reward · immature");
 if(category=="generate")return QStringLiteral("Mining reward");
 if(amount<0||category=="send")return QStringLiteral("Sent");
 if(category=="receive"||amount>0)return QStringLiteral("Received");
 return QStringLiteral("Transfer");
}

QString walletKey(const QJsonObject& row)
{
 if(row.isEmpty())return {};
 return row.value("mining").toBool()?QStringLiteral("mining"):QStringLiteral("core/")+row.value("name").toString();
}

QLabel* textLabel(const QString& name={})
{
 auto* label=new QLabel;
 label->setObjectName(name);
 label->setTextFormat(Qt::PlainText);
 label->setWordWrap(true);
 return label;
}

const QColor BackupWarningColor(QStringLiteral("#ffad4a"));

class BackupCellDelegate final : public QStyledItemDelegate {
public:
 using QStyledItemDelegate::QStyledItemDelegate;

 void paint(QPainter* painter,const QStyleOptionViewItem& option,const QModelIndex& index)const override
 {
  if(!(option.state&QStyle::State_Selected)||qvariant_cast<QBrush>(index.data(Qt::ForegroundRole)).color()!=BackupWarningColor){
   QStyledItemDelegate::paint(painter,option,index);
   return;
  }

  // The stylesheet forces white selection text. Let it paint the selection band,
  // then restore the amber warning within the style's own text rectangle.
  QStyleOptionViewItem cell(option);
  initStyleOption(&cell,index);
  auto* style=cell.widget?cell.widget->style():QApplication::style();
  const auto bounds=style->subElementRect(QStyle::SE_ItemViewItemText,&cell,cell.widget);
  const auto text=cell.fontMetrics.elidedText(cell.text,cell.textElideMode,bounds.width());
  cell.text.clear();
  style->drawControl(QStyle::CE_ItemViewItem,&cell,painter,cell.widget);
  painter->save();
  painter->setClipRect(cell.rect,Qt::IntersectClip);
  painter->setFont(cell.font);
  painter->setPen(BackupWarningColor);
  // The style draws its own text one focus margin inside that rectangle: the same here, or the word moves when chosen.
  const int inset=style->pixelMetric(QStyle::PM_FocusFrameHMargin,&option,option.widget)+1;
  painter->drawText(bounds.adjusted(inset,0,-inset,0),cell.displayAlignment,text);
  painter->restore();
 }
};
}

class WalletListMotion final : public QWidget {
public:
 explicit WalletListMotion(QWidget* parent):QWidget(parent),motion_(this){
  setAttribute(Qt::WA_TransparentForMouseEvents);
  setAttribute(Qt::WA_NoSystemBackground);
  setStyleSheet("background:transparent;border:0;");
  motion_.onDone=[this]{hide();departing_={};};
  hide();
 }

 void moveStar(const QRect& oldCell,const QRect& newCell){
  if(oldCell.isEmpty()||newCell.isEmpty()||oldCell==newCell)return;
  old_=oldCell;
  next_=newCell;
  star_=true;
  run();
 }

 void changeRow(const QRect& row,QPixmap departing={}){
  if(row.isEmpty())return;
  old_=next_=row;
  departing_=std::move(departing);
  star_=false;
  run();
 }

protected:
 void paintEvent(QPaintEvent*) override{
  if(!motion_.moving())return;
  const auto at=motion_.at();
  QPainter painter(this);
  painter.translate(-x(),-y());
  painter.setOpacity(1.-at);
  if(star_){
   painter.setPen(QColor("#69efc5"));
   painter.setFont(font());
   auto star=old_;
   star.moveTop(qRound(motion::between(old_.top(),next_.top(),at)));
   painter.drawText(star,Qt::AlignCenter,QStringLiteral("★"));
  }else if(!departing_.isNull()){
   painter.drawPixmap(old_.topLeft()+QPoint(qRound(18*at),0),departing_);
  }else{
   auto row=next_.translated(-qRound(12*(1.-at)),0);
   painter.fillRect(row,QColor("#164a4b"));
   painter.fillRect(QRect(row.left(),row.top(),3,row.height()),QColor("#69efc5"));
  }
 }

private:
 void run(){
  if(!motion::Motion::possible(parentWidget()))return;
  setGeometry(old_.united(next_).adjusted(-12,0,18,0).intersected(parentWidget()->rect()));
  if(geometry().isEmpty())return;
  show();
  raise();
  motion_.play(motion::Move);
 }
 QRect old_,next_;
 QPixmap departing_;
 bool star_{};
 motion::Motion motion_;
};

// Wallet snapshots use the same time-ordered pixel columns as the Explorer charts.
class WalletBalanceChart final:public QWidget {
public:
 explicit WalletBalanceChart(QWidget* parent):QWidget(parent){
  setObjectName("pgn-wallet-balance-history");
  setAccessibleName("Available balance history");
  setMinimumHeight(72);
 }
 void showHistory(const QJsonArray& observations){
  if(history_==observations)return;
  history_=observations;
  points_=readPoints();
  setToolTip(points_.isEmpty()?QString{}:
    QStringLiteral("Available balance readings · %1 to %2")
      .arg(localDateText(points_.front().time),localDateText(points_.back().time)));
  update();
 }
protected:
 void paintEvent(QPaintEvent*)override{
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing);
  painter.setPen(QColor("#17434d"));
  painter.setBrush(QColor("#061b22"));
  painter.drawRoundedRect(QRectF(rect()).adjusted(.5,.5,-.5,-.5),6,6);
  const auto& points=points_;
  const QRectF plot=QRectF(rect()).adjusted(12,12,-12,-12);
  if(points.size()<2||points.front().time==points.back().time){
   painter.setPen(QColor("#9fc4c4"));
   painter.drawText(plot,Qt::AlignCenter,QStringLiteral("Balance history needs two readings"));
   return;
  }
  const auto [low,high]=std::minmax_element(points.cbegin(),points.cend(),
   [](const Point& a,const Point& b){return a.atoms<b.atoms;});
  const long double range=static_cast<long double>(high->atoms)-low->atoms;
  const auto y=[&](double value){return plot.bottom()-value*plot.height();};
  const auto from=points.front().time;
  const auto time=[&](std::size_t i){return double(points[qsizetype(i)].time-from);};
  const auto value=[&](std::size_t i){
   return range==0?.5:double((static_cast<long double>(points[qsizetype(i)].atoms)-low->atoms)/range);
  };
  const auto columns=SeriesColumns(std::size_t(points.size()),time,value,0.,
                                   double(points.back().time-from),std::max(1,int(plot.width())));
  painter.setPen(QColor("#17434d"));
  painter.drawLine(QPointF(plot.left(),plot.center().y()),QPointF(plot.right(),plot.center().y()));
  QPainterPath line;
  bool begun=false;
  for(const auto& column:columns){
   const auto x=plot.left()+column.column+.5;
   if(!begun||column.gapBefore)line.moveTo(x,y(column.first));
   else line.lineTo(x,y(column.first));
   begun=true;
   if(column.low!=column.high){
    line.lineTo(x,y(column.low));
    line.lineTo(x,y(column.high));
    line.lineTo(x,y(column.last));
   }
  }
  painter.setBrush(Qt::NoBrush);
  painter.setPen(QPen(QColor("#69efc5"),1.8));
  painter.drawPath(line);
  if(!columns.empty()){
   painter.setPen(Qt::NoPen);
   painter.setBrush(QColor("#69efc5"));
   painter.drawEllipse(QPointF(plot.left()+columns.back().column+.5,y(columns.back().last)),3,3);
  }
 }
private:
 struct Point{qint64 time,atoms;};
 QList<Point> readPoints()const{
  QList<Point> points;
  for(const auto& item:history_){
   const auto observation=item.toObject();
   const auto time=observation.value("time").toInteger();
   if(const auto atoms=atomicAmount(observation,"atoms");atoms&&time>0)points.append({time,*atoms});
  }
  std::stable_sort(points.begin(),points.end(),[](const Point& a,const Point& b){return a.time<b.time;});
  return points;
 }
 QJsonArray history_;
 QList<Point> points_;
};

WalletManagementPanel::WalletManagementPanel(pgn::wallet::WalletManager* manager,QWidget* parent,const QString& genesis)
 : QWidget(parent),manager_(manager)
{
 setObjectName("pgn-wallet-management");
 setStyleSheet(dataPanelStyle()+WalletAccountStyle()+QStringLiteral(
   "QPushButton{min-height:26px;padding:0 10px;}"
   "QPushButton[pgn_primary=\"true\"]{padding:0 12px;}"
   "QToolButton{font:600 13px 'Segoe UI';color:#e8fffb;border:1px solid #256573;"
   "background:transparent;min-height:26px;padding:0 10px;border-radius:8px;}"
   "QToolButton:hover{border-color:#69efc5;background:#0a2830;}"
   "QToolButton:disabled{color:#6f9296;border-color:#17434d;}"
   "QWidget#pgn-wallet-detail{background:#0a2830;border:1px solid #17434d;border-radius:8px;}"
   "QTableWidget#pgn-wallet-selector:focus{border-color:#3a8b8b;}"
   "QPushButton#pgn-wallet-remove{border:0;background:transparent;color:#9fc4c4;font-weight:400;padding:0;text-align:left;}"
   "QPushButton#pgn-wallet-manage-back-up[pgn_attention=\"true\"]:enabled{border-color:#ffad4a;color:#ffcf8f;}"
   "QPushButton#pgn-wallet-remove:hover{color:#e8fffb;text-decoration:underline;}"
   "QPushButton#pgn-wallet-remove:disabled{color:#6f9296;}"
   "QWidget#pgn-wallet-management-core{border:1px solid #17434d;border-radius:8px;}"
   "QToolButton#pgn-wallet-open{padding-right:28px;}"
   "QToolButton#pgn-wallet-open::menu-indicator{image:url(:/frontier/chevron-down.png);width:11px;height:7px;"
   "subcontrol-origin:padding;subcontrol-position:right center;right:10px;}"
   "QToolButton#pgn-wallet-core-disclosure{padding:0 10px;}"));
 auto* outer=new QVBoxLayout(this);
 outer->setContentsMargins(0,0,0,4);
 outer->setSpacing(12);
 auto* pageActions=new QHBoxLayout;
 auto* summary=new QVBoxLayout;
 summary->setSpacing(2);
 openBalance_=textLabel("pgn-wallet-open-total");
 openBalance_->setStyleSheet("font:600 19px 'Segoe UI';color:#e8fffb;");
 openBalance_->setToolTip("Sum of open wallet balances, including read-only wallets. The same funds can appear in more than one wallet.");
 openUnavailable_=textLabel("pgn-wallet-open-unavailable");
 summary->addWidget(openBalance_);
 summary->addWidget(openUnavailable_);
 pageActions->addLayout(summary,1);
 create_=new QPushButton("Create wallet…");
 create_->setObjectName("pgn-wallet-create");
 create_->setProperty("pgn_primary",true);
 pageActions->addWidget(create_);
 open_=new QToolButton;
 open_->setText("Open another wallet…");
 open_->setObjectName("pgn-wallet-open");
 open_->setPopupMode(QToolButton::InstantPopup);
 auto* menu=new QMenu(open_);
 auto* folder=menu->addAction("Open wallet folder…");
 auto* file=menu->addAction("Open wallet .dat file…");
 auto* restore=menu->addAction("Restore from a backup…");
 restore->setObjectName("pgn-wallet-restore");
 menu->addSeparator();
 auto* watch=menu->addAction("Watch addresses (read only)…");
 watch->setObjectName("pgn-wallet-watch");
 open_->setMenu(menu);
 pageActions->addWidget(open_);
 reload_=new QPushButton("Refresh");
 reload_->setObjectName("pgn-wallet-list-refresh");
 reload_->setToolTip("Read the wallet list and public wallet details again.");
 dressRefreshButton(reload_);
 pageActions->addWidget(reload_);
 outer->addLayout(pageActions);

 message_=textLabel("pgn-wallet-management-status");
 message_->setAccessibleName("Wallet management status");
 outer->addWidget(message_);

 walletLayout_=new QBoxLayout(QBoxLayout::TopToBottom);
 walletLayout_->setSpacing(12);
 outer->addLayout(walletLayout_,1);
 wallets_=new QTableWidget(0,7);
 wallets_->setObjectName("pgn-wallet-selector");
 wallets_->setAccessibleName("Wallets");
 wallets_->setHorizontalHeaderLabels({"Main","Name","Balance","Kind","State","Last operation","Last backup"});
 auto* listHeader=wallets_->horizontalHeader();
 listHeader->setDefaultAlignment(Qt::AlignLeft|Qt::AlignVCenter);
 listHeader->setHighlightSections(false);
 listHeader->setSectionResizeMode(QHeaderView::ResizeToContents);
 listHeader->setSectionResizeMode(1,QHeaderView::Stretch);
 wallets_->verticalHeader()->hide();
 wallets_->verticalHeader()->setDefaultSectionSize(RowHeight);
 wallets_->setShowGrid(false);
 wallets_->setAlternatingRowColors(true);
 wallets_->setWordWrap(false);
 wallets_->setEditTriggers(QAbstractItemView::NoEditTriggers);
 wallets_->setSelectionBehavior(QAbstractItemView::SelectRows);
 wallets_->setSelectionMode(QAbstractItemView::SingleSelection);
 wallets_->setTabKeyNavigation(false);
 wallets_->setItemDelegateForColumn(6,new BackupCellDelegate(wallets_));
 wallets_->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Expanding);
 wallets_->setMinimumHeight(3*RowHeight);
 wallets_->setContextMenuPolicy(Qt::CustomContextMenu);
 walletLayout_->addWidget(wallets_,1);
 starMotion_=new WalletListMotion(wallets_->viewport());
 rowMotion_=new WalletListMotion(wallets_->viewport());

 detail_=new QWidget;
 detail_->setObjectName("pgn-wallet-detail");
 detail_->setAttribute(Qt::WA_StyledBackground);
 detail_->setSizePolicy(QSizePolicy::Preferred,QSizePolicy::Preferred);
 auto* detailBox=new QVBoxLayout(detail_);
 detailBox->setContentsMargins(14,12,14,12);
 detailBox->setSpacing(9);
 detailName_=textLabel("pgn-wallet-detail-name");
 detailName_->setStyleSheet("font:600 16px 'Segoe UI';color:#e8fffb;");
 detailBox->addWidget(detailName_);

 select_=new QPushButton("Show in Wallet");
 select_->setObjectName("pgn-wallet-select");
 backup_=new QPushButton("Back up…");
 backup_->setObjectName("pgn-wallet-manage-back-up");
 backup_->setAccessibleName("Back up wallet");
 load_=new QPushButton("Open");
 load_->setObjectName("pgn-wallet-load");
 load_->setProperty("pgn_primary",true);
 close_=new QPushButton("Close");
 close_->setObjectName("pgn-wallet-close");
 closeReason_=textLabel("pgn-wallet-close-reason");
 auto* detailActions=new QHBoxLayout;
 detailBackup_=textLabel("pgn-wallet-detail-backup");
 detailBackup_->setWordWrap(false);
 for(auto* action:{load_,select_,backup_,close_})detailActions->addWidget(action);
 detailActions->addStretch();
 detailBox->addLayout(detailActions);
 detailBox->addWidget(closeReason_);

 // The star in the list and the row menu invoke the same guarded action.
 setMain_=new QPushButton("Set as main",this);
 setMain_->setObjectName("pgn-wallet-set-main");
 setMain_->hide();
 detailBody_=new QBoxLayout(QBoxLayout::TopToBottom);
 detailBody_->setSpacing(12);
 detailBox->addLayout(detailBody_);
 auto* figures=new QVBoxLayout;
 figures->setSpacing(5);
 detailBody_->addLayout(figures,1);
 detailAsOf_=textLabel("pgn-wallet-balance-as-of");
 detailAsOf_->setStyleSheet(WalletCaptionStyle());
 figures->addWidget(detailAsOf_);
 detailAvailable_=textLabel("pgn-wallet-detail-available");
 detailAvailable_->setTextInteractionFlags(Qt::TextSelectableByMouse|Qt::TextSelectableByKeyboard);
 figures->addWidget(detailAvailable_);
 detailImmature_=textLabel("pgn-wallet-detail-immature");
 figures->addWidget(detailImmature_);
 figures->addSpacing(10);
 auto* historyTitle=textLabel();
 historyTitle->setText("Balance history");
 historyTitle->setStyleSheet(WalletCaptionStyle());
 figures->addWidget(historyTitle);
 balanceChart_=new WalletBalanceChart(detail_);
 figures->addWidget(balanceChart_);
 figures->addSpacing(10);
 auto* activityTitle=textLabel();
 activityTitle->setText("Recent activity");
 activityTitle->setStyleSheet(WalletCaptionStyle());
 figures->addWidget(activityTitle);
 noActivity_=textLabel();
 noActivity_->setText("No recent activity available");
 figures->addWidget(noActivity_);
 auto* activity=new QGridLayout;
 activity->setSpacing(4);
 activity->setColumnStretch(1,1);
 for(int i=0;i<ActivityCount;++i){
  activityDates_[i]=textLabel();
  activityDirections_[i]=textLabel();
  activityAmounts_[i]=textLabel("pgn-wallet-activity-amount");
  activityAmounts_[i]->setAlignment(Qt::AlignRight|Qt::AlignVCenter);
  activity->addWidget(activityDates_[i],i,0);
  activity->addWidget(activityDirections_[i],i,1);
  activity->addWidget(activityAmounts_[i],i,2);
 }
 figures->addLayout(activity);

 auto* details=new QFormLayout;
 details->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
 const auto detailField=[details](const QString& name,const QString& label){
  auto* value=textLabel(name);
  value->setTextInteractionFlags(Qt::TextSelectableByMouse|Qt::TextSelectableByKeyboard);
  auto policy=value->sizePolicy();
  policy.setHorizontalPolicy(QSizePolicy::Ignored);
  value->setSizePolicy(policy);
  details->addRow(label,value);
  return value;
 };
 auto* address=new QHBoxLayout;
 detailAddress_=new QTextEdit;
 detailAddress_->setObjectName("pgn-wallet-detail-address");
 detailAddress_->setAccessibleName("Receiving address");
 detailAddress_->setReadOnly(true);
 detailAddress_->setTabChangesFocus(true);
 detailAddress_->setLineWrapMode(QTextEdit::WidgetWidth);
 detailAddress_->setWordWrapMode(QTextOption::WrapAnywhere);
 detailAddress_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
 detailAddress_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
 detailAddress_->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Fixed);
 detailAddress_->setStyleSheet("QTextEdit,QTextEdit QWidget{background:#0a2830;border:0;color:#e8fffb;}");
 detailAddress_->document()->setDocumentMargin(0);
 detailAddress_->setFixedHeight(detailAddress_->fontMetrics().lineSpacing());
 connect(detailAddress_->document()->documentLayout(),&QAbstractTextDocumentLayout::documentSizeChanged,
         detailAddress_,[field=detailAddress_](const QSizeF& size){
          field->setFixedHeight(std::max(field->fontMetrics().lineSpacing(),qCeil(size.height())));
         });
 address->addWidget(detailAddress_,1);
 copyAddress_=new QPushButton("Copy");
 copyAddress_->setObjectName("pgn-wallet-copy-address");
 copyAddress_->setAccessibleName("Copy receiving address");
 address->addWidget(copyAddress_,0,Qt::AlignTop);
 details->addRow("Receiving address",address);
 detailKind_=detailField("pgn-wallet-detail-kind","Kind");
 detailFolder_=detailField("pgn-wallet-detail-folder","Folder");
 detailUsage_=detailField("pgn-wallet-service-binding","In use");
 details->addRow("Last backup",detailBackup_);
 detailBody_->addLayout(details,1);
 remove_=new QPushButton("Remove from this list");
 remove_->setObjectName("pgn-wallet-remove");
 removeReason_=textLabel("pgn-wallet-remove-reason");
 // Beside the list the sheet is as tall as it, and what leaves the list stays at its foot.
 detailBox->addStretch(1);
 detailBox->addWidget(remove_,0,Qt::AlignLeft);
 detailBox->addWidget(removeReason_);
 walletLayout_->addWidget(detail_);

 coreDisclosure_=new QToolButton;
 coreDisclosure_->setObjectName("pgn-wallet-core-disclosure");
 coreDisclosure_->setText("PGN Core");
 coreDisclosure_->setCheckable(true);
 coreDisclosure_->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
 coreDisclosure_->setArrowType(Qt::RightArrow);
 outer->addWidget(coreDisclosure_,0,Qt::AlignLeft);
 coreSettings_=new QWidget;
 coreSettings_->setObjectName("pgn-wallet-management-core");
 outer->addWidget(coreSettings_);
 coreSettings_->hide();
 connect(coreDisclosure_,&QToolButton::toggled,this,[this](bool open){
  coreSettings_->setVisible(open);
  coreDisclosure_->setArrowType(open?Qt::DownArrow:Qt::RightArrow);
 });
 auto* box=new QVBoxLayout(coreSettings_);
 box->setSpacing(8);
 location_=textLabel("pgn-wallet-core-location");
 location_->setTextInteractionFlags(Qt::TextSelectableByMouse);
 box->addWidget(location_);
 auto* configuration=new QHBoxLayout;
 configure_=new QPushButton("Set up Core…");
 configure_->setObjectName("pgn-wallet-setup");
 configuration->addWidget(configure_);
 cancelChange_=new QPushButton("Cancel folder change");
 cancelChange_->setObjectName("pgn-wallet-cancel-folder-change");
 cancelChange_->hide();
 configuration->addWidget(cancelChange_);
 configuration->addStretch();
 box->addLayout(configuration);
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
 auto* software=new QHBoxLayout;
 auto* components=new QPushButton("Components…");
 components->setObjectName("pgn-wallet-components");
 software->addWidget(components);
 software->addStretch();
 box->addLayout(software);
 connect(components,&QPushButton::clicked,this,[this]{if(onComponents)onComponents();});
 bootstrapGroup_=new QWidget;
 bootstrapGroup_->setObjectName("pgn-wallet-management-sync");
 box->addWidget(bootstrapGroup_);
 bootstrapGroup_->hide();
 auto* syncBox=new QVBoxLayout(bootstrapGroup_);
 syncBox->setContentsMargins(0,0,0,0);
 syncBox->setSpacing(8);
 auto* syncNote=textLabel();
 syncNote->setText("On the first testnet sync, Horizon downloads a set of blocks for Core to verify. Use the button below to retry the download.");
 syncBox->addWidget(syncNote);
 bootstrap_=new QPushButton("Apply testnet bootstrap");
 bootstrap_->setObjectName("pgn-wallet-chain-bootstrap");
 syncBox->addWidget(bootstrap_,0,Qt::AlignLeft);
 bootstrapStatus_=textLabel("pgn-wallet-chain-bootstrap-status");
 bootstrapStatus_->hide();
 syncBox->addWidget(bootstrapStatus_);
 connect(bootstrap_,&QPushButton::clicked,this,[this]{if(onChainBootstrap)onChainBootstrap();});
 connect(configure_,&QPushButton::clicked,this,[this]{setupFields_->setVisible(setupFields_->isHidden());});
 connect(reload_,&QPushButton::clicked,this,[this]{
  if(manager_->ready())manager_->refresh();
 });
 new LoadingOutline(reload_,[this]{
  return manager_->readingList()?QStringLiteral("Reading wallets…"):QString{};
 });
 connect(browse,&QPushButton::clicked,this,[this]{const auto path=QFileDialog::getExistingDirectory(this,"Choose PGN Core data folder",directory_->text());if(!path.isEmpty())directory_->setText(path);});
 const auto apply=[this](bool existing){
  if(setupBusy_||pending_||!onApplySetup)return;
  setupBusy_=true;
  setupError_.clear();
  setupFields_->setEnabled(false);
  message_->setText("Checking PGN Core files…");
  message_->show();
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
 connect(load_,&QPushButton::clicked,this,[this]{manager_->load(chosenWallet());});
 connect(select_,&QPushButton::clicked,this,[this]{
  const auto selected=chosenRow();
  if(selected.value("mining").toBool()){
   if(onShowMiningWallet)onShowMiningWallet();
  }else if(selected.value("displayed").toBool()){
   if(onShowCoreWallet)onShowCoreWallet();
  }else{
   const QPointer<WalletManagementPanel> panel(this);
   manager_->select(chosenWallet(),[panel]{
    if(panel&&panel->onShowCoreWallet)panel->onShowCoreWallet();
   });
  }
 });
 connect(setMain_,&QPushButton::clicked,this,[this]{
  if(chosenRow().value("mining").toBool())manager_->setMiningMain();
  else manager_->setMain(chosenWallet());
 });
 connect(close_,&QPushButton::clicked,this,[this]{manager_->unload(chosenWallet());});
 connect(remove_,&QPushButton::clicked,this,&WalletManagementPanel::confirmRemove);
 connect(backup_,&QPushButton::clicked,this,[this]{if(onBackup)onBackup(chosenWallet());});
 connect(copyAddress_,&QPushButton::clicked,this,[this]{
  const auto address=chosenRow().value("address").toString();
  if(address.isEmpty())return;
  QApplication::clipboard()->setText(address);
  copyAddress_->setText("Copied");
  QTimer::singleShot(1500,copyAddress_,[button=copyAddress_]{button->setText("Copy");});
 });
 connect(wallets_,&QTableWidget::itemSelectionChanged,this,&WalletManagementPanel::updateWalletActions);
 connect(wallets_,&QTableWidget::cellClicked,this,[this](int,int column){
  if(column==0)setMain_->click();
 });
 connect(wallets_,&QTableWidget::cellDoubleClicked,this,[this](int,int column){
  if(column!=0)select_->click();
 });
 connect(wallets_,&QWidget::customContextMenuRequested,this,&WalletManagementPanel::showWalletMenu);
 for(const auto key:{Qt::Key_Return,Qt::Key_Enter}){
  auto* shortcut=new QShortcut(QKeySequence(key),wallets_);
  shortcut->setContext(Qt::WidgetShortcut);
  connect(shortcut,&QShortcut::activated,select_,&QPushButton::click);
 }
 auto* starShortcut=new QShortcut(QKeySequence(Qt::Key_Space),wallets_);
 starShortcut->setContext(Qt::WidgetShortcut);
 connect(starShortcut,&QShortcut::activated,setMain_,&QPushButton::click);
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
 if(!configured||changed)setupFields_->setVisible(!configured);
 setupFields_->setEnabled(!pending&&!setupBusy_);
 existingSetup_->setVisible(!configured);
 if(configured)preserveNetwork_->setChecked(false);
 preserveNetwork_->setVisible(!configured);
 updateSetupActions();
 if(configured&&!directory.isEmpty()){directory_->setText(directory);if(!savedWallet.isEmpty())setupWallet_->setText(savedWallet);else if(!manager_->serviceWallet().isEmpty())setupWallet_->setText(manager_->serviceWallet());}
 configure_->setEnabled(!pending);cancelChange_->setVisible(pending);
 if(pending)location_->setText(location_->text()+"\nScheduled Core data folder: "+pendingDirectory+"\nWaiting for the current Core to stop cleanly. Reopening Horizon while Core is still running keeps the current folder.");
 refresh();
}
std::optional<pgn::wallet::ExistingCoreNetworkSelection> WalletManagementPanel::existingNetworkSettings() const
{
 if(configured_||!preserveNetwork_->isChecked())return std::nullopt;
 return pgn::wallet::ExistingCoreNetworkSelection{existingRpcPort_->value(),existingPeerPort_->value(),
  existingPeers_->text().split(QRegularExpression("\\s+"),Qt::SkipEmptyParts),localPeerListener_->isChecked()};
}
void WalletManagementPanel::resizeEvent(QResizeEvent* event){
 const bool side=event->size().width()>=SideBySideWidth;
 const auto direction=side?QBoxLayout::LeftToRight:QBoxLayout::TopToBottom;
 if(walletLayout_->direction()!=direction)walletLayout_->setDirection(direction);
 const auto bodyDirection=side?QBoxLayout::TopToBottom:QBoxLayout::LeftToRight;
 if(detailBody_->direction()!=bodyDirection)detailBody_->setDirection(bodyDirection);
 detail_->setMinimumWidth(side?400:0);
 detail_->setMaximumWidth(side?440:QWIDGETSIZE_MAX);
 QWidget::resizeEvent(event);
}
void WalletManagementPanel::setChainBootstrapStatus(const QString& status,bool finished){
 bootstrap_->setEnabled(finished);bootstrapStatus_->setText(status);bootstrapStatus_->setVisible(!status.isEmpty());
}
void WalletManagementPanel::showCoreSettings(){coreDisclosure_->setChecked(true);}
void WalletManagementPanel::showConnectionIssue(const QString& reason){
 setupFields_->setVisible(true);
 connectionIssue_="The existing wallet could not be reconnected. "+reason;
 refresh();
}
bool WalletManagementPanel::createSuggested(){
 if(configured_||pending_||setupBusy_||!apply_||!onApplySetup||preserveNetwork_->isChecked()||disableWallet_->isChecked()||
    !applySetup_->isEnabled()||directory_->text().trimmed().isEmpty()||setupWallet_->text().trimmed().isEmpty())return false;
 apply_(false);return true;
}
void WalletManagementPanel::finishSetup(const QString& error){
 setupBusy_=false;
 setupError_=error;
 setupFields_->setEnabled(!pending_);
 refresh();
}
void WalletManagementPanel::refresh(){
 QJsonArray rows;
 if(miningPresent_){
  auto row=miningDetails_;
  row.insert("name","Mining wallet");
  row.insert("mining",true);
  rows.append(row);
 }
 const auto coreWallets=manager_->wallets();
 for(const bool loaded:{true,false})
  for(const auto& row:coreWallets)
   if(row.toObject().value("loaded").toBool()==loaded)rows.append(row);
 const auto selected=walletKey(chosenRow());
 const auto configuredMain=manager_->mainWallet();
 const bool testnet=manager_->network()=="test"||(manager_->network().isEmpty()&&miningPresent_);
 const bool miningMain=miningPresent_&&(manager_->isMiningMain()||(!configuredMain&&defaultMiningMain_));
 const auto mainKey=miningMain?QStringLiteral("mining"):
   QStringLiteral("core/")+configuredMain.value_or(manager_->defaultCoreWallet());
 BalanceSum total,unavailable;
 for(const auto& item:rows){
  const auto row=item.toObject();
  if(!(row.value("mining").toBool()||row.value("loaded").toBool()))continue;
  total.add(atomicAmount(row,"available"));
  for(const auto field:{"immature","pending"}){
   const auto amount=atomicAmount(row,QString::fromLatin1(field));
   total.add(amount);
   unavailable.add(amount);
  }
 }
 const bool catalogueIncomplete=!manager_->ready()||manager_->readingList();
 openBalance_->setText(QStringLiteral("Open wallets · %1").arg(total.display(testnet)));
 // A sum that misses a wallet says so once, in words.
 const bool partial=(catalogueIncomplete||total.incomplete||unavailable.incomplete)&&total.observed;
 openUnavailable_->setText(QStringLiteral("Not yet spendable · %1").arg(unavailable.display(testnet))+
  (partial?QStringLiteral("  ·  a wallet is not read yet"):QString{}));
 const auto numericFont=amountFont(13);
 auto* balanceHeader=wallets_->horizontalHeaderItem(2);
 balanceHeader->setText(QStringLiteral("Balance (%1)").arg(QString::fromLatin1(wallet::currencyTicker(testnet))));
 balanceHeader->setTextAlignment(Qt::AlignRight|Qt::AlignVCenter);
 QSet<QString> keys;
 for(const auto& row:rows)keys.insert(walletKey(row.toObject()));

 // Preserve the inspected row across refreshes and capture only the pixels of a departing row.
 QSet<QString> previousKeys;
 QRect oldStar,departingRect;
 QPixmap departingImage;
 const auto cellRect=[this](int row,int column){return wallets_->visualItemRect(wallets_->item(row,column));};
 const auto rowRect=[this,&cellRect](int row){
  auto rect=cellRect(row,0).united(cellRect(row,wallets_->columnCount()-1));
  return rect.intersected(wallets_->viewport()->rect());
 };
 const bool animate=haveList_&&motion::Motion::possible(wallets_->viewport());
 for(int row=0;row<wallets_->rowCount();++row){
  const auto* item=wallets_->item(row,0);
  const auto key=walletKey(item->data(Qt::UserRole).toJsonObject());
  previousKeys.insert(key);
  if(item->text()==QStringLiteral("★"))oldStar=cellRect(row,0);
  if(animate&&departingRect.isEmpty()&&!keys.contains(key))departingRect=rowRect(row);
 }
 if(!departingRect.isEmpty())departingImage=wallets_->viewport()->grab(departingRect);

 int selection=-1,shownRow=-1,newMain=-1,arriving=-1;
 {
  const QSignalBlocker quiet(wallets_);
  wallets_->setRowCount(rows.size());
  for(int at=0;at<rows.size();++at){
   auto row=rows[at].toObject();
   const auto key=walletKey(row);
   const bool mining=row.value("mining").toBool();
   const bool displayed=row.value("displayed").toBool()&&(mining||!miningDetails_.value("displayed").toBool());
   row.insert("displayed",displayed);
   const auto name=row.value("name").toString();
   const auto folder=QDir::toNativeSeparators(row.value("folder").toString());
   row.insert("folder",folder);
   auto backup=row.value("lastBackup").toString();
   if(backup.isEmpty()&&!mining&&lastBackup)backup=lastBackup(name);
   row.insert("lastBackup",backup);
   const auto loaded=row.value("loaded");
   const auto state=mining&&!row.value("address").toString().isEmpty()?QStringLiteral("Available"):
      loaded.isBool()?(loaded.toBool()?QStringLiteral("Open"):QStringLiteral("Closed")):Missing;
   const bool historical=!mining&&!loaded.toBool();
   const auto amount=atomicAmount(row,historical?"lastKnownAvailableAtoms":"available");
   const QStringList cells{key==mainKey?QStringLiteral("★"):QStringLiteral("☆"),walletName(row),
    amount?columnAmount(*amount):Missing,walletKind(row),state,activityDate(row.value("lastOperation")),backupDate(backup)};
   for(int column=0;column<cells.size();++column){
    auto* item=wallets_->item(at,column);
    if(!item)wallets_->setItem(at,column,item=new QTableWidgetItem);
    if(item->text()!=cells[column]){
     item->setText(cells[column]);
     item->setToolTip(plainTip(cells[column]));
    }
    if(column==0){
     item->setData(Qt::UserRole,row);
     item->setData(Qt::AccessibleTextRole,key==mainKey?QStringLiteral("Main wallet"):QStringLiteral("Set as main"));
     item->setTextAlignment(Qt::AlignCenter);
     item->setForeground(QColor(key==mainKey?"#69efc5":"#a4c6c7"));
     item->setToolTip(key==mainKey?"Main wallet":"Set as main");
    }else if(column==1)item->setData(Qt::UserRole,name);
    else if(column==2){
     item->setFont(amount?numericFont:QFont{});
     item->setTextAlignment(Qt::AlignRight|Qt::AlignVCenter);
     item->setForeground(QColor(historical?"#9fc4c4":"#e8fffb"));
     const auto readAt=dateSeconds(row.value("balanceAsOf"));
     const auto suffix=historical&&readAt>0?QStringLiteral(" · As of %1").arg(localDateText(readAt)):QString{};
     item->setToolTip(plainTip(walletAmount(amount,testnet)+suffix));
    }
    else if(column==4)item->setForeground(loaded.toBool()?QColor("#69efc5"):QColor("#9fc4c4"));
    else if(column==6){
     item->setForeground(backupNeedsAttention(row)?BackupWarningColor:QColor("#9fc4c4"));
     const auto backupTime=dateSeconds(row.value("lastBackup"));
     item->setToolTip(backupTime<=0?QStringLiteral("Never backed up in Horizon"):
      backupNeedsAttention(row)?QStringLiteral("Backup predates the last operation · %1").arg(cells[column]):cells[column]);
    }
   }
   if(key==selected)selection=at;
   if(displayed)shownRow=at;
   if(key==mainKey)newMain=at;
   if(animate&&arriving<0&&!previousKeys.contains(key))arriving=at;
  }
  if(selection<0)selection=shownRow>=0?shownRow:newMain;
  if(selection<0&&!rows.isEmpty())selection=0;
  if(selection>=0&&wallets_->currentRow()!=selection)wallets_->selectRow(selection);
  else if(selection<0)wallets_->clearSelection();
 }
 if(animate){
  if(newMain>=0)starMotion_->moveStar(oldStar,cellRect(newMain,0));
  if(!departingImage.isNull())rowMotion_->changeRow(departingRect,std::move(departingImage));
  else if(arriving>=0)rowMotion_->changeRow(rowRect(arriving));
 }
 haveList_=manager_->ready()||!rows.isEmpty();
 updateWalletActions();
 if(manager_->ready())connectionIssue_.clear();
 QString status=setupError_.isEmpty()?connectionIssue_:setupError_;
 if(status.isEmpty())status=manager_->message();
 const QStringList visibleInPage{"Wallet list refreshed.","Wallet operation finished.","Displayed wallet changed.",
  "Main wallet saved for this network.","Wallet opened.","Wallet closed.","Wallet removed from this list."};
 if(visibleInPage.contains(status))status.clear();
 if(status.isEmpty()&&!manager_->ready()){
  if(walletDisabled_)status="Wallets are disabled in PGN Core.";
  else if(configured_)status="Waiting for PGN Core…";
  else status="PGN Core is not connected. Open the PGN Core section below to set it up.";
 }
 if(status.isEmpty()&&rows.isEmpty())status=manager_->readingList()?"Reading wallets…":"No wallets to show.";
 message_->setText(status);
 message_->setVisible(!status.isEmpty());
}

QJsonObject WalletManagementPanel::chosenRow()const{
 const auto* item=wallets_->item(wallets_->currentRow(),0);
 return item?item->data(Qt::UserRole).toJsonObject():QJsonObject{};
}

QString WalletManagementPanel::chosenWallet()const{return chosenRow().value("name").toString();}

void WalletManagementPanel::setMiningWalletPresent(bool present){
 if(miningPresent_==present)return;
 miningPresent_=present;
 refresh();
}

void WalletManagementPanel::setDefaultMiningMain(bool mining){
 if(defaultMiningMain_==mining)return;
 defaultMiningMain_=mining;
 refresh();
}

void WalletManagementPanel::setMiningWalletDetails(const QString& address,bool displayed,
    std::optional<qint64> available,std::optional<qint64> immature,const QString& lastOperation,
    std::optional<qint64> pending){
 auto row=miningDetails_;
 row.insert("address",address);
 row.insert("displayed",displayed);
 row.insert("available",available?QString::number(*available):QString{});
 row.insert("immature",immature?QString::number(*immature):QString{});
 row.insert("pending",pending?QString::number(*pending):QString{});
 row.insert("lastOperation",lastOperation);
 if(row==miningDetails_)return;
 miningDetails_=row;
 refresh();
}

void WalletManagementPanel::setMiningWalletActivity(const QJsonArray& transactions,const QJsonArray& balanceHistory){
 if(miningDetails_.value("transactions").toArray()==transactions&&
    miningDetails_.value("balanceHistory").toArray()==balanceHistory)return;
 miningDetails_.insert("transactions",transactions);
 miningDetails_.insert("balanceHistory",balanceHistory);
 refresh();
}

void WalletManagementPanel::updateWalletActions(){
 const auto row=chosenRow();
 const bool known=!row.isEmpty(),mining=row.value("mining").toBool();
 const bool loaded=row.value("loaded").toBool();
 const bool available=manager_->ready()&&!manager_->busy();
 const bool displayed=row.value("displayed").toBool();
 const auto name=row.value("name").toString();
 const auto main=manager_->mainWallet();
 const bool mainSaved=mining?manager_->isMiningMain():(main&&*main==name);
 const auto address=row.value("address").toString();
 const bool testnet=manager_->network()=="test"||(manager_->network().isEmpty()&&miningPresent_);

 reload_->setEnabled(manager_->ready()&&!manager_->readingList());
 create_->setEnabled(available);
 open_->setEnabled(available);
 detail_->setVisible(known);
 detailName_->setText(walletName(row));
 const bool historical=!mining&&!loaded;
 const auto asOf=dateSeconds(row.value("balanceAsOf"));
 detailAsOf_->setText(historical?(asOf>0?QStringLiteral("As of %1").arg(localDateText(asOf)):
                                              QStringLiteral("Last known available balance")):
                                              QStringLiteral("Available balance"));
 const auto availableAtoms=atomicAmount(row,historical?"lastKnownAvailableAtoms":"available");
 detailAvailable_->setText(availableAtoms?walletAmount(availableAtoms,testnet):QStringLiteral("Not read yet"));
 detailAvailable_->setStyleSheet(availableAtoms?QStringLiteral("font:600 24px 'Segoe UI';color:#e8fffb;")
                                               :QStringLiteral("font:16px 'Segoe UI';color:#9fc4c4;"));
 const auto immature=atomicAmount(row,historical?"lastKnownImmatureAtoms":"immature");
 const auto pending=atomicAmount(row,historical?"lastKnownPendingAtoms":"pending");
 detailImmature_->setText(QStringLiteral("Immature %1  ·  Pending %2")
                         .arg(walletAmount(immature,testnet),walletAmount(pending,testnet)));
 detailImmature_->setVisible(immature||pending);
 balanceChart_->showHistory(row.value("balanceHistory").toArray());
 const auto activity=row.value("transactions").toArray();
 noActivity_->setVisible(activity.isEmpty());
 for(int i=0;i<ActivityCount;++i){
  const bool exists=i<activity.size();
  for(auto* field:{activityDates_[i],activityDirections_[i],activityAmounts_[i]})field->setVisible(exists);
  if(!exists)continue;
  const auto entry=activity[i].toObject();
  const auto amount=atomicAmount(entry,"atoms");
  activityDates_[i]->setText(activityDate(entry.value("time")));
  activityDirections_[i]->setText(operationDirection(entry,amount.value_or(0)));
  const auto text=walletAmount(amount,testnet);
  activityAmounts_[i]->setText(amount&&*amount>0?QStringLiteral("+")+text:text);
  activityAmounts_[i]->setStyleSheet(amount&&*amount>0?QStringLiteral("color:#69efc5;"):QStringLiteral("color:#e8fffb;"));
 }
 const auto shownAddress=shown(address);
 if(detailAddress_->toPlainText()!=shownAddress)detailAddress_->setPlainText(shownAddress);
 copyAddress_->setEnabled(!address.isEmpty());
 detailKind_->setText(walletKind(row));
 const auto folder=row.value("folder").toString();
 detailFolder_->setText(shown(folder));
 detailFolder_->setToolTip(plainTip(folder));
 const auto backup=row.value("lastBackup");
 detailBackup_->setText(backupDate(backup));
 detailBackup_->setStyleSheet(backupNeedsAttention(row)?QStringLiteral("color:#ffad4a;"):QStringLiteral("color:#9fc4c4;"));
 detailBackup_->setToolTip(dateSeconds(backup)<=0?QStringLiteral("Never backed up in Horizon"):
  backupNeedsAttention(row)?QStringLiteral("Backup predates the last operation"):QStringLiteral("Last backup"));
 QStringList usage;
 if(displayed)usage.append("Shown in Wallet");
 if(mining)usage.append("Receives mining rewards");
 if(row.value("service").toBool())usage.append("Mining and audit service");
 detailUsage_->setText(usage.isEmpty()&&manager_->ready()?QStringLiteral("Not in use"):shown(usage.join(" · ")));

 setMain_->setEnabled(known&&!mainSaved&&(mining||available));
 select_->setEnabled(known&&(mining?bool(onShowMiningWallet):available&&loaded));
 load_->setVisible(!mining&&!loaded);
 load_->setEnabled(known&&available);
 close_->setVisible(mining||loaded);
 const QString closeReason=mining?QStringLiteral("The Mining wallet stays available for mining rewards."):
                                    loaded?manager_->unloadReason(name):QString{};
 const QString removeReason=mining?QStringLiteral("The Mining wallet always stays in this list."):
                                     known?manager_->removeReason(name):QString{};
 close_->setEnabled(known&&!mining&&loaded&&available&&closeReason.isEmpty());
 remove_->setEnabled(known&&!mining&&available&&removeReason.isEmpty());
 closeReason_->setText(closeReason);
 closeReason_->setVisible(!closeReason.isEmpty());
 close_->setToolTip(plainTip(closeReason));
 removeReason_->setText(removeReason);
 // The Mining wallet never leaves the list: nothing to offer there.
 remove_->setVisible(!mining);
 removeReason_->setVisible(!mining&&!removeReason.isEmpty());
 remove_->setToolTip(plainTip(removeReason));
 backup_->setVisible(!mining&&bool(onBackup));
 backup_->setEnabled(known&&available&&loaded);
 // The key that ends the warning wears its colour.
 if(const bool attention=backupNeedsAttention(row);backup_->property("pgn_attention").toBool()!=attention){
  backup_->setProperty("pgn_attention",attention);
  backup_->style()->unpolish(backup_);backup_->style()->polish(backup_);
 }
 backup_->setToolTip(loaded?"Save a copy of this wallet to a file.":"Open this wallet first: PGN Core writes the copy itself.");
}

void WalletManagementPanel::showWalletMenu(const QPoint& pos){
 const auto index=wallets_->indexAt(pos);
 if(!index.isValid())return;
 wallets_->selectRow(index.row());
 const auto key=walletKey(chosenRow());
 auto* menu=new QMenu(wallets_);
 menu->setObjectName("pgn-wallet-context-menu");
 menu->setAttribute(Qt::WA_DeleteOnClose);
 menu->setToolTipsVisible(true);
 const auto add=[&](QPushButton* button,const QString& label=QString{}){
  auto* action=menu->addAction(label.isEmpty()?button->text():label);
  action->setEnabled(button->isEnabled());
  action->setToolTip(button->toolTip());
  connect(action,&QAction::triggered,this,[this,key,button]{
   if(key==walletKey(chosenRow()))button->click();
  });
 };
 if(!load_->isHidden())add(load_);
 add(select_);
 if(!backup_->isHidden())add(backup_);
 if(!close_->isHidden())add(close_);
 menu->addSeparator();
 add(setMain_);
 add(copyAddress_,"Copy receiving address");
 menu->addSeparator();
 add(remove_);
 menu->popup(wallets_->viewport()->mapToGlobal(pos));
}

void WalletManagementPanel::confirmRemove(){
 const auto row=chosenRow();
 const auto name=row.value("name").toString();
 if(row.isEmpty()||row.value("mining").toBool()||!manager_->removeReason(name).isEmpty())return;
 auto* confirmation=new QMessageBox(QMessageBox::Question,"Remove wallet from this list",
  QString("Remove %1 from Horizon’s list and stop PGN Core from opening it at startup?").arg(walletName(row)),
  QMessageBox::Cancel,this);
 confirmation->setObjectName("pgn-wallet-remove-confirmation");
 confirmation->setTextFormat(Qt::PlainText);
 confirmation->setInformativeText(QString("No files will be deleted or moved.\n\nFolder: %1\n\nUse Open another wallet… to bring it back.").arg(shown(row.value("folder").toString())));
 auto* confirm=confirmation->addButton("Remove from this list",QMessageBox::AcceptRole);
 confirm->setObjectName("pgn-wallet-confirm-remove");
 confirmation->setDefaultButton(QMessageBox::Cancel);
 confirmation->setAttribute(Qt::WA_DeleteOnClose);
 connect(confirm,&QPushButton::clicked,this,[this,name]{manager_->remove(name);});
 confirmation->open();
}
}
