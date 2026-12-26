// What Horizon shows the moment it opens, and the life of a block (Alex, 24 Dec 2026).
//  1. A click on a block that carries a Gold always leads to its animation, in the window of a normal screen and with any number
//     of miners paid: the table gives way first, and a chip of the same line opens it when nothing else fits.
//  2. Closed then opened again, tab 02 and the Explorer show what they showed before closing while the node still starts, then
//     take the node's own values without an empty moment. The chain keeps the last word: another branch is never shown.
// Everything is invented here: no node, no wallet, no network. Usage: pgn-opening-memory-test [folder for the pictures] [prefix]
#include "ui/block_explorer_view.h"
#include "ui/network_work_view.h"
#include "ui/remembered_work_page.h"
#include <QApplication>
#include <QDir>
#include <QTemporaryDir>
#include <iostream>
using namespace pgn::ui;
using rewards::Kind;

namespace {
int checks=0,failures=0;QString pictures,prefix="apres";
void check(bool good,const QString& what){++checks;if(good)return;++failures;std::cout<<"FAIL "<<what.toStdString()<<std::endl;}
QByteArray compact(quint64 n){return rewards::detail::compactSize(n);}
QByteArray little(quint64 v,int bytes){QByteArray out;for(int i=0;i<bytes;++i)out.append(char((v>>(8*i))&0xff));return out;}
QByteArray push(const QByteArray& data){return data.size()<=75?QByteArray(1,char(data.size()))+data:QByteArray(1,char(0x4c))+char(data.size())+data;}
QByteArray opReturn(const QByteArray& tag,const QByteArray& payload){return QByteArray(1,char(0x6a))+push(tag)+push(payload);}
QByteArray coinbase(const QVector<QPair<qint64,QByteArray>>& outputs){
    QByteArray raw=little(2,4)+compact(1)+QByteArray(32,0)+little(0xffffffff,4)+compact(4)+QByteArray("\x01\x02\x03\x04",4)+little(0xffffffff,4)+compact(quint64(outputs.size()));
    for(const auto& [value,script]:outputs)raw+=little(quint64(value),8)+compact(quint64(script.size()))+script;
    return raw+little(0,4);
}
QString miner(int n){return "0014"+QString::number(4096+n,16).rightJustified(40,'7');}
QByteArray integer(const QString& decimal){const auto raw=rewards::detail::bigEndian(decimal);return compact(quint64(raw.size()))+raw;}
// Era, Gold, Silver, Bronze, Rust, Quadrigantium bonus and its merit, as the genesis writes them.
QByteArray policy(){constexpr qint64 Coin=10000000000LL;return QByteArray(1,char(1))+little(1000,4)+little(0,4)+little(171*Coin,8)+little(64*Coin,8)+little(32*Coin,8)+little(8*Coin,8)+little(0,8)+little(1000*Coin,8)+little(40*65536,4);}
// A near miss of this ticket, two merits below the Gold target, as the node keeps it.
QByteArray waitingClaim(const QString& request,const QString& lower,int gap){
    auto wire=QByteArray::fromHex(request.toLatin1());std::reverse(wire.begin(),wire.end());const QByteArray evidence=QByteArray("PGN certified gap V1",21)+integer(lower)+integer(QString::number(gap));
    return wire+little(0,4)+compact(0)+compact(0)+compact(1)+QByteArray(1,'s')+compact(quint64(evidence.size()))+evidence;}
QString address(const QString& script){return "tpgn1q"+script.right(38);}
QString id(int n){return QString::number(n,16).rightJustified(64,'0');}
const QString Genesis(64,'5');

// A chain of 40 Golds kept on the disk of a node that can fall silent. Block 40 - k pays Payees[k] miners.
const QVector<int> Payees{2,4,6,10,30,1};
struct Node {
    QTemporaryDir folder;bool answers{true};int tip{40},coinbases{};char branch{'a'};
    QString hash(int h)const{return QString::number(h).rightJustified(8,'0')+QString(56,h>30?branch:'a');}
    qint64 time(int h)const{return QDateTime::currentSecsSinceEpoch()-600*(41-h);}
    static int payees(int h){return h>40?1:Payees.value(40-h,3);}
    QByteArray genesisCoinbase()const{return coinbase({{0,opReturn("PGNTESTNET-REWARDS-1",policy())}});}
    void fill(){
        const auto parsed=rewards::policyFromGenesis(genesisCoinbase());if(!parsed)throw std::runtime_error("fixture policy");
        rewards::RewardStore store;if(!store.open(folder.path(),Genesis,QCryptographicHash::hash(genesisCoinbase(),QCryptographicHash::Sha256)))throw std::runtime_error("fixture store");
        QVector<rewards::Report> reports;
        for(int h=1;h<=40;++h)for(int k=0;k<5;++k){rewards::Report r;r.request=id(h*10+k);r.ticketRequest=r.request;r.ticketNumber=QString::number(1000+h*10+k);r.owner=miner(k);r.ticket="t";r.detailsRoot=id(90000+h*10+k);
            r.start="1500"+QString::number(1000+h*10+k)+"250000000000";r.end="1500"+QString::number(1000+h*10+k)+"500000000000";r.height=h;r.targetHeight=h;r.auditors={miner(k+1),miner(k+2)};reports<<r;}
        if(!store.beginReports()||!store.addReports(reports)||!store.endReports())throw std::runtime_error("fixture reports");
        rewards::Ledger ledger(*parsed);
        for(int h=1;h<=40;++h){rewards::BlockRewards out;
            if(!ledger.add(h,hash(h),time(h),coinbase({{5,QByteArray::fromHex(miner(0).toLatin1())}}),rewards::Ledger::Lookup{[](int){return qint64(28*65536);},[](const QString&){return rewards::Report{};},[](const QString&){return QVector<rewards::Report>{};}},&out))throw std::runtime_error("fixture ledger");
            out.gold=true;out.explained=true;out.awards.clear();const int n=payees(h);
            for(int k=0;k<n;++k){rewards::Award a;a.height=h;a.block=hash(h);a.time=time(h);a.kind=!k?Kind::Gold:k%3==1?Kind::Rust:k%3==2?Kind::Bronze:Kind::Silver;a.owner=miner((k+h)%40);a.coin=k?qint64(10000000000LL/(k+1)):1710000000000LL;
                a.request=id((h>1&&k?h-1:h)*10+k%5);a.ticketNumber=QString::number(1000+(h>1&&k?h-1:h)*10+k%5);a.gap=k?1200+quint64(k):1300;a.lower="150"+QString::number(1000+h)+"000000000000"+QString::number(k%10)+"1";a.merit=k?26.1+k*.01:28.+h*.01;a.claimedAt=k?h-1:h;out.awards<<a;}
            if(!store.add(out,28*65536,ledger.save()))throw std::runtime_error("fixture block");}
    }
    QJsonObject line(int h)const{return {{"hash",hash(h)},{"height",h},{"time",time(h)},{"proof_type","prime_gap"},{"previousblockhash",h>1?hash(h-1):Genesis},{"nTx",2}};}
    QJsonObject block(int h)const{auto b=line(h);b.insert("confirmations",tip-h+1);b.insert("nextblockhash",h<tip?hash(h+1):QString());b.insert("size",150000);b.insert("weight",560000);b.insert("merit_target_q16",28*65536);b.insert("tx_total",2);b.insert("merkleroot",id(h));
        b.insert("tx",QJsonArray{QJsonObject{{"txid",id(h+7000)},{"size",400}},QJsonObject{{"txid",id(h+8000)},{"size",900}}});return b;}
    QJsonObject snapshot(int top=-1)const{if(top<0||top>tip)top=tip;QJsonArray rows;for(int h=top;h>std::max(0,top-25);--h)rows.append(line(h));
        return {{"height",tip},{"bestblockhash",hash(tip)},{"genesis",Genesis},{"gold_blocks",tip},{"minted_atomic","68400000000000"},{"near_miss_pool_atomic","1200000000"},{"audit_pool_atomic","3400000000"},{"observed_utc","2026-12-24T14:00:00Z"},{"blocks",rows}};}
    BlockExplorerServices services(){
        const auto silent=QStringLiteral("Core is unavailable");
        BlockExplorerServices s{[this,silent](QString h,auto done){if(!answers)return done({},silent);for(int n=1;n<=tip;++n)if(hash(n)==h)return done(block(n),{});done({},"Core RPC error (-5): unknown");},
            [this,silent](int h,auto done){if(!answers)return done({},silent);done(block(h),{});},[this,silent](int top,auto done){if(!answers)return done({},silent);auto page=snapshot(top);page.insert("tip_height",tip);done(page,{});},[silent](QString,QString,auto done){done({},silent);}};
        s.coinbase=[this,silent](int h,auto done){if(!answers)return done({},silent);++coinbases;done(QJsonObject{{"height",h},{"hash",hash(h)},{"previousblockhash",h>1?hash(h-1):Genesis},{"coinbase_hex",QString::fromLatin1(coinbase({{5,QByteArray::fromHex(miner(0).toLatin1())}}).toHex())}},{});};
        s.tickets=[this,silent](int,auto done){if(!answers)return done({},silent);done(QJsonObject{{"reports",QJsonArray{}}},{});};
        s.call=[this,silent](QString method,QJsonArray params,auto done){
            if(!answers)return done({},silent);
            if(method=="getblock")done(QJsonObject{{"tx",QJsonArray{QJsonObject{{"hex",QString::fromLatin1(genesisCoinbase().toHex())}}}}},{});
            else if(method=="getblockhash")done(hash(params[0].toInt()),{});
            else if(method=="decodescript"){const auto script=params[0].toString();done(QJsonObject{{"address",address(script)},{"segwit",QJsonObject{{"address",address(script)}}}},{});}
            else if(method=="validateaddress")done(QJsonObject{{"isvalid",true},{"address",params[0]},{"scriptPubKey",miner(0)}},{});
            else done(QJsonObject{{"time",time(1)},{"merit_target_q16",28*65536}},{});};
        s.rewardsDirectory=folder.path();return s;
    }
};

void play(int ms=40){QElapsedTimer clock;clock.start();do{QApplication::processEvents(QEventLoop::AllEvents,5);QApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);QThread::msleep(1);}while(clock.elapsed()<ms);}
template<class Ready> bool until(Ready ready,int ms=4000){QElapsedTimer clock;clock.start();while(!ready()){if(clock.elapsed()>ms)return false;QApplication::processEvents(QEventLoop::AllEvents,5);QThread::msleep(1);}return true;}
void shoot(QWidget& window,const QString& name){if(!pictures.isEmpty()){play(30);window.grab().save(pictures+"/"+prefix+"-"+name+".png");}}
// The window of a normal screen: 1396 x 1009 with its frame and title. The Explorer has 1380 x 768 of it, under the bars.
struct Window:QWidget {
    explicit Window(QWidget* page,QRect at=QRect(8,194,1380,768)){setObjectName("host");setStyleSheet("#host{background:#020e14;}");resize(1396,1009);page->setParent(this);page->setGeometry(at);show();play();}
};
// The new calls, when this version has them: the same test then runs on the code of before and shows what it lacked.
template<class V> void openKept(V& view,const QString& genesis){if constexpr(requires{view.openKept(genesis);})view.openKept(genesis);}
template<class P> void flush(P& page){if constexpr(requires{page.flush();})page.flush();}

