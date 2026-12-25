#include "ui/wallet_peers_view.h"
#include "qt_offscreen_fixture.h"
#include <QApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QImage>
#include <QJsonDocument>
#include <QStackedWidget>
#include <iostream>
#include <stdexcept>
#include <vector>
static void require(bool value,const char* message){if(!value)throw std::runtime_error(message);}
static QJsonObject peer(qint64 id,bool inbound){return {{"id",id},{"addr",inbound?"[2001:db8::1]:48933":"192.0.2.5:48933"},{"subver","/PGN:1.0/"},{"inbound",inbound},{"conntime",qint64(1700000000)},{"bytesrecv",qint64(9007199254740993LL)},{"bytessent",qint64(512)},{"pingtime",.03215}};}
static QJsonObject core(qint64 id,bool inbound,double ping=.03){auto p=peer(id,inbound);p.insert("subver","/PGN-Core:2026.11.23.34/");p.insert("pingtime",ping);p.insert("bytesrecv",qint64(4000));p.insert("bytessent",qint64(3000));return p;}
static int tableRow(QTableWidget* table,qint64 id){for(int i=0;i<table->rowCount();++i)if(table->item(i,0)->data(Qt::DisplayRole).toLongLong()==id)return i;return -1;}
static QString plain(QLabel* label){return label->text().replace("&nbsp;"," ");}
static double distance(QPointF a,QPointF b){return std::hypot(a.x()-b.x(),a.y()-b.y());}
static void move(QWidget* widget,QPointF at){QMouseEvent event(QEvent::MouseMove,at,widget->mapToGlobal(at),Qt::NoButton,Qt::NoButton,Qt::NoModifier);QApplication::sendEvent(widget,&event);}
static void click(QWidget* widget,QPointF at){QMouseEvent event(QEvent::MouseButtonPress,at,widget->mapToGlobal(at),Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);QApplication::sendEvent(widget,&event);}

// Beta 137: roles, exchanges and the honest version line, from Core's own fields.
static void facts(){
 using namespace pgn::ui;
 const QSet<qint64> work{1,3};
 require(peerFacts(core(1,false),&work).role==PeerRole::FullNode,"A Work peer running PGN Core is not a full node");
 require(peerFacts(core(2,false),&work).role==PeerRole::BlocksOnly,"A Core peer without Work was given Work");
 auto light=peer(3,true);light.insert("subver","/PGN Light Miner:1/");const auto lightFacts=peerFacts(light,&work);
 require(lightFacts.role==PeerRole::LightMiner&&peerHorizonText(lightFacts)=="Light Miner, protocol 1","The Light Miner is not recognised by its user agent");
 auto feeler=core(4,false);feeler.insert("connection_type","feeler");require(peerFacts(feeler,&work).role==PeerRole::Probe,"A feeler was shown as a lasting peer");
 require(peerFacts(peer(5,false),nullptr).role==PeerRole::Other,"An unknown client was given a PGN role");
 auto sender=core(6,false);sender.insert("bytessent_per_msg",QJsonObject{{"pgnwork",100}});
 require(peerFacts(sender,nullptr).role==PeerRole::FullNode&&peerFacts(sender,&work).role==PeerRole::BlocksOnly,"Work bytes must decide only while the Work list is unread");
 const auto full=peerFacts(core(1,false),&work);
 require(peerClientText(full)=="PGN Core 2026.11.23.34"&&peerHorizonText(full).startsWith("Not announced"),"The client is misread, or a Horizon version was invented");
 auto mixed=core(7,false);
 mixed.insert("bytesrecv_per_msg",QJsonObject{{"*other*",500},{"block",300},{"inv",20},{"addrv2",10},{"ping",8},{"filterload",4},{"bogus",-5},{"headers","x"}});
 mixed.insert("bytessent_per_msg",QJsonObject{{"pgnsocial",40},{"pgnwork",60},{"getheaders",7}});
 const auto exchanged=peerFacts(mixed,nullptr);
 require(exchanged.receivedBy==PeerExchangeBytes{500,300,20,10,8,4}&&exchanged.sentBy==PeerExchangeBytes{100,7,0,0,0,0},"Exchanges are sorted into the wrong kinds");
 require(exchanged.workSent==60&&exchanged.role==PeerRole::FullNode,"Chat bytes were counted as Work");
 auto behind=core(9,false);behind.insert("synced_blocks",987);behind.insert("pgn_announced_height",1003);require(peerFacts(behind,nullptr).reached()==1003,"A peer that announces block 1003 is shown at block 987");
 auto noisy=core(8,false);noisy.insert("pingtime",-1);noisy.insert("minping","fast");noisy.insert("version","x");noisy.insert("synced_blocks",QJsonValue());
 const auto quiet=peerFacts(noisy,nullptr);require(!quiet.pingMs&&!quiet.bestPingMs&&quiet.protocol<0&&quiet.commonBlock<0,"Malformed optional fields were trusted");
 require(peerDurationText(59)=="59 s"&&peerDurationText(12*60)=="12 min"&&peerDurationText(3*3600+12*60)=="3 h 12 min"&&peerDurationText(2*86400+4*3600)=="2 d 4 h","Time connected is badly worded");
 require(peerLatencyText(2.44)=="2.4 ms"&&peerLatencyText(41.2)=="41 ms","Latency is badly rounded");
}

