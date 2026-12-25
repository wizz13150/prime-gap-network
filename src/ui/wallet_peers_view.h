#pragma once
#include "ui/date_text.h"
#include "ui/wallet_style.h"
#include "ui/loading_outline.h"
#include "ui/refresh_button.h"
#include "ui/peer_map_widget.h"
#include "ui/node_presence.h"
#include <QButtonGroup>
#include <QDateTime>
#include <QFrame>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLocale>
#include <QMap>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QSet>
#include <QShowEvent>
#include <QStackedWidget>
#include <QStyledItemDelegate>
#include <QTableWidget>
#include <QTimer>
#include <QTimeZone>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>
#include <iterator>
#include <functional>
#include <optional>

namespace pgn::ui {
// The Peers page of the wallet's Explorer. Beta 137: a map of the peers around this node first, with the detail of
// the peer under the mouse beside it; the table of earlier Betas stays one click away (Map | Table), with a Role column.
class WalletPeersView final:public QWidget {
 class TransferSizeDelegate final:public QStyledItemDelegate {
 public:
  using QStyledItemDelegate::QStyledItemDelegate;
  QString displayText(const QVariant& value,const QLocale&)const override{return peerBytesText(value.toLongLong());}
 };
public:
 using Reader=std::function<void(std::function<void(QJsonArray,QString)>)>;
 std::function<QString()> networkPlaces;
 // Asks Core to close or refuse a connection. Without it the page only shows.
 using Act=std::function<void(const QString& method,const QJsonArray& params,std::function<void(QJsonValue,QString)>)>;
 void setAct(Act act){act_=std::move(act);presentDetail(map_->focusedPeer());readBlocked();}
 // The host of "192.0.2.5:48933" or "[2001:db8::1]:48933"; empty for an address Core does not refuse by its number
 // (a name, this computer itself).
 static QString peerHost(const QString& address){
  const auto host=address.startsWith('[')?address.mid(1,address.indexOf(']')-1):address.count(':')==1?address.section(':',0,0):address;
  const QHostAddress ip(host);return ip.isNull()||ip.isLoopback()?QString{}:host;
 }
 // workRead (optional): the ids of getpgnworkpeers, the peers that negotiated Work. Without it the role of a Core peer
 // follows the Work bytes it was sent.
 explicit WalletPeersView(Reader read,QWidget* parent=nullptr):WalletPeersView(std::move(read),{},parent){}
 WalletPeersView(Reader read,Reader workRead,QWidget* parent=nullptr):QWidget(parent),read_(std::move(read)),workRead_(std::move(workRead)){
  auto readable=font();readable.setPixelSize(13);setFont(readable);
  // The same tables, letters and buttons as the wallet's other pages.
  setStyleSheet(WalletAccountStyle()+"QHeaderView::section{border-right:0;}QTableWidget::item{padding:5px 8px;border:0;}QPushButton{min-height:28px;}"
   // Map | Table read like the wallet's own page switches (Balances, Send…): framed, the open one filled.
   "QPushButton[pgnPeersMode=\"true\"]{min-height:26px;padding:0 14px;border-radius:6px;color:#8aa7ab;background:transparent;border:1px solid #23474b;}"
   "QPushButton[pgnPeersMode=\"true\"]:checked{color:#e8fffb;background:#0c2a2c;border:1px solid #3fb89a;}"
   "QPushButton[pgnPeersMode=\"true\"]:hover{color:#e8fffb;border-color:#3fb89a;}"
   // The map sits in the table's frame (HorizonWorkspaceControlStyle); the detail is a card of the network index (Beta 136).
   "QFrame#pgn-peers-map-frame{background:#020f15;border:1px solid #174b56;border-radius:9px;}"
   "QWidget#pgn-peers-map,QWidget#pgn-peers-exchanges{background:transparent;}"
   "QFrame#pgn-peers-detail{background:#0b252c;border:1px solid #27525b;border-radius:6px;}"
   "QFrame#pgn-peers-detail QLabel{background:transparent;border:0;}"
   "QLabel[pgnRole=\"title\"]{font:600 12px 'Segoe UI';color:#a9c6ca;letter-spacing:1px;}"
   "QLabel[pgnRole=\"line\"]{font:12px 'Segoe UI';color:#cfe3e6;}"
   "QLabel#pgn-peers-legend{font:12px 'Segoe UI';color:#9fc4c4;}");
  auto* layout=new QVBoxLayout(this);layout->setContentsMargins(20,10,20,10);
  auto* tools=new QHBoxLayout;status_=new QLabel("Peer information has not been read yet");status_->setObjectName("pgn-peers-status");status_->setTextFormat(Qt::PlainText);status_->setWordWrap(true);tools->addWidget(status_,1);
  auto* modes=new QButtonGroup(this);modes->setExclusive(true);
  for(const auto& [name,label]:{std::pair{"map","Map"},std::pair{"table","Table"}}){
   auto* button=new QPushButton(label);button->setObjectName(QString("pgn-peers-mode-%1").arg(name));button->setCheckable(true);button->setProperty("pgnPeersMode",true);
   button->setToolTip(QString(name)=="map"?"Peers around this node: role, direction, latency, time connected and what they exchange":"Every peer in a sortable table");
   modes->addButton(button);tools->addWidget(button);(QString(name)=="map"?mapMode_:tableMode_)=button;
  }
  tools->addSpacing(8);
  refresh_=new QPushButton("Refresh");refresh_->setObjectName("pgn-peers-refresh");refresh_->setToolTip("Read the peers of this node again.");dressRefreshButton(refresh_);tools->addWidget(refresh_);layout->addLayout(tools);
  pages_=new QStackedWidget;pages_->setObjectName("pgn-peers-pages");layout->addWidget(pages_,1);

  // The map, its legend, and the detail card.
  auto* mapPage=new QWidget;auto* mapRow=new QHBoxLayout(mapPage);mapRow->setContentsMargins(0,0,0,0);mapRow->setSpacing(10);
  auto* mapColumn=new QVBoxLayout;mapColumn->setSpacing(6);
  auto* mapFrame=new QFrame;mapFrame->setObjectName("pgn-peers-map-frame");auto* mapBox=new QVBoxLayout(mapFrame);mapBox->setContentsMargins(1,1,1,1);
  map_=new PeerMapWidget;mapBox->addWidget(map_);mapColumn->addWidget(mapFrame,1);
  legend_=new QLabel;legend_->setObjectName("pgn-peers-legend");legend_->setWordWrap(true);legend_->setTextFormat(Qt::RichText);
  legend_->setToolTip("Click a role to hide or show its peers on the map.");
  connect(legend_,&QLabel::linkActivated,this,[this](const QString& link){
   if(!link.startsWith("role:"))return;const int role=link.mid(5).toInt();auto hidden=map_->hiddenRoles();
   if(hidden.contains(role))hidden.remove(role);else hidden.insert(role);map_->setHiddenRoles(hidden);presentLegend();
  });
  mapColumn->addWidget(legend_);mapRow->addLayout(mapColumn,1);
  detail_=new QFrame;detail_->setObjectName("pgn-peers-detail");detail_->setFixedWidth(330);
  auto* card=new QVBoxLayout(detail_);card->setContentsMargins(14,12,14,12);card->setSpacing(6);
  detailTitle_=new QLabel;detailTitle_->setObjectName("pgn-peers-detail-title");detailTitle_->setProperty("pgnRole","title");card->addWidget(detailTitle_);
  detailValue_=new QLabel;detailValue_->setObjectName("pgn-peers-detail-value");card->addWidget(detailValue_);
  detailSentence_=new QLabel;detailSentence_->setObjectName("pgn-peers-detail-sentence");detailSentence_->setProperty("pgnRole","line");detailSentence_->setWordWrap(true);card->addWidget(detailSentence_);
  detailRows_=new QLabel;detailRows_->setObjectName("pgn-peers-detail-rows");detailRows_->setTextFormat(Qt::RichText);detailRows_->setWordWrap(true);detailRows_->setTextInteractionFlags(Qt::TextSelectableByMouse);card->addWidget(detailRows_);
  auto* exchangesTitle=new QLabel("EXCHANGES");exchangesTitle->setProperty("pgnRole","title");card->addSpacing(4);card->addWidget(exchangesTitle);
  exchanges_=new PeerExchangeBars;card->addWidget(exchanges_);card->addStretch(1);
  detailHint_=new QLabel;detailHint_->setObjectName("pgn-peers-detail-hint");detailHint_->setStyleSheet("font:12px 'Segoe UI';color:#7fa9ad;");detailHint_->setWordWrap(true);card->addWidget(detailHint_);
  // One peer kept by a click: close its connection, or refuse it for a day. What is refused is listed, and undone by one click.
  acts_=new QWidget;auto* actRow=new QHBoxLayout(acts_);actRow->setContentsMargins(0,4,0,0);actRow->setSpacing(8);
  disconnect_=new QPushButton("Disconnect");disconnect_->setObjectName("pgn-peers-disconnect");disconnect_->setToolTip("Close this connection. The peer may come back by itself.");
  block_=new QPushButton("Block for 24 hours");block_->setObjectName("pgn-peers-block");block_->setToolTip("Close this connection and refuse this address for 24 hours. You can undo it here.");
  actRow->addWidget(disconnect_);actRow->addWidget(block_);actRow->addStretch();card->addWidget(acts_);acts_->hide();
  acted_=new QLabel;acted_->setObjectName("pgn-peers-acted");acted_->setProperty("pgnRole","line");acted_->setWordWrap(true);acted_->setTextFormat(Qt::PlainText);acted_->hide();card->addWidget(acted_);
  blocked_=new QLabel;blocked_->setObjectName("pgn-peers-blocked");blocked_->setProperty("pgnRole","line");blocked_->setWordWrap(true);blocked_->setTextFormat(Qt::RichText);blocked_->setTextInteractionFlags(Qt::LinksAccessibleByMouse|Qt::LinksAccessibleByKeyboard);blocked_->hide();card->addWidget(blocked_);
  connect(disconnect_,&QPushButton::clicked,this,[this]{askCore("disconnectnode",{QString(),shownPeer_},QString("Peer #%1 is disconnected.").arg(shownPeer_));});
  connect(block_,&QPushButton::clicked,this,[this]{const auto host=shownHost_;if(!host.isEmpty())askCore("setban",{host,"add",86400},host+" is disconnected and refused for 24 hours.");});
  connect(blocked_,&QLabel::linkActivated,this,[this](const QString& subnet){askCore("setban",{subnet,"remove"},subnet.section('/',0,0)+" may connect again.");});
  mapRow->addWidget(detail_);
  pages_->addWidget(mapPage);
  map_->onFocusChanged=[this](qint64 id){presentDetail(id);};
  map_->onSelected=[this](qint64 id){selectRow(id);};

  table_=new QTableWidget(0,9);table_->setObjectName("pgn-wallet-peers");table_->setHorizontalHeaderLabels({"ID","Connection","Endpoint","Client","Connected since (UTC)","Latency (estimated)","Received","Sent","Role"});
  auto* sizeDelegate=new TransferSizeDelegate(table_);
  table_->setItemDelegateForColumn(6,sizeDelegate);
  table_->setItemDelegateForColumn(7,sizeDelegate);
  table_->setEditTriggers(QAbstractItemView::NoEditTriggers);table_->setSelectionBehavior(QAbstractItemView::SelectRows);table_->setSelectionMode(QAbstractItemView::SingleSelection);table_->setAlternatingRowColors(true);table_->verticalHeader()->hide();table_->verticalHeader()->setDefaultSectionSize(32);table_->setShowGrid(false);table_->setWordWrap(false);table_->horizontalHeader()->setHighlightSections(false);table_->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft|Qt::AlignVCenter);for(const int number:{0,5,6,7})table_->horizontalHeaderItem(number)->setTextAlignment(Qt::AlignRight|Qt::AlignVCenter);table_->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);table_->horizontalHeader()->setSectionResizeMode(2,QHeaderView::Stretch);table_->horizontalHeader()->setSectionResizeMode(3,QHeaderView::Stretch);table_->setSortingEnabled(true);table_->sortItems(0);pages_->addWidget(table_);
  connect(table_,&QTableWidget::currentCellChanged,this,[this](int row){if(filling_||row<0||!table_->item(row,0))return;map_->setSelectedPeer(table_->item(row,0)->data(Qt::DisplayRole).toLongLong());});
  connect(mapMode_,&QPushButton::clicked,this,[this]{showMap();});connect(tableMode_,&QPushButton::clicked,this,[this]{showTable();});
  showMap();presentLegend();presentDetail(-1);
  connect(refresh_,&QPushButton::clicked,this,[this]{asked_=true;refresh();});new LoadingOutline(refresh_,[this]{if(!busy_)asked_=false;return busy_&&(asked_||!haveSnapshot_)?QString("Reading peers\u2026"):QString{};});timer_.setInterval(2000);connect(&timer_,&QTimer::timeout,this,[this]{if(isVisible())refresh();});timer_.start();
 }
 void showMap(){pages_->setCurrentIndex(0);presentLegend();mapMode_->setChecked(true);setProperty("pgn_peers_mode","map");}
 void showTable(){pages_->setCurrentIndex(1);tableMode_->setChecked(true);setProperty("pgn_peers_mode","table");}
 // Ages are counted from this clock (seconds since 1970); tests set a fixed one.
 void setClock(std::function<qint64()> clock){clock_=std::move(clock);rebuildMap();}
 void refresh(){
  if(networkPlaces&&mapMode_->isChecked())presentLegend();
  if(busy_)return;busy_=true;refresh_->setEnabled(false);QPointer<WalletPeersView> weak(this);
  read_([weak](QJsonArray peers,QString error){
   if(!weak)return;
   // No Work list without a peer list: the two must describe the same moment.
   if(!weak->workRead_||!error.isEmpty()){weak->finishRead();weak->present(peers,error);return;}
   // The Work peers are read right after.
   weak->workRead_([weak,peers,error](QJsonArray work,QString workError){if(!weak)return;weak->finishRead();weak->presentWorkPeers(work,workError,false);weak->present(peers,error);});
  });
 }
 // getpgnworkpeers: the ids of the peers that negotiated Work. A list that cannot be read is dropped, not kept: Core may
 // have restarted and given the same ids to other peers. Until the next good list, roles follow the Work bytes sent.
 void presentWorkPeers(const QJsonArray& ids,QString error={},bool redraw=true){
  if(error.isEmpty()){
   QSet<qint64> work;
   if(ids.size()>256)error="Work peer list exceeds its display bound";
   for(const auto& value:ids){const auto id=value.toInteger(-1);if(!value.isDouble()||id<0||work.contains(id)){error="Invalid Work peer list";break;}work.insert(id);}
   if(error.isEmpty()){workPeers_=work;workKnown_=true;workError_.clear();}
  }
  if(!error.isEmpty()){workError_=error.left(240);workPeers_.clear();workKnown_=false;}
  setProperty("pgn_work_peers_stale",!workError_.isEmpty());
  if(redraw)rebuildMap();
 }
 void present(const QJsonArray& peers,QString error={}){
  QSet<qint64> ids;
  if(error.isEmpty()){
   if(peers.size()>256)error="Peer snapshot exceeds its display bound";
   for(const auto& value:peers){
    const auto p=value.toObject();const auto id=p.value("id").toInteger(-1);
    if(!value.isObject()||id<0||ids.contains(id)||!p.value("addr").isString()||p.value("addr").toString().size()>512||!p.value("subver").isString()||p.value("subver").toString().size()>512||!p.value("inbound").isBool()||p.value("conntime").toInteger(-1)<0||p.value("bytesrecv").toInteger(-1)<0||p.value("bytessent").toInteger(-1)<0){error="Invalid peer snapshot";break;}
    ids.insert(id);
   }
  }
  if(!error.isEmpty()){status_->setText("Refresh failed: "+NodePresence::plain(error).left(240)+(haveSnapshot_?" · Showing the previous snapshot":""));setProperty("pgn_peers_stale",true);return;}
  snapshot_=peers;
  const auto selected=table_->currentRow()>=0?table_->item(table_->currentRow(),0)->data(Qt::DisplayRole).toLongLong():map_->selectedPeer();
  filling_=true;table_->setSortingEnabled(false);table_->setRowCount(peers.size());
  for(int i=0;i<peers.size();++i){
   const auto p=peers[i].toObject();
   const auto put=[&](int col,QVariant value){auto* item=new QTableWidgetItem;item->setData(Qt::DisplayRole,value);item->setTextAlignment(col==0||(col>=5&&col<=7)?Qt::AlignRight|Qt::AlignVCenter:Qt::AlignLeft|Qt::AlignVCenter);table_->setItem(i,col,item);};
   put(0,p.value("id").toInteger());put(1,p.value("inbound").toBool()?"Inbound":"Outbound");put(2,p.value("addr").toString());put(3,p.value("subver").toString());put(4,QDateTime::fromSecsSinceEpoch(p.value("conntime").toInteger(),QTimeZone("UTC")).toString("yyyy-MM-dd HH:mm:ss"));
   const auto ping=p.value("pingtime");put(5,ping.isDouble()&&std::isfinite(ping.toDouble())&&ping.toDouble()>=0?QString("≈ %1 ms").arg(ping.toDouble()*1000,0,'f',1):QString("—"));const auto putTransfer=[&](int col,qint64 bytes){
    put(col,bytes);
    table_->item(i,col)->setToolTip(QString("%1 bytes").arg(bytes));
   };
   putTransfer(6,p.value("bytesrecv").toInteger());
   putTransfer(7,p.value("bytessent").toInteger());
   put(8,QString()); // The role, written with the map's (presentRoles).
  }
  table_->setSortingEnabled(true);
  // The selected peer stays selected; if it left, nothing is: the row it held now belongs to another peer.
  bool kept=false;for(int i=0;i<table_->rowCount();++i)if(table_->item(i,0)->data(Qt::DisplayRole).toLongLong()==selected){table_->setCurrentCell(i,0);table_->selectRow(i);kept=true;break;}
  if(!kept){table_->clearSelection();table_->setCurrentCell(-1,-1);}
  filling_=false;
  haveSnapshot_=true;const auto count=peers.size()==1?QString("1 connected peer"):QString("%1 connected peers").arg(peers.size());status_->setText(count+QString(" · Updated %1 UTC").arg(QDateTime::currentDateTimeUtc().toString("HH:mm:ss")));setProperty("pgn_peers_stale",false);setProperty("pgn_peer_count",peers.size());
  rebuildMap(true);map_->setSelectedPeer(selected);
 }