BlockLifeView* sceneOf(QWidget& page){return static_cast<BlockLifeView*>(page.findChild<QWidget*>("pgn-explorer-life"));}
void click(QTableWidget* list,int height){for(int row=0;row<list->rowCount();++row)if(list->item(row,0)->text().toInt()==height){emit list->cellClicked(row,0);return;}throw std::runtime_error("block not listed");}
bool tilesRead(QWidget& page){const auto tiles=page.findChildren<QPushButton*>("pgn-explorer-tile");return !tiles.isEmpty()&&!tiles.first()->accessibleName().contains("Reading");}

void lifeOfTheBlock(){
    Node node;node.fill();
    BlockExplorerView* view=new BlockExplorerView(node.services(),nullptr,"test");Window window(view);
    view->wantRewards();view->presentSnapshot(node.snapshot());check(until([&]{return !view->rewardsReading()&&tilesRead(*view);}),"the newest block is not read");
    auto* list=view->findChild<QTableWidget*>("pgn-native-network-blocks");auto* payees=view->findChild<QTableWidget*>("pgn-explorer-payees");auto* scene=sceneOf(*view);auto* parts=view->findChild<QTabWidget*>("pgn-explorer-detail-tabs");
    check(!BlockLifeView::calm(),"fixture: this style asks for no animation");
    for(int k=0;k<Payees.size();++k){const int height=40-k,paid=Payees[k];
        click(list,height==40?39:height);play(60);if(height==40)click(list,40);
        check(until([&]{return payees->rowCount()==paid&&tilesRead(*view);}),QString("%1 miners paid: the block is not read").arg(paid));play(60);
        const auto what=QString("%1 miners paid, %2 x %3 for the parts of the block").arg(paid).arg(parts->width()).arg(parts->height());
        check(scene->isVisible()&&scene->height()>=BlockLifeView::LeastHeight,what+": the life of the block does not show");
        check(scene->life().height==height&&scene->moving(),what+": it does not play at the click");
        check(payees->isVisible()&&payees->viewport()->height()>=payees->verticalHeader()->defaultSectionSize(),what+": the table lost its richest miner");
        if(payees->viewport()->height()<paid*payees->verticalHeader()->defaultSectionSize())check(payees->verticalScrollBar()->maximum()>0,what+": the miners cut off cannot be reached");
        check(payees->verticalScrollBar()->maximum()==0||payees->verticalHeader()->length()-payees->viewport()->height()>=payees->verticalHeader()->defaultSectionSize()/2,what+": a scroll bar for a few pixels");
        shoot(window,QString("bloc-%1-mineurs").arg(paid));}
    // The coins of the rosettes show on every line that has some, whatever the number of rosettes.
    {const auto option=[&]{QStyleOptionViewItem o;o.initFrom(list);o.font=list->font();return o;}();for(int row=0;row<list->rowCount();++row){const auto index=list->model()->index(row,3);
        check(list->columnWidth(3)>=list->itemDelegateForColumn(3)->sizeHint(option,index).width(),QString("block %1: its rosettes hide their coins").arg(list->item(row,0)->text()));}}
    // Every coin, one line each: the same animation is one click away, on the same line.
    const auto chipOf=[&]{return view->findChild<QPushButton*>("pgn-explorer-paid-life");};
    auto* coins=view->findChild<QPushButton*>("pgn-explorer-paid-every-coin");coins->click();play();
    check(scene->isVisible()||(chipOf()&&chipOf()->isVisible()&&chipOf()->isEnabled()),"every coin chosen: nothing leads to the life of the block");
    if(chipOf()){chipOf()->click();play();check(scene->isVisible()&&scene->moving()&&scene->height()>200,"the chip does not open and play the life of the block");shoot(window,"pastille-block-life");
        click(list,37);check(until([&]{return scene->life().height==37;})&&scene->isVisible()&&scene->moving(),"with the chip chosen, another block does not play");
        view->findChild<QPushButton*>("pgn-explorer-paid-by-miner")->click();play();check(payees->isVisible(),"By miner does not bring the miners back");}
    // A window really too small: the chip opens it.
    view->setGeometry(8,194,1040,520);play(80);
    if(!scene->isVisible()){auto* chip=chipOf();check(chip&&chip->isVisible(),"a small window: nothing leads to the life of the block");if(chip){chip->click();play();check(scene->isVisible()&&scene->moving(),"a small window: the chip does not play it");
        check(scene->height()>=BlockLifeView::LeastHeight,QString("a small window: the chip leaves %1 pixels to the animation").arg(scene->height()));shoot(window,"petite-fenetre");view->findChild<QPushButton*>("pgn-explorer-paid-by-miner")->click();play(80);
        check(view->findChild<QFrame*>("pgn-explorer-gold")->height()>50&&view->findChild<QPushButton*>("pgn-explorer-tile")->height()>40,"a small window: By miner does not bring the Gold and the tiles back");}}
    view->setGeometry(8,194,1380,768);play();
    // The reader looks at the transactions: the next block keeps that part, and its life plays when they come back to who was paid.
    parts->setCurrentIndex(1);click(list,36);check(until([&]{return scene->life().height==36;}),"block 36 is not read");play(3200);parts->setCurrentIndex(2);play();
    check(scene->isVisible()&&scene->moving(),"a block opened on another part never plays its life");
}