// Beta 137: the map, its detail, the legend and the table behind it.
static void map(){
 using namespace pgn::ui;
 std::function<void(QJsonArray,QString)> peersReply,workReply;int reads=0,workReads=0;
 auto* view=new WalletPeersView([&](auto done){++reads;peersReply=std::move(done);},[&](auto done){++workReads;workReply=std::move(done);});
 view->setClock([]{return qint64(1700003600);});view->resize(1200,640);view->show();
 auto* map=static_cast<PeerMapWidget*>(view->findChild<QWidget*>("pgn-peers-map"));auto* table=view->findChild<QTableWidget*>("pgn-wallet-peers");
 auto* title=view->findChild<QLabel*>("pgn-peers-detail-title");auto* rows=view->findChild<QLabel*>("pgn-peers-detail-rows");
 require(map&&table&&title&&rows&&view->property("pgn_peers_mode").toString()=="map","The map is not the first view of the peers");
 require(reads==1&&workReads==0&&peersReply,"Opening the page did not read the peers first");
 auto light=core(3,true,.08);light.insert("subver","/PGN Light Miner:1/");auto unmeasured=core(4,true);unmeasured.remove("pingtime");
 auto slow=core(2,false,.4);slow.insert("conntime",qint64(1700003600-3600));
 peersReply({core(1,false,.005),slow,light,unmeasured},{});
 require(workReads==1&&table->rowCount()==0,"The peers were shown before their Work list was read");
 workReply({1,3},{});
 require(table->rowCount()==4&&map->shownPeers()==4,"The map lost peers");
 const auto centre=map->mapCenter(),p1=map->peerCenter(1),p2=map->peerCenter(2),p3=map->peerCenter(3),p4=map->peerCenter(4);
 require(p1.x()>centre.x()&&p2.x()>centre.x()&&p3.x()<centre.x()&&p4.x()<centre.x(),"Outbound peers must be on the right, inbound on the left");
 require(distance(p1,centre)<distance(p2,centre)&&distance(p3,centre)<distance(p4,centre),"A faster peer is not closer, or an unmeasured one not outermost");
 require(table->item(tableRow(table,1),8)->text()=="Full node"&&table->item(tableRow(table,2),8)->text()=="Full node (blocks only)"&&table->item(tableRow(table,3),8)->text()=="Light Miner","The table's Role column disagrees with the map");
 require(title->text()=="AROUND THIS NODE"&&plain(rows).contains("1 of 96 inbound")&&plain(rows).contains("1 connected · up to 64 on a fast node")&&plain(rows).contains("longest 1 h 0 min")&&plain(rows).contains("0 of 4 connections encrypted"),"The summary misses the Work places of the network index");

 move(map,p2);
 require(view->property("pgn_peers_detail").toLongLong()==2&&title->text()=="PEER #2 · OUTBOUND","Hovering a peer did not describe it");
 require(rows->text().contains("1&nbsp;h&nbsp;0&nbsp;min"),"A duration can break across lines");
 require(plain(rows).contains("400 ms")&&plain(rows).contains("1 h 0 min")&&plain(rows).contains("Not announced")&&plain(rows).contains("Not negotiated"),"The hovered detail is incomplete");
 QEvent leave(QEvent::Leave);QApplication::sendEvent(map,&leave);
 require(view->property("pgn_peers_detail").toLongLong()==-1,"Leaving the map kept a stale peer");
 click(map,p3);
 require(map->selectedPeer()==3&&table->currentRow()==tableRow(table,3),"A click on the map did not select the table row");
 move(map,p1);require(view->property("pgn_peers_detail").toLongLong()==1,"Hovering did not take over from the selected peer");
 QApplication::sendEvent(map,&leave);require(view->property("pgn_peers_detail").toLongLong()==3,"Leaving a hovered peer did not return to the selected one");
 table->setCurrentCell(tableRow(table,1),0);require(map->selectedPeer()==1,"Selecting a row did not select the peer on the map");
 QKeyEvent next(QEvent::KeyPress,Qt::Key_Right,Qt::NoModifier);QApplication::sendEvent(map,&next);
 require(map->selectedPeer()!=1&&map->selectedPeer()>=0,"Arrow keys do not move from peer to peer");
 QKeyEvent escape(QEvent::KeyPress,Qt::Key_Escape,Qt::NoModifier);QApplication::sendEvent(map,&escape);require(map->selectedPeer()==-1,"Esc did not return to the summary");

 auto* legend=view->findChild<QLabel*>("pgn-peers-legend");
 require(legend&&legend->text().contains("Direct connections to this computer"),"Map counts must have local scope");
 int networkReads=0;
 view->networkPlaces=[&networkReads] {++networkReads;return QStringLiteral("Network · Light places used 10 / 36");};
 view->showTable();
 view->presentWorkPeers({1,3});
 require(networkReads==0,"A hidden map must not read the index");
 view->showMap();
 require(legend->text().contains("10 / 36")&&legend->text().contains("Direct connections to this computer")&&map->shownPeers()==4,"Remote places must never become map links");
 view->networkPlaces=[] {return QStringLiteral("Network · Light places unavailable");};
 view->showMap();
 require(!legend->text().contains("10 / 36")&&legend->text().contains("unavailable"),"The map kept stale network counts");
 emit legend->linkActivated(QString("role:%1").arg(int(PeerRole::LightMiner)));
 require(map->shownPeers()==3&&map->peerCenter(3).isNull()&&legend->text().contains("line-through"),"The legend did not hide the Light Miners");
 emit legend->linkActivated(QString("role:%1").arg(int(PeerRole::LightMiner)));require(map->shownPeers()==4,"The legend did not show them again");
 click(map,p3);require(map->selectedPeer()==3,"The Light Miner could not be selected");
 emit legend->linkActivated(QString("role:%1").arg(int(PeerRole::LightMiner)));
 require(map->selectedPeer()==-1&&view->property("pgn_peers_detail").toLongLong()==-1&&table->currentRow()==-1,"A peer hidden by the legend stayed selected");
 emit legend->linkActivated(QString("role:%1").arg(int(PeerRole::LightMiner)));
 click(map,p2);require(map->selectedPeer()==2&&table->currentRow()==tableRow(table,2),"Peer #2 could not be selected");
 view->present({core(1,false,.005),light,unmeasured});
 require(map->selectedPeer()==-1&&table->currentRow()==-1,"The selection slid to another peer when its own left");
 view->present({core(1,false,.005),light,unmeasured});require(map->selectedPeer()==-1&&table->currentRow()==-1,"A later refresh selected a peer nobody chose");
 view->present({core(1,false,.005),slow,light,unmeasured});

 // A Work list that cannot be read is dropped (Core may have restarted and reused the ids): roles follow the Work bytes.
 view->presentWorkPeers({-1});
 require(view->property("pgn_work_peers_stale").toBool()&&table->item(tableRow(table,1),8)->text()=="Full node (blocks only)","A Work list that could not be read was still applied");
 move(map,map->peerCenter(1));require(plain(rows).contains("None sent"),"The detail still relies on a dropped Work list");QApplication::sendEvent(map,&leave);
 view->presentWorkPeers({1,3});
 require(!view->property("pgn_work_peers_stale").toBool()&&table->item(tableRow(table,1),8)->text()=="Full node","A good Work list did not reach the table");
 const int before=workReads;view->refresh();peersReply({},"RPC disconnected");require(workReads==before,"Work peers were read without a peer list");
 auto sender=core(1,false,.005);sender.insert("bytessent_per_msg",QJsonObject{{"pgnwork",900}});
 view->refresh();peersReply({sender},{});workReply({},"RPC disconnected");
 require(table->rowCount()==1&&map->shownPeers()==1&&table->item(0,8)->text()=="Full node","A failed Work read did not fall back to the Work bytes");

 auto* tableMode=view->findChild<QPushButton*>("pgn-peers-mode-table");tableMode->click();
 require(view->property("pgn_peers_mode").toString()=="table"&&view->findChild<QStackedWidget*>("pgn-peers-pages")->currentWidget()==table,"The table is no longer reachable");
 view->showMap();

 // 256 peers, the Core's bound: drawn quickly, never lost.
 QJsonArray many;for(int i=0;i<256;++i){auto p=core(i,i%3==0,.001*(1+i%700));if(i%5==0)p.insert("subver","/PGN Light Miner:1/");many.append(p);}
 view->present(many);require(map->shownPeers()==256,"A full map dropped peers");
 QImage image(view->size(),QImage::Format_ARGB32);QElapsedTimer drawn;drawn.start();view->render(&image);
 require(drawn.elapsed()<10000,"A full map is too slow to draw");
 view->present({});require(map->shownPeers()==0&&title->text()=="AROUND THIS NODE","An empty snapshot left peers on the map");view->render(&image);
 view->refresh();delete view;peersReply({core(1,false)},{});
 // The view may go between the two answers.
 auto* late=new WalletPeersView([&](auto done){peersReply=std::move(done);},[&](auto done){workReply=std::move(done);});
 late->refresh();peersReply({core(1,false)},{});delete late;workReply({1},{});
}

