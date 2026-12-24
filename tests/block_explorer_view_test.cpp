#include "ui/block_explorer_view.h"
#include <QImage>
#include <QDir>
#include <QSplitter>
#include <QSet>
#include <iostream>
#include <stdexcept>
using namespace pgn::ui;
static void require(bool okay,const char* why){if(!okay)throw std::runtime_error(why);}
static QJsonObject rawBlock(int height,const QString& hash){return {{"hash",hash},{"height",height},{"confirmations",2},{"time",1700000000+height},{"proof_type","coordination"},{"previousblockhash",QString(64,'d')},{"nextblockhash",QString(64,'e')},{"tx",QJsonArray{QJsonObject{{"txid",QString(64,'f')},{"size",120},{"weight",480},{"vout",QJsonArray{QJsonObject{{"n",0},{"value",0},{"scriptPubKey",QJsonObject{{"asm","OP_RETURN 50474e2d5245504f5254"},{"hex","6a"}}}}}}}}}};}
static QJsonObject block(int height,const QString& hash){
 const auto value=rawBlock(height,hash);const QJsonObject envelope{{"id","currency-fixture"},{"result",value}};
 const auto exact=pgn::wallet::annotateExactRpcMoney(QJsonDocument(envelope).toJson(QJsonDocument::Compact),"currency-fixture","getblock",value);
 require(exact.error.isEmpty(),"Exact monetary fixture annotation failed");return exact.value.toObject();
}
static QJsonObject txFixture(const QString& id,const QString& hash){
 auto tx=rawBlock(100,hash).value("tx").toArray().first().toObject();tx["txid"]=id;tx["blockhash"]=hash;tx["confirmations"]=2;tx["vsize"]=120;tx["version"]=2;tx["locktime"]=0;tx["vin"]=QJsonArray{QJsonObject{{"txid",QString(64,'c')},{"vout",1}}};
 const auto exact=pgn::wallet::annotateExactRpcMoney(QJsonDocument(QJsonObject{{"id","tx-fixture"},{"result",tx}}).toJson(QJsonDocument::Compact),"tx-fixture","getrawtransaction",tx);
 require(exact.error.isEmpty(),"Transaction fixture lost exact money");return exact.value.toObject();
}
static QJsonObject page(int height,const QString& hash){auto row=block(height,hash);row["nTx"]=1;return {{"height",height},{"tip_height",height},{"bestblockhash",hash},{"gold_blocks",0},{"minted_atomic","1710000000000"},{"observed_utc","fixture"},{"blocks",QJsonArray{row}}};}
static QJsonObject projectionBlock(const QString& hash,int offset){
 auto value=block(100,hash);QJsonArray txs;
 for(int i=offset;i<std::min(offset+25,51);++i)txs.append(QJsonObject{{"txid",QString::number(i+1,16).rightJustified(64,'0')},{"size",500000},{"weight",2000000},{"vin_total",2},{"vout_total",53},{"output_atomic","0"}});
 value["schema"]="pgn-explorer-view-1";value["kind"]="block";value["tx_total"]=51;value["nTx"]=51;value["tx_offset"]=offset;value["tx_limit"]=25;value["coinbase_output_atomic"]="0";value["tx"]=txs;return value;
}
static QJsonObject projectionTx(const QString& id,const QString& hash,int offset){
 auto value=txFixture(id,hash);QJsonArray inputs,outputs;
 for(int n=offset;n<std::min(offset+25,2);++n)inputs.append(QJsonObject{{"n",n},{"txid",QString(64,'c')},{"vout",n}});
 for(int n=offset;n<std::min(offset+25,53);++n)outputs.append(QJsonObject{{"n",n},{"value",0},{"scriptPubKey",QJsonObject{{"bytes",500000},{"hex_preview",QString(192,'0')},{"truncated",true}}}});
 value["schema"]="pgn-explorer-view-1";value["kind"]="transaction";value["vin_total"]=2;value["vout_total"]=53;value["io_offset"]=offset;value["io_limit"]=25;value["output_atomic"]="0";value["vin"]=inputs;value["vout"]=outputs;
 // Remove the earlier fixture's exact sidecars, then annotate the real page envelope.
 value.remove("_pgn_atomic");const auto decoded=pgn::wallet::annotateExactRpcMoney(QJsonDocument(QJsonObject{{"id","page-fixture"},{"result",value}}).toJson(QJsonDocument::Compact),"page-fixture","getpgnexplorerview",value);
 require(decoded.error.isEmpty(),"Projection page exact annotation failed");return decoded.value.toObject();
}
// The scenes have no meta-object of their own: Qt finds them as widgets.
static BlockLifeView* sceneOf(QWidget& page,const char* name){return static_cast<BlockLifeView*>(page.findChild<QWidget*>(name));}
int main(int argc,char** argv){QApplication app(argc,argv);QFont font("Segoe UI");font.setPixelSize(13);app.setFont(font);QPalette palette;palette.setColor(QPalette::Window,QColor("#020e14"));palette.setColor(QPalette::WindowText,QColor("#d9f3f4"));palette.setColor(QPalette::Base,QColor("#051b23"));palette.setColor(QPalette::Text,QColor("#d9f3f4"));palette.setColor(QPalette::PlaceholderText,QColor("#88bbc6"));palette.setColor(QPalette::Button,QColor("#0d323a"));palette.setColor(QPalette::ButtonText,QColor("#d9f3f4"));palette.setColor(QPalette::Highlight,QColor("#245f68"));palette.setColor(QPalette::HighlightedText,Qt::white);app.setPalette(palette);std::vector<BlockExplorerServices::Reply> details,pages,txReplies;std::vector<int> heights;QStringList txids,txBlocks;
 BlockExplorerServices services{[&](QString,auto done){details.push_back(std::move(done));},[&](int height,auto done){heights.push_back(height);details.push_back(std::move(done));},[&](int height,auto done){heights.push_back(height);pages.push_back(std::move(done));},[&](QString id,QString hash,auto done){txids.push_back(id);txBlocks.push_back(hash);txReplies.push_back(std::move(done));}};
 auto* view=new BlockExplorerView(services);view->resize(1380,900);view->show();app.processEvents();const QString a(64,'a'),b(64,'b');view->presentSnapshot(page(100,a));require(details.size()==1,"First verified page did not open a block");details.back()(block(100,a),{});
 view->inspectHash(a);auto old=details.back();view->inspectHash(b);auto latest=details.back();latest(block(101,b),{});old(block(100,a),{});require(view->property("pgn_explorer_selected_block").toJsonObject().value("hash")==b,"Late block request overwrote newer user selection");
 view->presentSnapshot(page(101,b));auto* table=view->findChild<QTableWidget*>("pgn-native-network-blocks");require(table&&table->rowCount()==1&&table->selectionModel()->selectedRows().size()==1,"Selected block was not visibly retained");auto* same=table->item(0,0);for(int i=0;i<25;++i)view->presentSnapshot(page(101,b));require(table->item(0,0)==same&&table->selectionModel()->selectedRows().size()==1,"Unchanged refresh rebuilt cells or lost selection");
 require(view->findChild<QLabel*>("pgn-explorer-issued")->text()=="171 PGN","Issued amount formatted incorrectly");require(explorerAtomicAmount("999999999999999999")=="99999999.9999999999 PGN","Large integer amount lost precision");require(explorerAtomicAmount("1e20")=="—","Noncanonical amount accepted");require(explorerAtomicAmount("1000000000000000001")=="—","Above-supply amount accepted");
 require(explorerAtomicAmount("999999999999999999","tPGN")=="99999999.9999999999 tPGN","Testnet large amount changed its exact value");
 for(const auto& chain:QStringList{"main","test","regtest","unknown"}){
  const QString unit=chain=="main"?"PGN":chain=="unknown"?QString{}:"tPGN";
  BlockExplorerServices immediate{[&](QString hash,auto done){done(block(100,hash),{});},[&](int height,auto done){done(block(height,a),{});},[&](int height,auto done){done(page(height,a),{});}};
  BlockExplorerView network(immediate,nullptr,chain);network.resize(1100,760);network.presentSnapshot(page(100,a));app.processEvents();
  require(network.findChild<QLabel*>("pgn-explorer-issued")->text()==(unit.isEmpty()?QString("—"):QString("171 ")+unit),"Explorer issued denomination differs from its network");
  const auto overview=network.findChild<QTreeWidget*>("pgn-explorer-overview")->findItems("Coinbase outputs",Qt::MatchExactly);
  require(overview.size()==1&&overview.first()->text(1)==(unit.isEmpty()?QString("—"):QString("0.0000000000 ")+unit),"Coinbase output has wrong denomination");
  auto* tx=network.findChild<QTableWidget*>("pgn-explorer-transactions");
  require(tx->horizontalHeaderItem(3)->text()=="Output · "+(unit.isEmpty()?QString("—"):unit),"Transaction output header has wrong denomination");
  const auto outputs=network.findChild<QTreeWidget*>("pgn-explorer-outputs")->findItems("Output 0",Qt::MatchExactly);
  require(outputs.size()==1&&outputs.first()->text(1)==(unit.isEmpty()?QString("—"):QString("0.0000000000 ")+unit),"Transaction detail output has wrong denomination");
  require(network.property("pgn_explorer_selected_block").toJsonObject()==block(100,a),"Currency presentation changed native block values");
  if(argc>1&&chain=="test"){network.resize(820,760);network.show();app.processEvents();network.grab().save(QString::fromLocal8Bit(argv[1])+"/explorer-testnet-820.png");}
 }
 view->inspect("42");require(heights.back()==42,"Height search did not use the height lookup");details.back()({},"Unavailable");require(view->property("pgn_explorer_selected_block").toJsonObject().value("hash")==b,"Failed query erased last valid details");
 view->findChild<QPushButton*>("pgn-explorer-latest")->click();auto olderPage=pages.back();view->findChild<QPushButton*>("pgn-explorer-latest")->click();auto newestPage=pages.back();newestPage(page(103,b),{});olderPage(page(50,a),{});require(table->item(0,0)->text()=="103","Late page replaced current page");
 auto two=page(103,b);auto rows=two.value("blocks").toArray();auto bottom=block(92,a);bottom["nTx"]=1;rows.append(bottom);two["blocks"]=rows;view->presentSnapshot(two);view->findChild<QPushButton*>("pgn-explorer-older")->click();require(heights.back()==91,"Paging skipped unseen blocks after a short latest page");
 auto pendingPage=pages.back();pendingPage(two,{});
 for(const QSize size:{QSize(820,700),QSize(1380,900),QSize(1920,1080)}){view->resize(size);app.processEvents();auto* split=view->findChild<QSplitter*>();require(split&&split->orientation()==(size.width()<960?Qt::Vertical:Qt::Horizontal),"Explorer did not adapt to compact window");require(split->geometry().bottom()<=view->height(),"Explorer exceeded window height");require(table->horizontalScrollBar()->maximum()==0,"Block list clipped its columns horizontally");if(argc>1){QDir().mkpath(QString::fromLocal8Bit(argv[1]));QImage frame(view->size(),QImage::Format_ARGB32);view->render(&frame);require(frame.save(QString::fromLocal8Bit(argv[1])+QString("/explorer-%1.png").arg(size.width())),"Fixture screenshot failed");}}
 // A hash search falls back only on a native missing-block response.
 const auto txid=QString(64,'f');view->inspect(txid);const auto beforeTx=txReplies.size();details.back()({},"Core RPC error (-5): Block not found");
 require(txReplies.size()==beforeTx+1&&txids.back()==txid&&txBlocks.back().isEmpty(),"Universal hash search did not find a transaction through native fallback");
 txReplies.back()(txFixture(txid,a),{});require(view->property("pgn_explorer_selected_transaction").toJsonObject().value("txid")==txid&&view->property("pgn_explorer_selected_block").toJsonObject().isEmpty(),"Transaction selection retained stale block identity");
 auto* overview=view->findChild<QTreeWidget*>("pgn-explorer-overview");const auto amount=overview->findItems("Total outputs",Qt::MatchExactly);require(amount.size()==1&&amount[0]->text(1)=="0.0000000000 PGN","Transaction summary lost exact amount or network unit");
 auto* outputs=view->findChild<QTreeWidget*>("pgn-explorer-outputs");const auto input=outputs->findItems("Input 0",Qt::MatchExactly);require(input.size()==1&&input[0]->data(0,Qt::UserRole).toString()==QString(64,'c'),"Input transaction link missing");
 const auto txCalls=txReplies.size();view->presentSnapshot(page(105,b));require(txReplies.size()==txCalls&&view->property("pgn_explorer_selected_transaction").toJsonObject().value("txid")==txid&&view->findChild<QLabel*>("pgn-explorer-status")->text().startsWith("Native transaction"),"Chain refresh replaced the selected transaction");
 if(argc>1){view->resize(1380,900);app.processEvents();view->grab().save(QString::fromLocal8Bit(argv[1])+"/transaction-1380.png");view->resize(820,760);app.processEvents();view->grab().save(QString::fromLocal8Bit(argv[1])+"/transaction-820.png");}
 const auto blockLink=overview->findItems("Block hash",Qt::MatchExactly);require(blockLink.size()==1&&blockLink[0]->data(0,Qt::UserRole).toString()==a,"Transaction block navigation link missing");
 overview->itemDoubleClicked(blockLink[0],1);details.back()(block(100,a),{});require(view->property("pgn_explorer_selected_transaction").toJsonObject().isEmpty()&&view->property("pgn_explorer_selected_block").toJsonObject().value("hash")==a,"Block navigation did not exit transaction mode");
 view->inspect(txid);auto obsoleteBlock=details.back();view->inspectHash(b);details.back()(block(101,b),{});const auto ignoredCount=txReplies.size();obsoleteBlock({},"Core RPC error (-5): Block not found");require(txReplies.size()==ignoredCount,"Superseded block query started a stale transaction request");
 view->inspectTransaction(txid,a);auto obsoleteTx=txReplies.back();require(txBlocks.back()==a,"Explicit transaction block anchor lost");view->inspectHash(b);details.back()(block(101,b),{});obsoleteTx(txFixture(txid,a),{});require(view->property("pgn_explorer_selected_block").toJsonObject().value("hash")==b&&view->property("pgn_explorer_selected_transaction").toJsonObject().isEmpty(),"Late transaction overwrote newer block selection");
 view->inspect(txid);auto cancelled=details.back();view->inspect("invalid");const auto cancelCount=txReplies.size();cancelled({},"Core RPC error (-5): Block not found");require(txReplies.size()==cancelCount,"Invalid new query did not invalidate old pending query");
{ // A miner is cut once at most, and the name first of all is whole; its line in the life of a block never loses a number.
  QFont small("Segoe UI");small.setPixelSize(13);const QFontMetrics font(small);const QString name="Rob44444uk 10df31f4",address="tpgn1q0f72mhnxda6sm8tw96df3g90laap0d0spga63j",text=QStringLiteral("★ ")+name+QStringLiteral(" · ")+address+QStringLiteral("  · You");
  const auto cuts=[](const QString& line){return line.count(QStringLiteral("…"))+line.count("...");};int both=0,alone=0;
  for(int room=font.horizontalAdvance(QStringLiteral("★ ")+name+QStringLiteral("  · You"));room<=font.horizontalAdvance(text)+5;++room){const auto line=explorerMinerLine(font,text,name,room);
   require(line.contains(name)&&line.endsWith("You")&&cuts(line)<=1&&font.horizontalAdvance(line)<=room,"a miner's name is cut, or cut twice");both+=cuts(line)==1;alone+=!line.contains("tpgn");}
  require(both&&alone&&explorerMinerLine(font,text,name,9999)==text,"the room there is is not used");require(cuts(explorerMinerLine(font,address,{},120))==1,"an address alone");
  const QString old=QStringLiteral("Rob 10df31f4…AMQE");for(int room=60;room<500;room+=7)require(cuts(explorerMinerLine(font,old+QStringLiteral(" · ")+address,old,room))<=1,"a name that already holds a cut gets a second one");
  {const QString twin=QStringLiteral("Rob44444uk 10df31f4…c46dbf");const auto line=explorerMinerLine(font,twin,twin,font.horizontalAdvance(QStringLiteral("Rob44444uk …6dbf"))+1);
   require(line==QStringLiteral("Rob44444uk …6dbf"),"a name shared by two miners is cut inside the name");require(explorerMinerLine(font,twin,twin,font.horizontalAdvance(QStringLiteral("Rob44444uk")))==QStringLiteral("Rob44444uk"),"the name alone");}
  require(explorerOwnName(QStringLiteral("Team Alpha..."))=="Team Alpha..."&&explorerOwnName(QStringLiteral("Le cafe..."))=="Le cafe..."&&explorerOwnName(QStringLiteral("Rob44444uk 10df31f4…c46dbf"))=="Rob44444uk"&&explorerOwnName(QStringLiteral("Rob · 10df31f4...c46dbf"))=="Rob"&&explorerOwnName(QStringLiteral("Big Ben"))=="Big Ben"&&explorerOwnName(QStringLiteral("wait… what"))==QStringLiteral("wait… what"),"beside its address, a name keeps a piece of key");
  {MeritScale scale;scale.resize(320,74);scale.present(std::nan(""),27.775,31.);QPixmap image(scale.size());scale.render(&image);scale.climb();require(!scale.moving()&&!scale.accessibleName().contains("Difficulty")&&scale.accessibleName().contains("27.775"),"a difficulty nobody knows yet is shown");}
  if(argc>1){QWidget board;auto* column=new QVBoxLayout(&board);for(const int width:{190,280,340,520}){auto* list=new ExplorerTable("fit",{"Miner"});list->setFixedSize(width,62);list->horizontalHeader()->setSectionResizeMode(0,QHeaderView::Stretch);list->setRowCount(1);list->setItemDelegateForColumn(0,new ExplorerMinerDelegate(list));auto* it=list->cell(0,0,name+QStringLiteral(" · ")+address);it->setData(ExplorerMinerRole,"s");it->setData(ExplorerNameRole,name);column->addWidget(list);}
   board.setStyleSheet("QTableWidget::item{padding:4px;}");board.show();app.processEvents();board.grab().save(QString::fromLocal8Bit(argv[1])+"/miner-names.png");
   BlockLifeView scene;scene.name=[&](const QString&){return name;};BlockLife life;life.hash="aa";life.height=9;life.finder="aa";for(int n=0;n<12;++n){decltype(life.tickets)::value_type one;one.number=QString::number(n+1);one.owner="aa";for(int slot=0;slot<4;++slot)one.auditors.append("aa");life.tickets.append(one);}scene.resize(700,260);scene.show();scene.present(life,false);app.processEvents();scene.grab().save(QString::fromLocal8Bit(argv[1])+"/life-card.png");}
  for(const int audits:{0,1,9,40,1000})for(const int tickets:{0,1,12,100})for(int room=108;room<320;room+=9){QStringList said;if(tickets)said<<QString("%1 tickets").arg(tickets);if(audits)said<<QString("%1 audits").arg(audits);
   QFont drawn("Segoe UI");drawn.setPixelSize(12);const auto line=BlockLifeView::laneLine(drawn,said,true,room);require(QFontMetrics(drawn).horizontalAdvance(line)<=room&&line.contains(said.join(QStringLiteral(" · ")))&&!line.contains(QStringLiteral("…")),"the line of the Gold's finder is cut");}
 }
 { // While the node reads the chain, the page nobody touched follows the newest block; a block the reader opened stays.
  qint64 clock=1000;const auto hashOf=[](int height){return QString::number(height,16).rightJustified(64,'0');};std::vector<std::pair<QString,std::function<void(QJsonObject,QString)>>> asked;
  BlockExplorerServices late{[&](QString hash,auto done){asked.push_back({hash,std::move(done)});},[&](int,auto done){asked.push_back({"height",std::move(done)});},[](int,auto){}};
  BlockExplorerView reader(late);reader.clock=[&]{return clock;};reader.resize(1380,900);reader.show();
  const auto comes=[&](int height){auto value=page(height,hashOf(height));auto rows=value.value("blocks").toArray();for(int below=height-1;below>height-12&&below>0;--below){auto row=block(below,hashOf(below));row["nTx"]=1;rows.append(row);}value["blocks"]=rows;reader.presentSnapshot(value);};
  const auto answer=[&]{const auto last=asked.back();bool ok=false;last.second(block(last.first.toInt(&ok,16),last.first),{});};
  const auto shown=[&]{return reader.property("pgn_explorer_selected_block").toJsonObject().value("height").toInt();};
  comes(20);answer();require(shown()==20,"The first block of the page did not open");
  clock+=4000;comes(300);comes(320);require(asked.back().first==hashOf(300),"A block still being opened was dropped for another");answer();clock+=4000;comes(946);answer();require(shown()==946,"The page stayed on an old block while the chain was read");
  auto* list=reader.findChild<QTableWidget*>("pgn-native-network-blocks");require(list->item(0,0)->text()=="946"&&list->selectionModel()->selectedRows().size()==1&&list->selectionModel()->selectedRows().front().row()==0,"The newest block is not the one selected");
  reader.presentSnapshot({},"Core RPC read failed (5): Operation canceled");auto* said=reader.findChild<QLabel*>("pgn-explorer-status");require(!said->text().contains("RPC")&&!said->styleSheet().contains("#ffad4a"),"A read ended by Horizon is shown as a fault");
  NodePresence::reading=980;reader.presentSnapshot({},"Core RPC read failed (5): Operation canceled");require(said->text().contains("still reading the chain")&&said->text().contains("980"),"The height reached is not said");
  if(argc>1){app.processEvents();reader.grab().save(QString::fromLocal8Bit(argv[1])+"/explorer-reading.png");}NodePresence::reading=-1;
  clock+=90000;comes(994);answer();require(shown()==994,"The last blocks of the reading were not followed");
  clock+=80000;comes(995);if(asked.back().first==hashOf(995))answer();clock+=80000;const auto calls=asked.size();comes(996);require(asked.size()==calls,"A block found later moved the page");
  reader.inspectHash(hashOf(900));answer();clock+=1000;comes(1100);clock+=1000;comes(1200);require(shown()==900&&asked.back().first==hashOf(900),"A block the reader opened was taken away");
 }
 view->inspect(txid);const auto noFallback=txReplies.size();details.back()({},"Core connection changed");require(txReplies.size()==noFallback,"Transport/epoch failure was misclassified as missing block");
 view->inspectTransaction(txid);txReplies.back()({},"Historical transaction lookup needs the Core transaction index");require(view->findChild<QLabel*>("pgn-explorer-status")->text().contains("transaction index")&&view->property("pgn_explorer_selected_block").toJsonObject().value("hash")==b,"Missing index erased last valid detail or hid the error");
 view->inspectTransaction(txid);auto destroyedTx=txReplies.back();view->inspectHash(a);auto afterDestruction=details.back();delete view;app.processEvents();afterDestruction(block(100,a),{});destroyedTx(txFixture(txid,a),{});

 // Native bounded pages stay readable and preserve every transaction/output row.
 bool defer=false;std::vector<BlockExplorerServices::Reply> deferred;
 BlockExplorerServices projected{
  [&](QString hash,auto done){done(projectionBlock(hash,0),{});},
  [&](int,auto done){done(projectionBlock(a,0),{});},
  [&](int,auto done){done(page(100,a),{});},
  [&](QString id,QString hash,auto done){done(projectionTx(id,hash,0),{});},
  [&](QString hash,int offset,auto done){if(defer)deferred.push_back([hash,offset,done](QJsonObject,QString){done(projectionBlock(hash,offset),{});});else done(projectionBlock(hash,offset),{});},
  [&](QString id,QString hash,int offset,auto done){done(projectionTx(id,hash,offset),{});}};
 BlockExplorerView bounded(projected,nullptr,"test");bounded.resize(820,760);bounded.show();bounded.presentSnapshot(page(100,a));
 auto* txTable=bounded.findChild<QTableWidget*>("pgn-explorer-transactions");auto* pageNext=bounded.findChild<QPushButton*>("pgn-explorer-detail-page-next");auto* pagePrevious=bounded.findChild<QPushButton*>("pgn-explorer-detail-page-previous");
 require(txTable->rowCount()==25&&pageNext->isEnabled()&&!pagePrevious->isEnabled(),"Bounded block page did not expose navigation");QStringList allIDs;
 for(int offset:{0,25,50}){require(bounded.property("pgn_explorer_selected_block").toJsonObject().value("tx_offset")==offset,"Block page offset changed");for(int row=0;row<txTable->rowCount();++row){require(txTable->item(row,0)->text()==QString::number(offset+row),"Block transaction index reset across pages");allIDs.push_back(txTable->item(row,1)->text());}if(offset<50)pageNext->click();}
 require(allIDs.size()==51&&QSet<QString>(allIDs.begin(),allIDs.end()).size()==51&&!pageNext->isEnabled(),"Block pagination lost or duplicated transactions");pagePrevious->click();require(txTable->item(0,0)->text()=="25","Previous block transaction page skipped rows");
 auto* tabs=bounded.findChild<QTabWidget*>("pgn-explorer-detail-tabs");tabs->setCurrentIndex(1);
 txTable->cellClicked(0,0);require(!bounded.property("pgn_explorer_selected_transaction").toJsonObject().isEmpty(),"Projected block transaction row did not open anchored transaction details");
 // Alex 21 Dec 2026: a transaction row clicked in Transactions fills the lower part there; it never jumps to Overview.
 require(tabs->currentIndex()==1,"A transaction row clicked in Transactions jumped to Overview");
 {bool sized=false;for(auto* l:bounded.findChildren<QLabel*>())sized|=l->text()=="120 bytes"&&l->toolTip()=="120 bytes";require(sized,"Transaction size card lost its bytes");
  const auto kb=QLocale(QLocale::English).formattedDataSize(140122,1,QLocale::DataSizeSIFormat),mb=QLocale(QLocale::English).formattedDataSize(1840122,1,QLocale::DataSizeSIFormat);std::printf("size cards: %s, %s\n",qPrintable(kb),qPrintable(mb));require(kb=="140.1 kB"&&mb=="1.8 MB","Size cards do not read in kB and MB");}
 if(argc>1){auto* list=bounded.findChild<QTableWidget*>("pgn-native-network-blocks");list->grab().save(QString(argv[1])+"/explorer-blocks.png");}
 if(argc>1){txTable->setFocus();txTable->setCurrentCell(0,1);txTable->selectRow(0);QApplication::processEvents();txTable->grab().save(QString(argv[1])+"/explorer-transaction-row.png");}
 tabs->setCurrentIndex(1);pageNext->click();require(bounded.property("pgn_explorer_selected_transaction").toJsonObject().value("io_offset")==25&&tabs->currentIndex()==1,"Input/output page navigation reset the user's tab");
 auto* outTree=bounded.findChild<QTreeWidget*>("pgn-explorer-outputs");require(outTree->findItems("Output 25",Qt::MatchExactly).size()==1&&outTree->findItems("Output 49",Qt::MatchExactly).size()==1,"Output page indices were relabeled");
 const auto previews=outTree->findItems("Script preview",Qt::MatchStartsWith|Qt::MatchRecursive);require(previews.size()==25&&previews[0]->text(0).contains("500000")&&previews[0]->text(1).endsWith("…")&&previews[0]->text(1).size()==193,"Long script preview was unbounded or silently presented as complete");
 const auto exactTotal=bounded.findChild<QTreeWidget*>("pgn-explorer-overview")->findItems("Total outputs",Qt::MatchExactly);require(exactTotal.size()==1&&exactTotal[0]->text(1)=="0.0000000000 tPGN","Projected transaction total lost testnet denomination");
 if(argc>1){for(int width:{820,1380}){bounded.resize(width,760);app.processEvents();bounded.grab().save(QString::fromLocal8Bit(argv[1])+QString("/bounded-transaction-%1.png").arg(width));}}
 pageNext->click();require(outTree->findItems("Output 52",Qt::MatchExactly).size()==1&&!pageNext->isEnabled(),"Final output page is incomplete or skips its end");
 bounded.inspectHash(a);defer=true;pageNext->click();require(!deferred.empty(),"Deferred block page fixture did not start");bounded.inspectHash(b);deferred.back()({},{});require(bounded.property("pgn_explorer_selected_block").toJsonObject().value("hash")==b,"Late transaction-page response overwrote newer block selection");
 // Gold is a subset of non-genesis blocks; coordination must not be the total height.
 { // Alex 20 Dec 2026: the first page is full at once, and stays full when a block arrives.
  const auto linked=[](int top,int count){const auto name=[](int h){return QString::number(h,16).rightJustified(64,'0');};QJsonArray rows;for(int h=top;h>top-count&&h>=0;--h)rows.append(QJsonObject{{"hash",name(h)},{"height",h},{"time",1700000000+h},{"nTx",1},{"proof_type","coordination"},{"previousblockhash",h>0?name(h-1):QString{}}});return rows;};
  std::vector<BlockExplorerServices::Reply> reads;std::vector<int> wanted;
  BlockExplorerServices live{[](QString,auto){},[](int,auto){},[&](int height,auto done){wanted.push_back(height);reads.push_back(std::move(done));},[](QString,QString,auto){}};
  BlockExplorerView first(live,nullptr,"test");first.resize(1380,900);first.show();auto* list=first.findChild<QTableWidget*>("pgn-native-network-blocks");
  auto shot=page(487,a);shot.remove("tip_height");shot["blocks"]=linked(487,12);first.presentSnapshot(shot);require(wanted.size()==1&&wanted[0]==-1,"A short first page did not read its missing blocks");
  first.presentSnapshot(shot);require(wanted.size()==1,"The missing blocks were read twice for one tip");
  auto full=page(487,a);full["blocks"]=linked(487,25);full["tip_height"]=487;reads[0](full,{});require(list->rowCount()==25&&list->item(24,0)->text()=="463","The first page is not full");
  first.presentSnapshot(shot);require(list->rowCount()==25,"A live refresh cut the first page again");
  auto next=page(488,a);next.remove("tip_height");next["blocks"]=linked(488,12);first.presentSnapshot(next);require(list->rowCount()==25&&list->item(0,0)->text()=="488"&&list->item(24,0)->text()=="464"&&wanted.size()==1,"A new block shortened the first page or read it again");
  auto early=page(5,a);early.remove("tip_height");early["blocks"]=linked(5,6);BlockExplorerView young(live,nullptr,"test");young.presentSnapshot(early);require(wanted.size()==1,"A chain shorter than one page asked for more");
 }
 auto counters=page(11354,a);counters["gold_blocks"]=543;bounded.presentSnapshot(counters);
 auto* goldCount=bounded.findChild<QLabel*>("pgn-explorer-gold-height");auto* coordinationCount=bounded.findChild<QLabel*>("pgn-explorer-coordination-blocks");
 require(goldCount&&coordinationCount&&goldCount->text()=="543"&&coordinationCount->text()=="10811","Gold and coordination counters used incorrect total-height semantics");
 if(argc>1){bounded.resize(1360,800);app.processEvents();bounded.grab().save(QString::fromLocal8Bit(argv[1])+"/three-counters.png");}
 counters["gold_blocks"]=11355;bounded.presentSnapshot(counters);require(goldCount->text()=="—"&&coordinationCount->text()=="—","Invalid Gold count produced a plausible coordination count");
 counters.remove("gold_blocks");bounded.presentSnapshot(counters);require(goldCount->text()=="—"&&coordinationCount->text()=="—","Missing count was replaced by a fake zero");
 { // A name somebody chose: no markup, nothing invisible, none of the page's own marks, never "You", never an address.
  require(explorerName(QString::fromUtf8("  <b>Eve</b>\u202E & co  "))=="bEve/b co","A public name kept markup or an invisible direction mark");
  require(explorerName("You").isEmpty()&&explorerName(QString::fromUtf8("Y\u043eu")).isEmpty()&&explorerName(QString::fromUtf8("\u2605 You \u2605")).isEmpty()&&explorerName("Youri")=="Youri","A public name can pass for this wallet");
  for(const char* name:{"You (real)","(you)","Y0U","Y\u00f3u","\u03a5ou","y\u03bf\u03c5","\uff39\uff2f\uff35"})require(explorerName(QString::fromUtf8(name)).isEmpty(),"A variant of You passes for this wallet");
  require(explorerName(QString::fromUtf8("tpgn1qw3\u2026ahqq")).isEmpty()&&explorerName("tpgn1q"+QString(38,'a')).isEmpty(),"A public name can pass for an address");
  require(explorerName(QString(90,'a')).size()==32&&explorerName(QString::fromUtf8("Zo\u00eb \u6797"))==QString::fromUtf8("Zo\u00eb \u6797"),"A public name is not bounded, or an ordinary one is changed");
 }
 require(explorerCoins(1230000000000LL)=="123"&&explorerCoins(1234567890000LL)==QString::fromUtf8("\u2248 123.46"),"A rounded amount does not say so");
 { // One way to write a number, whatever the country set on the computer. A height pasted with its thousands apart is found.
  const QLocale was;for(const auto& country:{QLocale(QLocale::German,QLocale::Germany),QLocale(QLocale::French,QLocale::France),QLocale(QLocale::English,QLocale::UnitedStates)}){QLocale::setDefault(country);
   require(explorerCoins(12345000000000LL)=="1,234.50"&&explorerCoins(12340000000000LL)=="1,234"&&explorerCoins(12340000000000LL,true)=="1,234.00"&&explorerCoins(12345678900000LL)==QString::fromUtf8("\u2248 1,234.57")&&explorerNumber(1234567)=="1,234,567"&&explorerAtomicAmount("12345000000000")=="1234.5 PGN","An amount changes with the country of the computer");
   int asked=-1;BlockExplorerServices one{[](QString,auto){},[&](int h,auto){asked=h;},[](int,auto){},[](QString,QString,auto){}};BlockExplorerView field(one,nullptr,"test");field.resize(1380,900);field.show();auto top=page(100,a);top["height"]=20000;top["tip_height"]=20000;field.presentSnapshot(top);auto* typed=field.findChild<QLineEdit*>("pgn-explorer-search");
   for(const char* text:{"12345","12,345","12.345","12 345","12\u202f345","12\u00a0345"," 12'345 "}){asked=-1;typed->setText(QString::fromUtf8(text));QMetaObject::invokeMethod(typed,"returnPressed");require(asked==12345,"A height typed with its thousands apart is not found");}
   for(const char* text:{"1,2","12,34","2026-12-24","1.5"}){asked=-1;typed->setText(text);QMetaObject::invokeMethod(typed,"returnPressed");require(asked==-1,"Another text is taken for a height");}
   require(explorerDay("24 dec 2026",QTimeZone::utc()).date()==QDate(2026,12,24),"A date typed in English is lost in another country");}
  QLocale::setDefault(was);
 }
 { // A Gold that is itself in the public list does not beat itself, however its merit was worked out.
  const QString mine="150000000000000000001",smaller="99999999999999999989",larger="150000000000000000007";
  require(explorerPublicPlace(mine,28.5000001,mine,28.5)==PublicPlace::Itself&&explorerPublicPlace(mine,28.5,larger,28.5)==PublicPlace::Above&&explorerPublicPlace(mine,28.5,smaller,28.7)==PublicPlace::Below,"A Gold and the public list are not compared by their starts");
  require(explorerPublicPlace(mine,28.5*(1+1e-12),{},28.5)==PublicPlace::Below&&explorerPublicPlace(mine,28.51,{},28.5)==PublicPlace::Above&&explorerPublicPlace(mine,28.5,{},std::nan(""))==PublicPlace::Unlisted,"Two ways to work out one merit make a record");
 }
 { // The tickets in progress: every page is read, an answer asked before a Gold is dropped, a long silence names both causes.
  BlockExplorerServices none{[](QString,auto){},[](int,auto){},[](int,auto){},[](QString,QString,auto){}};BlockExplorerView live(none,nullptr,"test");live.resize(1380,900);qint64 at=1000;live.clock=[&]{return at;};
  const auto recent=[&](int h,qint64 ago){auto shot=page(h,h%2?b:a);auto rows=shot.value("blocks").toArray();auto top=rows[0].toObject();top["time"]=QDateTime::currentSecsSinceEpoch()-ago;rows[0]=top;shot["blocks"]=rows;return shot;};
  const auto work=[](int h,int offset,int total){QJsonArray leases;for(int i=offset;i<std::min(offset+100,total);++i)leases.append(QJsonObject{{"ticket_number",QString::number(h*1000+i)},{"miner_script","0014"+QString::number(i%7).repeated(40)},{"source","gateway_pending"},{"state","assigned"},{"started",true}});return QJsonObject{{"state",QJsonObject{{"height",h},{"active_lease_count",total},{"leases",leases}}},{"audits",QJsonArray{}}};};
  std::vector<int> offsets;std::vector<BlockExplorerServices::Reply> asked;live.readWork=[&](int offset,auto done){offsets.push_back(offset);asked.push_back(std::move(done));};
  live.show();live.presentSnapshot(recent(100,30));live.findChild<QPushButton*>("pgn-explorer-next")->click();require(offsets==std::vector<int>{0},"The tickets in progress were not asked");
  const auto shown=[&]{return sceneOf(live,"pgn-explorer-live-scene")->life().tickets;};
  const auto answer=[&](const QJsonObject& value){const auto reply=asked.back();reply(value,{});};
  answer(work(100,0,250));answer(work(100,100,250));answer(work(100,200,250));require(offsets==std::vector<int>{0,100,200}&&shown().size()==250,"Only a part of the tickets in progress is shown");
  offsets.clear();asked.clear();live.presentSnapshot(recent(101,1000));app.processEvents();require(!asked.empty(),"A new block does not ask for its tickets");
  live.presentSnapshot(recent(102,900));app.processEvents();const auto before=asked.size();answer(work(101,0,3));require(asked.size()>before,"An answer asked before a Gold was kept after it");answer(work(102,0,4));require(shown().size()==4&&shown().first().number.startsWith("102"),"The tickets of the block before are shown for the next one");
  live.presentSnapshot(recent(103,9*3600));const auto age=live.findChild<QLabel*>("pgn-explorer-live-age")->text();require(age.contains("may be late")&&age.contains("nobody mines")&&!age.contains("just arrived"),"A long silence is shown as live");
  const auto story=[&]{return live.findChild<QLabel*>("pgn-explorer-live-story")->text();};const auto ask=[&]{live.findChild<QPushButton*>("pgn-explorer-next")->click();};
  // Five hundred tickets. The first page has not moved: one question, not five.
  app.processEvents();if(asked.empty())ask();while(!asked.empty()){const int from=offsets.back();const auto n=asked.size();answer(work(103,from,500));if(asked.size()==n)break;}
  require(shown().size()==500,"Five hundred tickets are not all shown");offsets.clear();asked.clear();at+=15000;ask();answer(work(103,0,500));require(offsets==std::vector<int>{0},"Every page is read again although nothing moved");
  // The other pages are of another moment, twice: the whole reading stays once, with its hour, then what is known now shows.
  const auto torn=[&](int total){offsets.clear();asked.clear();ask();answer(work(103,0,total));answer(work(103,100,total+1));answer(work(103,0,total));answer(work(103,100,total+1));};
  at+=5000;torn(499);require(shown().size()==500&&story().startsWith("As read at "),"One reading cut short hides tickets, or its age");at+=5000;torn(498);require(shown().size()==100&&story().contains("Only the first 100 tickets are shown, read at ")&&story().contains("changed meanwhile"),"An old state passes for live on a busy network");
  // The ceiling is not a change of the network.
  offsets.clear();asked.clear();at+=30000;ask();for(int k=0;k<50;++k)answer(work(103,offsets.back(),6000));require(offsets.size()==50&&story().contains("Horizon stops there"),"The ceiling is said to be a change");
  // Nobody looks: nothing is asked, and a reading under way stops.
  offsets.clear();asked.clear();at+=300000;ask();live.hide();answer(work(103,0,500));require(offsets.size()==1,"A hidden page goes on asking the node");live.presentSnapshot(recent(104,1000));app.processEvents();require(offsets.size()==1&&shown().size()==5000,"A hidden page works");live.show();app.processEvents();app.processEvents();require(offsets.size()==2,"The page does not ask when it is seen again");
  // No answer at all: said after twelve seconds, asked again after a minute.
  answer(work(104,0,3));offsets.clear();asked.clear();ask();at+=13000;ask();require(offsets.size()==1&&story().contains("has not answered"),"Twelve seconds of silence are not said");at+=48000;ask();require(offsets.size()==2,"A lost question is never asked again");
  // The auditor named is the one who handed in, even when it holds the second place.
  const auto audited=[&](const char* first,const char* second,bool passed){auto page=work(104,0,1);auto state=page.value("state").toObject();auto leases=state.value("leases").toArray();auto lease=leases[0].toObject();lease["request"]=QString(64,'7');lease["report_root"]=QString(64,'8');leases[0]=lease;state["leases"]=leases;page["state"]=state;
   page["audits"]=QJsonArray{QJsonObject{{"request_id",QString(64,'7')},{"audited",passed},{"jobs",QJsonArray{QJsonObject{{"actor","0014"+QString(40,'a')},{"state",first},{"expired",false}},QJsonObject{{"actor","0014"+QString(40,'b')},{"state",second},{"expired",false}}}}}};return page;};
  auto* facts=live.findChild<QTableWidget*>("pgn-explorer-live-facts");answer(audited("assigned","assigned",false));ask();answer(audited("assigned","committed",false));
  require(facts->item(0,1)->text().contains("first audit done")&&facts->item(0,2)->data(ExplorerMinerRole).toString()=="0014"+QString(40,'b'),"An audit is given to the wrong miner");ask();answer(audited("committed","committed",false));require(!story().contains("ready to be settled"),"Two audits handed in are said to be passed");ask();answer(audited("passed","passed",true));require(story().contains("ready to be settled"),"A ticket with its two audits passed is not ready");
  {auto page=audited("failed","committed",false);ask();answer(page);std::cout<<"FAILED AUDIT "<<story().toStdString()<<"\n";require(!story().contains("computing")&&story().contains("an audit that does not match"),"A ticket with a failed audit is said to be computed");}
  // The silence is counted here, not with the hour of the computer.
  live.presentSnapshot(recent(105,3*3600));at+=1200*1000;auto next=recent(106,3*3600-1200);live.presentSnapshot(next);ask();require(!live.findChild<QLabel*>("pgn-explorer-live-age")->text().contains("may be late"),"A clock three hours fast accuses the node");at+=2*3600*1000;live.contactsChanged();require(live.findChild<QLabel*>("pgn-explorer-live-age")->text().startsWith("no new block for 2 h"),"Two hours without a block are not said");
 }
 require(explorerNews(30,5,600,1)&&!explorerNews(80000,2,600,1)&&!explorerNews(7000,7200,600,1)&&!explorerNews(80000,700,650,3)&&explorerNews(10800,640,600,1)&&!explorerNews(-9000,3,600,1),"Catching up and live blocks are confused");
 { // The whole list in one reading, as the application gives it.
  BlockExplorerServices none{[](QString,auto){},[](int,auto){},[](int,auto){},[](QString,QString,auto){}};BlockExplorerView live(none,nullptr,"test");live.resize(1380,900);qint64 at=1000,hour=QDateTime::currentSecsSinceEpoch();live.clock=[&]{return at;};live.wall=[&]{return hour;};const auto pass=[&](qint64 seconds){at+=seconds*1000;hour+=seconds;};
  const auto recent=[&](int h,qint64 ago){auto shot=page(h,h%2?b:a);auto rows=shot.value("blocks").toArray();auto top=rows[0].toObject();top["time"]=hour-ago;rows[0]=top;shot["blocks"]=rows;return shot;};
  const auto list=[](int h,int total,const char* nodes="0"){QJsonArray leases;for(int i=0;i<total;++i)leases.append(QJsonObject{{"ticket_number",QString::number(h*1000+i)},{"miner_script","0014"+QString::number(i%7).repeated(40)},{"source","gateway_pending"},{"state","assigned"},{"started",true}});return QJsonObject{{"height",h},{"leases",leases},{"audits",QJsonArray{}},{"requests",6},{"nodes",nodes},{"list",h*10000+total}};};
  int calls=0;qint64 held=0;std::function<bool()> heard;BlockExplorerServices::Reply reply;live.readWorkList=[&](int,qint64 known,std::function<bool()> go,BlockExplorerServices::Reply done){++calls;held=known;heard=std::move(go);reply=std::move(done);return true;};live.readWork=[&](int,auto){require(false,"The list is read page by page although it can be read whole");};
  const auto text=[&](const char* name){return live.findChild<QLabel*>(name)->text();};const auto ask=[&]{live.findChild<QPushButton*>("pgn-explorer-next")->click();};auto* scene=sceneOf(live,"pgn-explorer-live-scene");
  live.show();live.presentSnapshot(recent(100,30));ask();require(calls==1&&!held,"The whole list is not asked once");heard();reply(list(100,500),{});require(scene->life().tickets.size()==500&&text("pgn-explorer-live-story").contains("a change can take about a minute"),"The rhythm of a long list is not said");
  ask();require(held,"The list already here is not said to be here");reply(QJsonObject{{"same",true},{"requests",1},{"nodes","0"}},{});require(scene->life().tickets.size()==500,"A list that has not moved is lost");
  // The minute that is said is never less than the one that is waited.
  ask();reply(list(100,2100),{});require(text("pgn-explorer-live-story").contains("about 2 minutes"),"A wait of 110 seconds is said to be a minute");
  {ask();auto again=list(100,1000);again["requests"]=20;reply(again,{});require(text("pgn-explorer-live-story").contains("about 2 minutes"),"A reading done twice puts the next one at 100 seconds, and the page says a minute");}
  ask();reply(QJsonObject{{"answered",false},{"slow",true}},"unavailable");require(text("pgn-explorer-live-story").contains("answers too slowly")&&!text("pgn-explorer-live-story").contains("has not answered"),"A slow node is said to be silent");
  // One node of two gave no list: the page does not say that nobody works. A refusal is not a silence.
  {auto one=list(100,0);one["absent"]=1;one["asked"]=2;ask();reply(one,{});require(!text("pgn-explorer-live-story").contains("Nobody")&&text("pgn-explorer-live-story").contains("1 of 2 nodes gave no list"),"A missing node passes for a network without tickets");require(!text("pgn-explorer-live-story").contains("rosette"),"Rosettes that were not read are said to be none");}
  ask();reply(QJsonObject{{"answered",true}},"refused");require(text("pgn-explorer-live-story").contains("Your node answers, but")&&!text("pgn-explorer-live-story").contains("has not answered"),"A refusal is said to be a silence");
  ask();reply(list(100,500),{});
  // The relay leaves, the Core of this computer gives its own list, the relay comes back: that list has no number there.
  {const auto relay=live.readWorkList;const auto guard=live.readWork;live.readWorkList=[](int,qint64,std::function<bool()>,BlockExplorerServices::Reply){return false;};live.readWork=[&](int,auto done){auto own=list(100,1);own.remove("list");own.remove("nodes");done(own,QString());};ask();require(scene->life().tickets.size()==1,"The list of this computer is not shown");live.readWorkList=relay;live.readWork=guard;ask();require(held==0,"A list read elsewhere passes for the one of the relay");reply(list(100,500),{});}
  // A slow node: a page every ten seconds is not a silence; thirteen seconds without one are.
  ask();const auto slow=calls;for(int k=0;k<8;++k){pass(10);require(heard(),"A slow reading is given up");ask();require(calls==slow&&!text("pgn-explorer-live-story").contains("has not answered"),"A slow node is said to be silent");}
  pass(13);ask();require(calls==slow&&text("pgn-explorer-live-story").contains("has not answered"),"A node that stops in the middle is not said to be silent");heard();require(!text("pgn-explorer-live-story").contains("has not answered"),"A node that goes on is still said to be silent");pass(61);ask();require(calls==slow+1,"A lost reading is never asked again");
  reply(list(100,3),{});require(!text("pgn-explorer-live-story").contains("a change can take"),"A short list is said to be slow");
  // One node less: its tickets leave, nothing happened to them. The list keeps 200 lines at most: the newest one tells, not their number.
  auto* facts=live.findChild<QTableWidget*>("pgn-explorer-live-facts");const auto newest=[&]{return QString::number(facts->rowCount())+(facts->rowCount()?facts->item(0,1)->text():QString());};const auto told=newest();ask();reply(list(100,2,"1"),{});ask();reply(list(100,3,"0"),{});require(newest()==told,"A node that comes back is told as new tickets");
  // The computer slept eight hours: the inner clock of Linux did not, the hour did.
  live.presentSnapshot(recent(101,10));pass(300);hour+=8*3600;live.contactsChanged();require(text("pgn-explorer-live-age").startsWith("no new block for 8 h"),"A night asleep is five minutes");
  // The node stops while blocks are on screen: both lines say it, in orange, with the last sign of life. A short pause is not told.
  live.presentSnapshot(recent(102,10));const auto last=QDateTime::fromSecsSinceEpoch(hour).toLocalTime().toString("HH:mm:ss");const auto card=live.findChild<QLabel*>("pgn-explorer-tip-age");live.presentSnapshot({},"Core RPC unavailable");pass(3);live.contactsChanged();require(!card->text().contains("has not answered"),"A pause of three seconds is told as a silence");
  pass(9);live.contactsChanged();require(card->text().contains("has not answered since "+last)&&card->styleSheet().contains("#ffad4a")&&text("pgn-explorer-live-age").contains("has not answered since "+last)&&live.findChild<QLabel*>("pgn-explorer-live-age")->styleSheet().contains("#ffad4a"),"A node switched off is shown as live");
  live.nodeLink(pgn::wallet::CoreLinkState::WarmingUp);require(card->text().contains("your node is starting")&&text("pgn-explorer-live-age").contains("your node is starting")&&!card->text().contains("has not answered"),"A node that says it is starting is said to be silent");
  live.nodeAnswered();require(!card->text().contains("has not answered")&&!card->styleSheet().contains("#ffad4a"),"A node that is back is still said to be off");
 }
 { // The node is off: a click on an older block says in one sentence why it does not open, the sentence stays, and the list keeps the open block.
  std::vector<std::pair<QString,BlockExplorerServices::Reply>> asked;BlockExplorerServices node{[&](QString hash,auto done){asked.push_back({hash,std::move(done)});},[&](int height,auto done){asked.push_back({QString::number(height),std::move(done)});},[](int,auto){},[](QString,QString,auto){}};
  BlockExplorerView off(node,nullptr,"test");off.resize(1380,900);off.show();const QString first(64,'a'),older(64,'b');auto two=page(100,first);auto rows=two["blocks"].toArray();auto below=block(99,older);below["nTx"]=1;rows.append(below);two["blocks"]=rows;off.presentSnapshot(two);require(!asked.empty()&&asked.back().first==first,"The newest block is not opened");asked.back().second(block(100,first),{});
  auto* list=off.findChild<QTableWidget*>("pgn-native-network-blocks");const auto status=[&]{return off.findChild<QLabel*>("pgn-explorer-status")->text();};const auto click=[&](int row){list->selectRow(row);emit list->cellClicked(row,0);};
  off.presentSnapshot({},"Core RPC unavailable");click(1);require(asked.back().first==older,"A click on a block asks another one");asked.back().second({},"Core RPC unavailable");
  require(status().startsWith("Block 99 cannot open now: your node does not answer."),"A click without a node does not say why nothing opens");require(list->selectionModel()->isRowSelected(0)&&!list->selectionModel()->isRowSelected(1),"The list marks a block that is not open");
  off.presentSnapshot({},"Core RPC unavailable");require(status().startsWith("Block 99 cannot open now"),"The reason goes away while the node is still off");
  off.nodeLink(pgn::wallet::CoreLinkState::WarmingUp);off.inspect("42");asked.back().second({},"Core RPC unavailable");require(status().startsWith("Block 42 cannot open now: your node is starting."),"A node that starts is said not to answer");
  off.presentSnapshot(two);require(!status().contains("cannot open"),"The reason stays once the node is back");off.inspect("4200");asked.back().second({},"Core RPC error (-8): Block height out of range");require(status()=="This chain has no block at this height yet","An answer of the node is said to be a silence");
 }
 { // « Mine » is open while the node is off: when it comes back, the card on the right opens the newest block without a click.
  std::vector<std::pair<QString,BlockExplorerServices::Reply>> asked;BlockExplorerServices node{[&](QString hash,auto done){asked.push_back({hash,std::move(done)});},[](int,auto){},[](int,auto){},[](QString,QString,auto){}};
  BlockExplorerView mine(node,nullptr,"test");mine.resize(1380,900);mine.show();mine.presentSnapshot({},"Core RPC unavailable");mine.findChild<QPushButton*>("pgn-explorer-scope-mine")->click();
  const QString newest(64,'c');mine.presentSnapshot(page(100,newest));require(asked.size()==1&&asked[0].first==newest,"With Mine open, a node that comes back opens nothing on the right");
  asked[0].second(block(100,newest),{});mine.presentSnapshot(page(101,QString(64,'d')));require(asked.size()==1,"With Mine open, a new block takes the place of the one being read");
 }
 { // A name typed in the address book is text, never markup: in every label, every bubble and every link of the page.
  BlockExplorerServices node{[](QString,auto){},[](int,auto){},[](int,auto){},[](QString,QString,auto){}};BlockExplorerView named(node,nullptr,"test");named.resize(1380,900);named.contactName=[](const QString&){return QString("<b>Bob</b><img src=x>");};named.show();named.presentSnapshot(page(100,a));
  named.readWork=[&](int,auto done){done(QJsonObject{{"state",QJsonObject{{"height",100},{"active_lease_count",1},{"leases",QJsonArray{QJsonObject{{"ticket_number","7"},{"miner_script","0014"+QString(40,'a')},{"source","gateway_pending"},{"state","assigned"}}}}}},{"audits",QJsonArray{}}},QString());};named.findChild<QPushButton*>("pgn-explorer-next")->click();
  for(const auto* label:named.findChildren<QLabel*>()){require(label->textFormat()!=Qt::AutoText,"A label guesses whether a name is markup");if(label->textFormat()==Qt::RichText)require(!label->text().contains("<b>Bob"),"A name is written as markup");}
  auto* scene=sceneOf(named,"pgn-explorer-live-scene");int said=0;scene->grab();for(int y=0;y<scene->height();y+=6)for(int x=0;x<scene->width();x+=6){QMouseEvent move(QEvent::MouseMove,QPointF(x,y),scene->mapToGlobal(QPointF(x,y)),Qt::NoButton,Qt::NoButton,Qt::NoModifier);QApplication::sendEvent(scene,&move);const auto tip=scene->toolTip();if(tip.contains("Bob")){++said;require(!tip.contains("<b>Bob"),"A bubble reads a name as markup");}}
  require(said>0,"No bubble of the scene names the miner");require(!explorerLink("m0014","<b>Bob</b>").contains("<b>Bob"),"A link reads a name as markup");
  for(const auto* w:named.findChildren<QWidget*>())require(!Qt::mightBeRichText(w->toolTip())||!w->toolTip().contains("<b>Bob"),"A bubble reads a name as markup");
 }
 { // A burst of addresses writes the names once. The user's own word for a contact stays as typed.
  std::vector<std::function<void()>> pending;int looked=0;BlockExplorerServices node{[](QString,auto){},[](int,auto){},[](int,auto){},[](QString,QString,auto){}};node.call=[&](QString method,QJsonArray params,auto done){if(method=="decodescript")pending.push_back([params,done]{done(QJsonObject{{"address","tpgn1q"+params[0].toString().right(8)}},QString());});};
  BlockExplorerView burst(node,nullptr,"test");burst.resize(1380,900);burst.minerName=[&](const QString&){++looked;return QString();};burst.contactName=[](const QString& s){return s.endsWith("0001")?QString("Papa & Maman"):QString();};burst.show();burst.presentSnapshot(page(100,a));burst.readWork=[&](int,auto done){QJsonArray leases;for(int i=0;i<60;++i)leases.append(QJsonObject{{"ticket_number",QString::number(i)},{"miner_script","0014"+QString::number(i).rightJustified(40,'0')},{"source","gateway_pending"},{"state","assigned"}});done(QJsonObject{{"state",QJsonObject{{"height",100},{"active_lease_count",60},{"leases",leases}}},{"audits",QJsonArray{}}},QString());};
  burst.findChild<QPushButton*>("pgn-explorer-next")->click();app.processEvents();require(pending.size()>=60,"The addresses of the miners at work are not asked");const auto all=std::move(pending);pending.clear();looked=0;for(const auto& one:all)one();require(looked==0,"Each address that comes in writes every name again");QElapsedTimer wait;wait.start();while(wait.elapsed()<250)app.processEvents(QEventLoop::AllEvents,20);
  require(sceneOf(burst,"pgn-explorer-live-scene")->name("0014"+QString("1").rightJustified(40,'0'))=="Papa & Maman","The name of a contact is not shown as the user typed it");
 }
 { // The comparison of two miners on a narrow page: the longest bar and the longest amount fit side by side.
  MinerDuel duel;duel.present({"A",{}},{"B",{}},{{"Received",{QString::fromUtf8("\u2248 90,795.86"),QString::fromUtf8("\u2248 106,427.76")},{90795.86,106427.76},false}});const double room=164;
  require(duel.longestBar(room)>0&&duel.longestBar(room)+QFontMetrics(ChartTextFont(13,true)).horizontalAdvance(QString::fromUtf8("\u2248 106,427.76"))<=room,"The longest bar cuts the amount beside it");
 }
 std::cout<<"PASS explorer: latest intent wins, stable refresh/selection, exact amounts, non-skipping paging, compact/wide layout and destroyed-view callback safety\n";
}