// ---- Closed, then opened again ----
QJsonObject workPage(const Node& node,int total){
    QJsonArray leases,reports,audits;const auto now=QDateTime::currentSecsSinceEpoch();
    for(int n=0;n<4;++n){const auto request=id(50000+n);QJsonObject lease{{"request",request},{"ticket_request",request},{"ticket_number",QString::number(9000+n)},{"start","1500"+QString::number(9000+n)+"250000000000"},{"end","1500"+QString::number(9000+n)+"500000000000"},
            {"miner_script",miner(n)},{"source","gateway_pending"},{"state",n<2?"assigned":"reported"},{"issued_time",now-300-n},{"deadline_time",now+6900-n}};
        if(n>=2){lease.insert("report_root",id(60000+n));reports.append(QJsonObject{{"request_id",request},{"report_root",id(60000+n)}});
            audits.append(QJsonObject{{"request_id",request},{"audited",false},{"jobs",QJsonArray{QJsonObject{{"slot",0},{"attempt",0},{"state","committed"},{"actor",miner(5)}},QJsonObject{{"slot",1},{"attempt",0},{"state","assigned"},{"actor",miner(6)}}}}});}
        leases.append(lease);}
    for(int h=39;h>32;--h)for(int k=0;k<5;++k){const auto request=id(h*10+k);
        leases.append(QJsonObject{{"request",request},{"ticket_request",request},{"ticket_number",QString::number(1000+h*10+k)},{"start","1500"+QString::number(1000+h*10+k)+"250000000000"},{"end","1500"+QString::number(1000+h*10+k)+"500000000000"},{"miner_script",miner(k)},
            {"report_root",id(90000+h*10+k)},{"settlement_height",h},{"issued",h-1},{"issued_time",node.time(h)-900+k},{"audited",true}});
        reports.append(QJsonObject{{"request_id",request},{"report_root",id(90000+h*10+k)},{"gold",k==0},{"height",h},{"block",node.hash(h)}});
        audits.append(QJsonObject{{"request_id",request},{"audited",true},{"jobs",QJsonArray{QJsonObject{{"slot",0},{"attempt",0},{"state","passed"},{"actor",miner(k+1)}},QJsonObject{{"slot",1},{"attempt",0},{"state","passed"},{"actor",miner(k+2)}}}}});}
    return {{"genesis",Genesis},{"bestblockhash",node.hash(node.tip)},{"height",node.tip},{"active_lease_count",total},{"leases",leases},{"reports",reports},{"audits",audits}};
}
// Horizon, as main.cpp wires tab 02 to the Explorer and to the page it keeps.
struct Horizon {
    Node& node;QString file;BlockExplorerView* explorer;NetworkWorkView* work;std::shared_ptr<RememberedWorkPage> kept;std::unique_ptr<Window> page,chain;int empties{};
    int total{5921};
    Horizon(Node& n,const QString& keptFile,bool waitingAnswers=true):node(n),file(keptFile){
        kept=std::make_shared<RememberedWorkPage>(file,true);explorer=new BlockExplorerView(node.services(),nullptr,"test");explorer->setMiningIdentity("tpgn1q0f72mhnxda6sm8tw96df3g90laap0d0spga63j");
        work=new NetworkWorkView([this](int,NetworkWorkView::Result done){if(!node.answers)return done({},"Core is unavailable");const auto page=workPage(node,total);kept->keep(page,QDateTime::currentSecsSinceEpoch());done(page,{});},[](const QString&,NetworkWorkView::Result done){done({},"Core is unavailable");});
        work->initialPageReady=[this](const QJsonObject&){return node.answers;};work->rosettesExpected=true;
        work->readRewardsBatch=[this](const QStringList& numbers,const QStringList& requests,std::function<void(NetworkWorkView::RewardsBatch)> done){
            explorer->readTicketsRewards(numbers,requests,[done](QHash<QString,rewards::RewardStore::Ticket> paid,QHash<QString,QList<qint64>> golds,bool read){NetworkWorkView::RewardsBatch b;b.read=read;b.golds=std::move(golds);
                for(auto it=paid.cbegin();it!=paid.cend();++it){NetworkWorkView::TicketRewards out;out.counts=it->counts;out.goldMerit=it->goldMerit;out.goldGap=it->goldGap;b.rewards.insert(it.key(),out);}done(b);});};
        // The rosettes found and not paid yet, from this node's own file: it is read once Horizon knows what is already paid.
        work->readWaitingRosettes=[this,waitingAnswers](const QJsonArray& leases,std::function<void(QHash<QString,QList<int>>)> done){if(!waitingAnswers)return;explorer->readWaitingRosettes(node.folder.filePath("publications.sqlite"),leases,std::move(done));};
        explorer->onRewardsRead=[this]{work->rewardsRead();};work->onShown=[this]{explorer->wantRewards();};work->onChainTip=[this](int tip){explorer->followTip(tip);};
        const auto shown=[this]{work->showKept(kept->alone(Genesis,QDateTime::currentSecsSinceEpoch()));};kept->whenRead(shown);openKept(*explorer,Genesis);explorer->wantRewards();
        page=std::make_unique<Window>(work,QRect(8,140,1380,822));chain=std::make_unique<Window>(explorer);
    }
    void refresh(){work->findChild<QPushButton*>("pgn-work-refresh")->click();}
    void close(){flush(*kept);QThreadPool::globalInstance()->waitForDone();chain.reset();page.reset();play(20);}
    QTableWidget* table()const{return work->findChild<QTableWidget*>("pgn-network-ticket-table");}
    QString summary()const{return static_cast<QLabel*>(work->findChild<QWidget*>("pgn-work-summary"))->text().remove(QRegularExpression("<[^>]*>"));}
    // One line for each ticket: everything its cells say, but the hour that runs.
    QStringList rows()const{QStringList out;auto* t=table();for(int row=0;row<t->rowCount();++row){QStringList cells;for(const int c:{0,1,2,3,4,5,7}){const auto* it=t->item(row,c);if(!it){cells<<"none";continue;}
                cells<<it->text()+it->data(Qt::AccessibleTextRole).toString()+it->data(Qt::AccessibleDescriptionRole).toString();
                if(c==7){cells<<it->data(gapRosetteMeritRole).toString();for(const int role:{int(gapRosetteCountsRole),int(gapRosetteWaitingRole)}){QStringList n;for(const auto& v:it->data(role).toList())n<<v.toString();cells<<n.join('/');}}}out<<cells.join(" | ");}return out;}
    int rosettes()const{int n=0;auto* t=table();for(int row=0;row<t->rowCount();++row)if(const auto* it=t->item(row,7)){for(const auto& v:it->data(gapRosetteCountsRole).toList())n+=v.toInt();for(const auto& v:it->data(gapRosetteWaitingRole).toList())n+=v.toInt();}return n;}
    int merits()const{int n=0;auto* t=table();for(int row=0;row<t->rowCount();++row)if(const auto* it=t->item(row,7))n+=!it->data(gapRosetteMeritRole).toString().isEmpty();return n;}
};
QStringList texts(QTableWidget* t){QStringList out;for(int row=0;row<t->rowCount();++row){QStringList cells;for(int c=0;c<t->columnCount();++c)cells<<(t->item(row,c)?t->item(row,c)->text()+[&]{QStringList n;for(const auto& v:t->item(row,c)->data(Qt::UserRole+1).toList())n<<v.toString();return n.join('/');}():QString());out<<cells.join('|');}return out;}
QStringList tiles(BlockExplorerView& v){QStringList out;for(auto* tile:v.findChildren<QPushButton*>("pgn-explorer-tile"))if(tile->isVisibleTo(&v))out<<tile->accessibleName();return out;}
QString mode(const char* name){return QString("pgn-explorer-mode-")+name;}