// Beta 145: closing or refusing the connection of the peer one has clicked.
static void acts(){
 using namespace pgn::ui;
 require(WalletPeersView::peerHost("192.0.2.5:48933")=="192.0.2.5"&&WalletPeersView::peerHost("[2001:db8::1]:48933")=="2001:db8::1"&&WalletPeersView::peerHost("127.0.0.1:9000").isEmpty()&&WalletPeersView::peerHost("abc.onion:1").isEmpty(),"The host of a peer is misread");
 QJsonArray peers{core(1,false,.005),core(2,true,.02)};auto local=core(3,true);local.insert("addr","127.0.0.1:5000");peers.append(local);
 QStringList asked;QJsonArray banned;QString fail;
 auto* view=new WalletPeersView([&](auto done){done(peers,{});});view->resize(1200,640);view->show();
 auto* close=view->findChild<QPushButton*>("pgn-peers-disconnect");auto* block=view->findChild<QPushButton*>("pgn-peers-block");
 auto* acted=view->findChild<QLabel*>("pgn-peers-acted");auto* refused=view->findChild<QLabel*>("pgn-peers-blocked");auto* table=view->findChild<QTableWidget*>("pgn-wallet-peers");
 require(close&&block&&acted&&refused&&table&&!close->isVisible(),"A page that only shows offers to act");
 view->setAct([&](const QString& method,const QJsonArray& params,auto done){
  if(method=="listbanned")return done(banned,{});
  asked.append(method+QString::fromUtf8(QJsonDocument(params).toJson(QJsonDocument::Compact)));if(!fail.isEmpty())return done({},fail);
  if(method=="setban"){if(params[1]=="add")banned.append(QJsonObject{{"address",params[0].toString()+"/32"},{"banned_until",qint64(1900000000)}});else banned={};}
  done(QJsonValue::Null,{});});
 require(!close->isVisible(),"The buttons show before a peer is chosen");
 const auto choose=[&](qint64 id){table->setCurrentCell(tableRow(table,id),0);QApplication::processEvents();};
 choose(1);require(close->isVisible()&&block->isVisible(),"A chosen peer has no action");
 if(qEnvironmentVariableIsSet("PGN_PEERS_PICTURE"))view->grab().save(qEnvironmentVariable("PGN_PEERS_PICTURE")+"-chosen.png");
 choose(3);require(close->isVisible()&&!block->isVisible(),"This computer itself can be refused");
 choose(1);close->click();require(asked.last()=="disconnectnode[\"\",1]"&&acted->text().contains("#1 is disconnected")&&!close->isVisible(),"Disconnect did not close that peer");
 choose(1);block->click();require(asked.last()=="setban[\"192.0.2.5\",\"add\",86400]"&&refused->text().contains("192.0.2.5 until")&&refused->text().contains("Unblock"),"A refused address is not listed");
 if(qEnvironmentVariableIsSet("PGN_PEERS_PICTURE"))view->grab().save(qEnvironmentVariable("PGN_PEERS_PICTURE")+"-blocked.png");
 emit refused->linkActivated("192.0.2.5/32");require(asked.last()=="setban[\"192.0.2.5/32\",\"remove\"]"&&!refused->isVisible(),"Unblock left the address refused");
 fail="Node not found in connected nodes";choose(2);close->click();require(acted->text().startsWith("Nothing changed: Node not found"),"A refusal of Core is hidden");
 fail="Core RPC read failed (5): Operation canceled";choose(2);close->click();require(acted->text().contains("may already be done")&&!acted->text().contains("Core RPC"),"A late answer passes for a refusal");
 delete view;
}