protected:
 void showEvent(QShowEvent* event)override{QWidget::showEvent(event);refresh();}
private:
 qint64 now()const{return clock_?clock_():QDateTime::currentSecsSinceEpoch();}
 void finishRead(){busy_=false;refresh_->setEnabled(true);}
 void rebuildMap(bool reading=false){
  facts_.clear();const auto work=workKnown_?&workPeers_:nullptr;
  for(const auto& value:snapshot_)facts_.push_back(peerFacts(value.toObject(),work));
  map_->setPeers(facts_,now(),reading);presentRoles();presentLegend();presentDetail(map_->focusedPeer());
 }
 void presentRoles(){
  const bool sorting=table_->isSortingEnabled(),filling=filling_;filling_=true;table_->setSortingEnabled(false);
  for(int i=0;i<table_->rowCount();++i){
   auto* id=table_->item(i,0);auto* cell=table_->item(i,8);if(!id||!cell)continue;
   const auto at=std::find_if(facts_.begin(),facts_.end(),[peer=id->data(Qt::DisplayRole).toLongLong()](const auto& f){return f.id==peer;});
   if(at==facts_.end())continue;
   cell->setText(peerRoleName(at->role));cell->setForeground(peerRoleColor(at->role));cell->setToolTip(peerRoleSentence(at->role));
  }
  table_->setSortingEnabled(sorting);filling_=filling;
 }
 void askCore(const QString& method,const QJsonArray& params,const QString& done){
  if(!act_)return;acts_->setEnabled(false);const QPointer<WalletPeersView> weak(this);
  act_(method,params,[weak,done](QJsonValue,QString error){
   if(!weak)return;weak->acts_->setEnabled(true);weak->acted_->setText(error.isEmpty()?done:
    // A late answer is not a refusal: the node may have done it, and the list read again below tells.
    error.contains("Core RPC read failed")?QString("The node answers late, so this may already be done. The list below tells once it is read again."):"Nothing changed: "+error.left(200));weak->acted_->show();
   if(error.isEmpty()){weak->map_->setSelectedPeer(-1);weak->selectRow(-1);} // in the table too, or the next reading chooses it again
   weak->readBlocked();weak->refresh();
  });
 }
 void readBlocked(){
  if(!act_)return;const QPointer<WalletPeersView> weak(this);
  act_("listbanned",{},[weak](QJsonValue value,QString error){
   if(!weak||!error.isEmpty())return;QStringList lines;
   for(const auto& row:value.toArray()){
    const auto subnet=row.toObject().value("address").toString();const auto until=row.toObject().value("banned_until").toInteger();
    if(!subnet.isEmpty())lines.append(QString("%1 until %2 &nbsp;<a href='%3' style='color:#69efc5'>Unblock</a>").arg(subnet.section('/',0,0).toHtmlEscaped(),localDateText(until),subnet.toHtmlEscaped()));
   }
   const auto more=lines.size()-6;auto text=lines.mid(0,6).join("<br>");if(more>0)text+=QString("<br>and %1 more").arg(more);
   weak->blocked_->setText(lines.isEmpty()?QString():"Refused by this node:<br>"+text);weak->blocked_->setVisible(!lines.isEmpty());
  });
 }
 // The buttons act on the peer kept by a click, never on the one the mouse happens to cross.
 void presentActs(const QString& address){
  shownPeer_=map_->selectedPeer();shownHost_=peerHost(address);const bool there=act_&&shownPeer_>=0&&map_->focusedPeer()==shownPeer_;
  acts_->setVisible(there);block_->setVisible(!shownHost_.isEmpty());if(there)acted_->hide();
 }
 void selectRow(qint64 id){
  if(id<0){table_->clearSelection();table_->setCurrentCell(-1,-1);return;}
  for(int i=0;i<table_->rowCount();++i)if(table_->item(i,0)->data(Qt::DisplayRole).toLongLong()==id){filling_=true;table_->setCurrentCell(i,0);table_->selectRow(i);filling_=false;return;}
 }
 void presentLegend(){
  QHash<int,int> counts;for(const auto& f:facts_)++counts[int(f.role)];
  QStringList roles;
  for(const auto role:AllPeerRoles){
   const int key=int(role);if(!counts.value(key)&&role!=PeerRole::FullNode&&role!=PeerRole::LightMiner)continue;
   const bool off=map_->hiddenRoles().contains(key);
   roles.append(QString("<a href='role:%1' style='color:%2;text-decoration:%3'>%4&nbsp;%5&nbsp;·&nbsp;%6</a>").arg(key)
    .arg(off?QStringLiteral("#4f686d"):peerRoleColor(role).name(),off?"line-through":"none",peerRoleGlyph(role),QString(peerRoleName(role)).replace(' ',"&nbsp;")).arg(counts.value(key)));
  }
  QStringList kinds;for(const auto& kind:PeerExchangeKindList)kinds.append(QString("<span style='color:%1'>▬</span>&nbsp;%2").arg(QString::fromLatin1(kind.color),QString::fromLatin1(kind.name).replace(' ',"&nbsp;")));
  const auto network=networkPlaces&&isVisible()&&pages_->currentIndex()==0?networkPlaces():QString();
  const auto scope=network.isEmpty()?QString():QStringLiteral("<br><span style='color:#ffc66b'>%1</span>").arg(network.toHtmlEscaped());
  legend_->setText(QStringLiteral("Direct connections to this computer &nbsp;·&nbsp; ")+roles.join(" &nbsp; ")+scope+"<br><span style='color:#7fa9ad'>Closer to this node: faster &nbsp;·&nbsp; ring around a peer: time connected, full at 24&nbsp;h &nbsp;·&nbsp; link: bytes exchanged, by kind</span><br>"+kinds.join(" &nbsp; "));
 }
 // A value never breaks between a number and its unit ("1 h 5 min", "41 ms", "2.3 MB").
 static QString row(const QString& key,const QString& value){
  static const QRegularExpression unit("(\\d) (?=(?:d|h|min|s|ms|B|kB|MB|GB|TB|UTC)\\b)");
  static const QRegularExpression span("\\b([dh]) (?=\\d)");
  auto text=value.toHtmlEscaped();text.replace(unit,"\\1&nbsp;").replace(span,"\\1&nbsp;").replace("Light Miner","Light&nbsp;Miner");
  return QString("<tr><td style='color:#9fc4c4;padding:2px 10px 2px 0;white-space:nowrap'>%1</td><td style='color:#e8fffb;padding:2px 0'>%2</td></tr>").arg(key.toHtmlEscaped(),text);
 }
 void presentDetail(qint64 id){
  const auto at=std::find_if(facts_.begin(),facts_.end(),[id](const auto& f){return f.id==id;});
  if(id<0||at==facts_.end()){presentSummary();presentActs({});return;}
  presentActs(at->address);
  const auto& f=*at;const auto t=now();
  detailTitle_->setText(QString("PEER #%1 · %2").arg(f.id).arg(f.inbound?"INBOUND":"OUTBOUND"));
  detailValue_->setText(peerRoleName(f.role));tintDetail(peerRoleColor(f.role).name());
  detailSentence_->setText(peerRoleSentence(f.role));
  QString rows=row("Direction",f.inbound?"Inbound: it connected to this node":"Outbound: this node connected to it")+row("Connection",peerConnectionText(f))
   +row("Address",f.network.isEmpty()?f.address:f.address+" · "+f.network)
   +row("Latency",f.pingMs?peerLatencyText(*f.pingMs)+(f.bestPingMs?" · best "+peerLatencyText(*f.bestPingMs):QString()):QString("Not measured yet"))
   +row("Connected",peerDurationText(t-f.connectedAt)+" · since "+utcDateText(f.connectedAt))
   +row("Horizon",peerHorizonText(f))+row("Client",peerClientText(f)+(f.protocol>0?QString(" · protocol %1").arg(f.protocol):QString()));
  if(f.role!=PeerRole::LightMiner){
   QString chain=f.commonBlock>=0?QString(f.reached()>f.commonBlock?"Announces block %1":"Has block %1").arg(f.reached()):QString("Common height unknown");
   if(f.syncing)chain+=" · syncing";
   rows+=row("Chain",chain);
  }
  rows+=row("Work",f.workNegotiated?QString(f.workKnown?"Negotiated":"Exchanged")+": tickets, audits, votes":(f.workKnown?"Not negotiated":"None sent"));
  rows+=row("Traffic",QString("↓ %1 received · ↑ %2 sent").arg(peerBytesText(f.received),peerBytesText(f.sent)));
  detailRows_->setText("<table cellspacing='0' cellpadding='0'>"+rows+"</table>");
  exchanges_->setBytes(f.receivedBy,f.sentBy);
  detailHint_->setText(map_->selectedPeer()==f.id?"Kept selected · click it again, or press Esc, for the summary":"Click to keep this peer · arrow keys go from peer to peer");
  setProperty("pgn_peers_detail",f.id);
 }
 // Setting a style again, even the same one, measures the whole page again: only when the colour changes.
 void tintDetail(const QString& color){
  const auto style=QString("QLabel{font:600 20px 'Segoe UI';color:%1;}").arg(color);if(detailValue_->styleSheet()!=style)detailValue_->setStyleSheet(style);
 }
 void presentSummary(){
  detailTitle_->setText("AROUND THIS NODE");
  detailValue_->setText(facts_.size()==1?QString("1 peer"):QString("%1 peers").arg(facts_.size()));tintDetail("#e8fffb");
  int inbound=0,inboundWork=0,light=0;QHash<int,int> roles;QMap<QString,int> clients;std::vector<double> pings;PeerExchangeBytes received{},sent{};
  for(const auto& f:facts_){
   inbound+=f.inbound;inboundWork+=f.inbound&&(f.workNegotiated||f.role==PeerRole::LightMiner);light+=f.role==PeerRole::LightMiner;++roles[int(f.role)];++clients[peerClientText(f)];
   if(f.pingMs)pings.push_back(*f.pingMs);
   for(size_t k=0;k<received.size();++k){received[k]+=f.receivedBy[k];sent[k]+=f.sentBy[k];}
  }
  detailSentence_->setText(facts_.empty()?QString("No peer is connected: this node waits for the network."):QString("%1 inbound · %2 outbound").arg(inbound).arg(int(facts_.size())-inbound));
  QStringList byRole;for(const auto role:AllPeerRoles)if(roles.value(int(role)))byRole.append(peerRoleCount(role,roles.value(int(role))));
  QString rows=row("Roles",byRole.isEmpty()?QString("—"):byRole.join(" · "));
  // The places are the protocol's own, as in the network index: 96 inbound Work places, 64 of them at most for
  // Light Miners.
  rows+=row("Work places",QString("%1 of 96 inbound in use, Light Miners included").arg(std::min(inboundWork,96)));
  rows+=row("Light Miners",QString("%1 connected · up to 64 on a fast node").arg(light));
  if(!pings.empty()){std::sort(pings.begin(),pings.end());const double median=pings.size()%2?pings[pings.size()/2]:(pings[pings.size()/2-1]+pings[pings.size()/2])/2;rows+=row("Latency",QString("median %1 · fastest %2").arg(peerLatencyText(median),peerLatencyText(pings.front())));}
  if(!facts_.empty()){
   const auto [newest,oldest]=std::minmax_element(facts_.begin(),facts_.end(),[](const auto& a,const auto& b){return a.connectedAt>b.connectedAt;});
   rows+=row("Connected",QString("longest %1 (#%2) · newest %3 (#%4)").arg(peerDurationText(now()-oldest->connectedAt)).arg(oldest->id).arg(peerDurationText(now()-newest->connectedAt)).arg(newest->id));
   const auto encrypted=std::count_if(facts_.begin(),facts_.end(),[](const auto& f){return f.transport=="v2";});
   rows+=row("Encryption",QString("%1 of %2 connections encrypted (v2)").arg(encrypted).arg(facts_.size()));
  }
  QStringList clientLines;for(auto it=clients.begin();it!=clients.end();++it)clientLines.append(QString("%1 × %2").arg(it.key(),QString::number(it.value())));
  if(!clientLines.isEmpty())rows+=row("Clients",clientLines.join("\n"));
  if(!workError_.isEmpty())rows+=row("Work peers","Not read: "+workError_+" · roles follow the Work bytes sent");
  detailRows_->setText("<table cellspacing='0' cellpadding='0'>"+rows.replace("\n","<br>")+"</table>");
  exchanges_->setBytes(received,sent);
  detailHint_->setText(facts_.empty()?QString():QString("Hover a peer for its details · click to keep it"));
  setProperty("pgn_peers_detail",-1);
 }
 Act act_;QWidget* acts_{};QPushButton *disconnect_{},*block_{};QLabel *acted_{},*blocked_{};qint64 shownPeer_{-1};QString shownHost_;
 Reader read_,workRead_;QTimer timer_;QLabel* status_{};QPushButton* refresh_{};QPushButton* mapMode_{};QPushButton* tableMode_{};QStackedWidget* pages_{};QTableWidget* table_{};
 PeerMapWidget* map_{};QLabel* legend_{};QFrame* detail_{};QLabel* detailTitle_{};QLabel* detailValue_{};QLabel* detailSentence_{};QLabel* detailRows_{};QLabel* detailHint_{};PeerExchangeBars* exchanges_{};
 QJsonArray snapshot_;std::vector<PeerFacts> facts_;QSet<qint64> workPeers_;QString workError_;std::function<qint64()> clock_;bool busy_{},asked_{},haveSnapshot_{},workKnown_{},filling_{};
};

// The Work peers through the Core's existing console call (getpgnworkpeers takes no parameter; no RPC is added).
template<class Runtime>
WalletPeersView::Reader consoleWorkPeerReader(QPointer<Runtime> runtime){
 return [runtime](auto done){
  if(!runtime){done({},"Core is unavailable");return;}
  runtime->consoleRequest("getpgnworkpeers","[]",false,[done](QByteArray raw,QString error){
   if(!error.isEmpty()){done({},error);return;}
   const auto result=QJsonDocument::fromJson(raw).object().value("result");
   if(!result.isArray()){done({},"Invalid Work peer list");return;}
   done(result.toArray(),{});
  });
 };
}
}