// The node's own file of rosettes: ticket 9002, handed in and in audit, found a Bronze nobody paid yet.
void keepWaiting(const Node& node){
    sqlite3* raw{};if(sqlite3_open(node.folder.filePath("publications.sqlite").toUtf8().constData(),&raw)!=SQLITE_OK)throw std::runtime_error("fixture file");
    {const rewards::SqlBase db(raw);rewards::SqlQuery q(db);
     for(const auto* sql:{"CREATE TABLE compact_gold_rosette_claims(genesis TEXT,entry BLOB)","CREATE TABLE compact_gold_rosette_reserve(genesis TEXT,entry BLOB)"})if(!q.exec(sql))throw std::runtime_error("fixture tables");
     if(!q.prepare("INSERT INTO compact_gold_rosette_claims(genesis,entry) VALUES(?,?)"))throw std::runtime_error("fixture insert");q.bindValue(0,Genesis);q.bindValue(1,waitingClaim(id(50002),"15009002300000000001",1170));if(!q.exec())throw std::runtime_error("fixture row");}
    sqlite3_close_v2(raw);
}

void openedAgain(){
    Node node;node.fill();keepWaiting(node);const auto file=node.folder.filePath("last-ticket-page.json");
    QStringList before,rewardsBefore,minersBefore,blocksBefore,tilesBefore;QString summaryBefore;int found=0;
    const auto open=[](Horizon& h,const char* name){h.explorer->findChild<QPushButton*>(mode(name))->click();play(80);};
    {Horizon first(node,file);first.explorer->presentSnapshot(node.snapshot());first.refresh();
     check(until([&]{return !first.explorer->rewardsReading()&&first.rosettes()>0&&first.merits()>0&&tilesRead(*first.explorer);}),"fixture: the first session never shows its rosettes");play(300);
     before=first.rows();found=first.rosettes();summaryBefore=first.summary();tilesBefore=tiles(*first.explorer);blocksBefore=texts(first.explorer->findChild<QTableWidget*>("pgn-native-network-blocks"));
     check(before.filter("0/0/1/0").size()+before.filter("0/1/0/0").size()+before.filter("0/0/0/1").size()>0,"fixture: no rosette waits");
     open(first,"rewards");until([&]{return texts(first.explorer->findChild<QTableWidget*>("pgn-explorer-rewards")).filter("|0014").isEmpty();});rewardsBefore=texts(first.explorer->findChild<QTableWidget*>("pgn-explorer-rewards"));open(first,"miners");minersBefore=texts(first.explorer->findChild<QTableWidget*>("pgn-explorer-miners"));
     check(!rewardsBefore.isEmpty()&&!minersBefore.isEmpty()&&summaryBefore.contains("5921"),"fixture: the first session shows nothing ("+summaryBefore+")");shoot(*first.page,"onglet-02-avant-fermeture");first.close();}
    // Opened again while the node starts: nothing answers.
    node.answers=false;const auto sizeBefore=QFileInfo(node.folder.filePath(Genesis.left(16)+"-rewards.sqlite")).lastModified();
    {Horizon second(node,file);second.explorer->presentSnapshot({},"The node is starting");  // what a node says while it starts: before the disk is read, and after
     until([&]{return second.rows()==before;},3000);second.explorer->presentSnapshot({},"The node is starting");const auto after=second.rows();
     check(after.size()==before.size(),QString("tab 02 at opening: %1 rows instead of %2").arg(after.size()).arg(before.size()));
     int differ=0;QString example;for(int i=0;i<std::min(after.size(),before.size());++i)if(after[i]!=before[i]&&!differ++)example=before[i]+"  ->  "+after[i];
     check(differ==0,QString("tab 02 at opening: %1 rows differ from those before closing: %2").arg(differ).arg(example));
     check(second.rosettes()==found,QString("tab 02 at opening: %1 rosettes instead of %2").arg(second.rosettes()).arg(found));
     check(second.summary().contains("5921"),"tab 02 at opening: the count of tickets is gone: "+second.summary());
     shoot(*second.page,"onglet-02-ouverture");
     auto& view=*second.explorer;until([&]{return tilesRead(view)&&tiles(view)==tilesBefore;},1500);
     check(texts(view.findChild<QTableWidget*>("pgn-native-network-blocks"))==blocksBefore,"the Explorer at opening: the blocks are not those before closing");
     check(tiles(view)==tilesBefore,"the Explorer at opening: the tiles of the block are not those before closing: "+tiles(view).join(" ; "));
     check(view.findChild<QTableWidget*>("pgn-explorer-payees")->rowCount()==2&&sceneOf(view)->life().height==40,"the Explorer at opening: Paid here and the life of the block are empty");shoot(*second.chain,"explorateur-ouverture");
     open(second,"rewards");until([&]{return texts(view.findChild<QTableWidget*>("pgn-explorer-rewards"))==rewardsBefore;},1500);{const auto now=texts(view.findChild<QTableWidget*>("pgn-explorer-rewards"));QString other;for(int i=0;i<std::min(now.size(),rewardsBefore.size());++i)if(now[i]!=rewardsBefore[i]){other=rewardsBefore[i]+"  ->  "+now[i];break;}check(now==rewardsBefore,QString("the Explorer at opening: the rewards are not those before closing (%1 rows for %2): ").arg(now.size()).arg(rewardsBefore.size())+other);}
     open(second,"miners");until([&]{return texts(view.findChild<QTableWidget*>("pgn-explorer-miners"))==minersBefore;},1500);check(texts(view.findChild<QTableWidget*>("pgn-explorer-miners"))==minersBefore,"the Explorer at opening: the ranking of the miners is not the one before closing");
     check(QFileInfo(node.folder.filePath(Genesis.left(16)+"-rewards.sqlite")).lastModified()==sizeBefore,"the file was written before the chain confirmed it");
     // The node answers: at no moment is a rosette, a merit or a row missing.
     node.answers=true;node.tip=41;node.coinbases=0;int least=second.rosettes(),rows=after.size();view.presentSnapshot(node.snapshot());second.refresh();QElapsedTimer clock;clock.start();
     while(clock.elapsed()<1500){QApplication::processEvents(QEventLoop::AllEvents,2);least=std::min(least,second.rosettes());rows=std::min<int>(rows,second.table()->rowCount());}
     check(least==found&&rows==before.size(),QString("the first answer of the node empties cells: %1 rosettes of %2, %3 rows").arg(least).arg(found).arg(rows));
     check(node.coinbases==1&&!view.rewardsReading(),QString("the blocks kept were read again (%1)").arg(node.coinbases));check(second.summary()=="5921 tickets on the network","the count is not the node's: "+second.summary());
     open(second,"blocks");play(200);check(view.findChild<QTableWidget*>("pgn-native-network-blocks")->item(0,0)->text()=="41"&&view.findChild<QLabel*>("pgn-explorer-detail-title")->text()=="Block 41","the newest block of the node does not replace the one kept: "+tiles(view).join(" ; "));second.close();}
    // The chain is no longer the one kept: what was kept leaves as soon as the node says so.
    node.answers=false;
    {Horizon third(node,file);play(500);const int kept=third.rosettes();check(kept>0,"tab 02 at the third opening is empty");node.answers=true;node.branch='b';node.coinbases=0;third.explorer->presentSnapshot(node.snapshot());third.refresh();
     check(until([&]{return node.coinbases>=41&&!third.explorer->rewardsReading();},8000),"another branch is not read again");play(200);
     check(third.merits()==0,QString("merits of an abandoned branch are still shown (%1)").arg(third.merits()));third.close();}
}
// Alex 26 Dec 2026: « je viens de chercher le bloc 814 […] je m'attends à ce que ça me pointe sur la ligne, en première position,
// dans la bonne page ». Whatever leads to a block, the list opens on its row, the first one, highlighted.
void lookedFor(){
    Node node;node.fill();node.tip=40;auto* view=new BlockExplorerView(node.services(),nullptr,"test");Window window(view);view->wantRewards();view->presentSnapshot(node.snapshot());play(300);
    auto* list=view->findChild<QTableWidget*>("pgn-native-network-blocks");auto* search=view->findChild<QLineEdit*>("pgn-explorer-search");auto* pager=static_cast<TablePager*>(view->findChild<QWidget*>("pgn-explorer-pager"));check(list&&search&&pager,"the list, the search or the pager is missing");if(!list||!search||!pager)return;
    const auto first=[&]{return list->item(0,0)?list->item(0,0)->text():QString();};const auto chosen=[&]{const auto rows=list->selectionModel()->selectedRows();return rows.size()==1?rows.first().row():-1;};
    const auto lookFor=[&](const QString& text){search->setText(text);QKeyEvent enter(QEvent::KeyPress,Qt::Key_Return,Qt::NoModifier);QApplication::sendEvent(search,&enter);play(200);};
    const auto pageShown=[&]{auto* field=pager->findChild<QLineEdit*>("pgn-work-page-input");return field?field->text():QString();};
    list->verticalScrollBar()->setValue(list->verticalScrollBar()->maximum());lookFor("12");
    check(first()=="12"&&chosen()==0,QString("block 12 is not the first row, highlighted (first %1, highlighted %2)").arg(first()).arg(chosen()));check(list->verticalScrollBar()->value()==0,"the list stays scrolled away from the block looked for");check(pageShown()=="2","the pager is on page "+pageShown()+", not on the one of the block");shoot(window,"block-looked-for");
    {QStringList said;for(auto* label:view->findChildren<QLabel*>())said<<label->text();check(!said.filter("Verified native block").isEmpty(),"the line below no longer speaks of the block");}
    node.tip=40;view->presentSnapshot(node.snapshot());play(100);check(first()=="12","a live snapshot takes the list away from the block looked for");
    pager->onPage(0);play(200);check(first()=="40","the first page does not start with the newest block");
    lookFor("38");check(first()=="38"&&chosen()==0,"a block of the first page is not brought to the first row");pager->onPage(0);play(200);
    lookFor(node.hash(9));check(first()=="9"&&chosen()==0,"a block looked for by its hash is not the first row");
    pager->onPage(0);play(200);view->findChild<QPushButton*>("pgn-explorer-scope-mine")->click();play(200);lookFor("20");check(first()=="20"&&chosen()==0&&view->findChild<QPushButton*>("pgn-explorer-scope-all")->isChecked(),"a block looked for among my own does not open the whole list");
    // A date keeps its own way: its first block in the middle, with what came just before and just after.
    search->setText(QDateTime::fromSecsSinceEpoch(node.time(1)).toString("yyyy-MM-dd"));{QKeyEvent enter(QEvent::KeyPress,Qt::Key_Return,Qt::NoModifier);QApplication::sendEvent(search,&enter);play(500);}check(chosen()>0&&list->item(chosen(),0)->text()=="1","a date no longer opens its first block among its neighbours ("+first()+")");
    lookFor("40");check(first()=="40"&&chosen()==0,"the newest block is not the first row");
    const auto held=first();emit list->cellClicked(6,0);play(200);check(first()==held&&chosen()==6,"a click on a row moves the list");
    lookFor("16");view->findChild<QPushButton*>("pgn-explorer-next-block")->click();play(200);check(first()=="17"&&chosen()==0,"the next block, outside of the page, does not bring its page");
    view->findChild<QPushButton*>("pgn-explorer-previous-block")->click();play(200);check(first()=="17"&&chosen()==1,"the previous block, already in the list, moves it");
}
// A node still far behind the blocks kept: they stay while it agrees with them, and hide when it does not.
void catchingUp(){
    Node node;node.fill();
    for(const char branch:{'a','b'}){node.answers=false;node.branch='a';auto* view=new BlockExplorerView(node.services(),nullptr,"test");Window window(view);openKept(*view,Genesis);view->wantRewards();view->findChild<QPushButton*>(mode("miners"))->click();play(300);
        auto* list=view->findChild<QTableWidget*>("pgn-explorer-miners");check(list->rowCount()>0,"nothing kept is shown before the node answers");
        {QStringList said;for(auto* label:view->findChildren<QLabel*>())said<<label->text();check(said.filter("next Gold fills it \u00b7").isEmpty(),"a number of waiting rosettes is given before the node answered: it is the one of the last closing");}
        node.answers=true;node.tip=35;node.branch=branch;node.coinbases=0;view->presentSnapshot(node.snapshot());play(500);
        check((list->rowCount()>0)==(branch=='a'),branch=='a'?"a node still catching up empties what is kept":"a node on another branch leaves what was kept on the screen");check(node.coinbases==0,"a node still catching up reads the chain again");node.tip=40;
        // At the height of what is kept there is no new block to read: the words of a reading must leave all the same.
        if(branch=='a'){view->presentSnapshot(node.snapshot());play(800);QStringList said;for(auto* label:view->findChildren<QLabel*>())said<<label->text();
            check(node.coinbases==0&&said.filter("reading the rewards").isEmpty()&&!said.filter("next Gold fills it").isEmpty(),"the pot says that the rewards are still being read, when they are");}}
}
}