int main(int argc,char** argv){
 if(!pgn::test::prepareOffscreen())return 2;QApplication app(argc,argv);
 std::function<void(QJsonArray,QString)> reply;int reads=0;
 auto* view=new pgn::ui::WalletPeersView([&](auto done){++reads;reply=std::move(done);});
 require(reads==0,"Hidden peer panel started polling");view->refresh();view->refresh();require(reads==1,"Overlapping peer reads were admitted");
 reply({peer(10,true),peer(2,false)},{});auto* table=view->findChild<QTableWidget*>("pgn-wallet-peers");auto* status=view->findChild<QLabel*>("pgn-peers-status");
 require(table->rowCount()==2&&table->item(0,0)->text()=="2","Peer IDs were sorted lexically");
 require(table->item(0,6)->text()=="9007199254740993","Byte counters lost integer precision");
 require(table->item(0,6)->toolTip()=="9007199254740993 bytes","Exact byte count is unavailable on hover");
 const auto* delegate=static_cast<const QStyledItemDelegate*>(table->itemDelegateForColumn(6));
 for(const auto& [count,suffix]:std::vector<std::pair<qint64,QString>>{
      {512," B"},{411869," kB"},{1000000," MB"},{3000000000LL," GB"}}){
  require(delegate->displayText(QVariant::fromValue(count),QLocale::c()).endsWith(suffix),
          "Adaptive transfer units used an incorrect scale");
 }
 auto low=peer(9,false);low.insert("bytesrecv",411869);
 auto high=peer(11,false);high.insert("bytesrecv",1000000);
 view->present({high,low});table->sortItems(6,Qt::AscendingOrder);
 require(table->item(0,0)->text()=="9","Peer transfers sorted by the formatted label");
 table->sortItems(0,Qt::AscendingOrder);view->present({peer(2,false),peer(10,true)});
 require(table->item(0,1)->text()=="Outbound"&&table->item(1,1)->text()=="Inbound"&&table->item(0,5)->text().startsWith("≈ "),"Connection direction or latency estimate is wrong");
 table->setCurrentCell(1,0);view->present({peer(2,false),peer(10,true)});require(table->item(table->currentRow(),0)->text()=="10","Refresh lost the selected peer identity");
 view->refresh();reply({},"RPC disconnected");require(table->rowCount()==2&&view->property("pgn_peers_stale").toBool()&&status->text().contains("previous snapshot"),"Read failure erased known peers or claimed freshness");
 view->present({peer(2,false),peer(2,true)});require(table->rowCount()==2&&view->property("pgn_peers_stale").toBool(),"Duplicate peer identities were accepted");
 auto invalid=peer(3,true);invalid.insert("bytessent",-1);view->present({invalid});require(table->rowCount()==2&&view->property("pgn_peers_stale").toBool(),"Invalid byte count replaced the snapshot");
 auto noPing=peer(3,false);noPing.remove("pingtime");view->present({noPing});require(table->rowCount()==1&&table->item(0,5)->text()=="—"&&!view->property("pgn_peers_stale").toBool(),"Missing latency was fabricated or stale state was retained");
 view->present({});require(table->rowCount()==0&&view->property("pgn_peer_count").toInt()==0&&status->text().startsWith("0 connected peers"),"A valid empty snapshot was confused with an error");
 if(argc==3){
  QFile file(QString::fromLocal8Bit(argv[1]));require(file.open(QIODevice::ReadOnly)&&file.size()<=262144,"Invalid bounded actual-peer fixture");QJsonParseError error;const auto actual=QJsonDocument::fromJson(file.readAll(),&error);require(error.error==QJsonParseError::NoError&&actual.isArray(),"Actual peer RPC did not return an array");
  view->present(actual.array());require(!view->property("pgn_peers_stale").toBool()&&table->rowCount()==actual.array().size(),"Actual Core peers were rejected by the display");view->resize(1366,440);QImage image(view->size(),QImage::Format_ARGB32);image.fill(Qt::transparent);view->render(&image);require(image.save(QString::fromLocal8Bit(argv[2])),"Actual peer rendering was not saved");
 }
 view->refresh();delete view;reply({peer(9,false)},{});
 facts();map();acts();
 std::cout<<"PASS: peer sorting, exact byte counters, direction, selection, stale/error recovery, empty state, no overlapping reads, safe late reply; "
            "roles, exchanges, honest versions, map sides and distances, hover and kept detail, map-table selection, legend switches, Work list recovery, 256 peers\n";
}