// On a COPY of the file of a real Horizon (PGN_REWARDS_COPY, PGN_REWARDS_GENESIS): how long until it shows, and how long the
// interface is held. Nothing answers for the node.
void realCopy(){
    const auto folder=qEnvironmentVariable("PGN_REWARDS_COPY"),genesis=qEnvironmentVariable("PGN_REWARDS_GENESIS");if(folder.isEmpty())return;
    Node node;node.answers=false;auto services=node.services();services.rewardsDirectory=folder;auto* view=new BlockExplorerView(services,nullptr,"test");Window window(view);
    if constexpr(requires{view->openKept(genesis);}){view->findChild<QPushButton*>(mode("miners"))->click();auto* list=view->findChild<QTableWidget*>("pgn-explorer-miners");
        QElapsedTimer clock,step;clock.start();qint64 longest=0,shown=-1;view->openKept(genesis);view->wantRewards();
        while(clock.elapsed()<5000){step.start();QApplication::processEvents(QEventLoop::AllEvents,2);longest=std::max(longest,step.elapsed());if(shown<0&&list->rowCount()>0)shown=clock.elapsed();}
        check(shown>=0,"the real file shows nothing");std::cout<<"REAL "<<list->rowCount()<<" miners shown after "<<shown<<" ms, longest hold of the interface "<<longest<<" ms"<<std::endl;}
}

int main(int argc,char** argv){
    QApplication app(argc,argv);QCoreApplication::setOrganizationName("pgn-tests");QCoreApplication::setApplicationName("opening-memory");QFont font("Segoe UI");font.setPixelSize(13);app.setFont(font);
    if(argc>1){pictures=QString::fromLocal8Bit(argv[1]);QDir().mkpath(pictures);}if(argc>2)prefix=QString::fromLocal8Bit(argv[2]);
    for(const auto& [name,part]:{std::pair{"the life of a block",&lifeOfTheBlock},std::pair{"opened again",&openedAgain},std::pair{"looked for",&lookedFor},std::pair{"catching up",&catchingUp},std::pair{"a copy of a real file",&realCopy}}){const int was=failures;
        try{part();}catch(const std::exception& fault){++failures;std::cout<<"FAIL "<<name<<": "<<fault.what()<<std::endl;}std::cout<<"PART "<<name<<": "<<failures-was<<" failures"<<std::endl;}
    std::cout<<(failures?"FAIL ":"PASS ")<<checks<<" checks, "<<failures<<" failures"<<std::endl;return failures?1:0;
}
