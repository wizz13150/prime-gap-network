#include <QCryptographicHash>
// Rewards of the block explorer: the reading of read_awards (horizon_range_awards.py) on synthetic coinbases.
// Two Gold blocks: the first publishes three rosette claims, the second pays them from the pots of their colours.
#include "header_fit.h"
#include "social/social_chain_cards.h"
#include "ui/block_explorer_view.h"
#include "wallet/public_work_snapshot.h"
#include <QTemporaryDir>
#include <iostream>
#include <stdexcept>
using namespace pgn::ui;
using rewards::Kind;
static void require(bool okay,const char* why){if(!okay)throw std::runtime_error(why);}
static QByteArray compact(quint64 n){return rewards::detail::compactSize(n);}
static QByteArray little(quint64 v,int bytes){QByteArray out;for(int i=0;i<bytes;++i)out.append(char((v>>(8*i))&0xff));return out;}
static QByteArray push(const QByteArray& data){
    if(data.size()<=75)return QByteArray(1,char(data.size()))+data;
    if(data.size()<=255)return QByteArray(1,char(0x4c))+char(data.size())+data;
    return QByteArray(1,char(0x4d))+little(quint64(data.size()),2)+data;
}
static QByteArray opReturn(const QByteArray& tag,const QByteArray& payload){return QByteArray(1,char(0x6a))+push(tag)+push(payload);}
static QByteArray p2wpkh(char fill){return QByteArray::fromHex("0014")+QByteArray(20,fill);}
static QByteArray coinbase(const QVector<QPair<qint64,QByteArray>>& outputs){
    QByteArray raw=little(2,4)+compact(1)+QByteArray(32,0)+little(0xffffffff,4)+compact(4)+QByteArray("\x01\x02\x03\x04",4)+little(0xffffffff,4)+compact(quint64(outputs.size()));
    for(const auto& [value,script]:outputs)raw+=little(quint64(value),8)+compact(quint64(script.size()))+script;
    return raw+little(0,4);
}
static QByteArray integer(const QString& decimal){const auto raw=rewards::detail::bigEndian(decimal);return compact(quint64(raw.size()))+raw;}
static QByteArray claim(char request,const QString& lower,quint64 gap){
    const QByteArray evidence=QByteArray("PGN certified gap V1",21)+integer(lower)+integer(QString::number(gap));
    return QByteArray(32,request)+little(0,4)+compact(0)+compact(0)+compact(1)+QByteArray(1,'s')+compact(quint64(evidence.size()))+evidence;
}
int main(int argc,char** argv){qputenv("QT_QPA_PLATFORM","offscreen");QApplication app(argc,argv);
    constexpr qint64 Coin=10000000000LL;
    // The policy of the genesis coinbase: era, Gold, Silver, Bronze, Rust, Quadrigantium bonus and its merit.
    QByteArray policy(1,char(1));policy+=little(1000,4)+little(0,4)+little(171*Coin,8)+little(64*Coin,8)+little(32*Coin,8)+little(8*Coin,8)+little(0,8)+little(1000*Coin,8)+little(40*65536,4);
    require(policy.size()==61,"policy fixture size");
    const auto parsed=rewards::policyFromGenesis(coinbase({{0,opReturn("PGNTESTNET-REWARDS-1",policy)}}));
    require(parsed&&parsed->era==1000&&parsed->gold==171*Coin&&parsed->silver==64*Coin&&parsed->bronze==32*Coin&&parsed->rust==8*Coin&&parsed->exceptional==1000*Coin&&parsed->exceptionalTarget==40u*65536,"genesis policy misread");
    require(!rewards::policyFromGenesis(coinbase({{0,opReturn("PGNTESTNET-REWARDS-1",policy.left(60))}})),"short policy accepted");
    // Reports: B owns tickets 7 and 8, C owns ticket 9; all were audited under the target of block 1 (merit 28).
    rewards::ReportBook book;const QString b=QString::fromLatin1(p2wpkh('b').toHex()),c=QString::fromLatin1(p2wpkh('c').toHex());
    const auto request=[](char fill){return QString::fromLatin1(QByteArray(32,fill).toHex());};
    QJsonArray leases,reports,audits;
    for(const auto& [fill,number,owner]:{std::tuple{'\x11',"7",b},std::tuple{'\x22',"8",b},std::tuple{'\x33',"9",c}}){
        leases.append(QJsonObject{{"request",request(fill)},{"ticket_number",number},{"start","150000000000000000000"},{"end","150000250000000000000"}});
        reports.append(QJsonObject{{"request_id",request(fill)},{"miner_script",owner},{"ticket",QString(64,'e')},{"height",1},{"state","audits_passed"},{"scientific_accepted",true}});
        audits.append(QJsonObject{{"request_id",request(fill)},{"audited",true},{"details_root",QString(64,'d')},{"jobs",QJsonArray{QJsonObject{{"slot",0},{"state","passed"},{"issued",1},{"passed_height",1}},QJsonObject{{"slot",1},{"state","passed"},{"issued",1},{"passed_height",1}}}}});
    }
    book.addPage(QJsonObject{{"state",QJsonObject{{"leases",leases}}},{"reports",reports},{"audits",audits}});
    require(book.size()==3&&book.reports.value(request('\x33')).ticketNumber=="9"&&book.reports.value(request('\x11')).targetHeight==1,"report book misread");
    {rewards::ReportBook started;auto judged=audits;auto first=judged.at(0).toObject();first["ticket_target_height"]=5;judged[0]=first;
     started.addPage(QJsonObject{{"state",QJsonObject{{"leases",leases}}},{"reports",reports},{"audits",judged}});
     require(started.reports.value(request('\x11')).targetHeight==5&&started.reports.value(request('\x22')).targetHeight==1,"the target of the start of a ticket does not judge its rosettes");}
    // Tickets without a Gold, as CoreRuntime hands them over; ticket 2490 settled twice, without and with its Gold.
    {const auto id=[](char c){return QString(64,c);};const auto lease=[&](char r,const char* number,int height,bool gold){return QJsonObject{{"request",id(r)},{"gold",gold},{"ticket_number",number},{"start","150622250000000000000"},{"end","150622500000000000000"},{"settlement_height",height},{"report_root",id(r)},{"miner_script",b}};};
     const auto row=[&](char k,char r,int height,bool gold){QJsonObject o{{"request_id",id(k)},{"gold",gold},{"report_root",id(r)},{"height",height},{"miner_script",b},{"state","audits_passed"},{"scientific_accepted",true}};if(k!=r)o["ticket_request"]=id(r);return o;};
     const auto audit=[&](char k,char r){QJsonObject o{{"request_id",id(k)},{"audited",true},{"details_root",id('d')},{"jobs",QJsonArray{}}};if(k!=r)o["ticket_request"]=id(r);return o;};
     QJsonObject view{{"state",QJsonObject{{"leases",QJsonArray{lease('a',"2490",636,true),lease('a',"2490",635,false),lease('c',"2358",643,false)}}}},
         {"reports",QJsonArray{row('a','a',636,true),row('b','a',635,false),row('e','c',643,false)}},{"audits",QJsonArray{audit('a','a'),audit('b','a'),audit('e','c')}}};
     rewards::ReportBook raw;raw.addPage(view);require(raw.reports.value(id('e')).ticketNumber=="2358","a report without a Gold lost its ticket in Core's own page");
     require(pgn::wallet::bindNativeTicketRows(view,{}),"a ticket settled twice refuses its whole page");
     rewards::ReportBook bound;bound.addPage(view);require(bound.size()==3,"a report of the page is missing");
     for(const auto& [k,number]:{std::pair{'a',"2490"},std::pair{'b',"2490"},std::pair{'e',"2358"}})require(bound.reports.value(id(k)).ticketNumber==number&&!bound.reports.value(id(k)).start.isEmpty(),"a report without a Gold is kept without its ticket number");
     QSet<QString> rows;for(const auto& v:view.value("state").toObject().value("leases").toArray())rows.insert(v.toObject().value("request").toString());require(rows.size()==3,"two reports of one ticket share a row");}
    QHash<int,qint64> targets{{1,28*65536},{2,28*65536}};
    // ln(1.5e20) = 46.457: gap 1266 is merit 27.25 (Silver), 1220 is 26.26 (Bronze), 1174 is 25.27 (Rust).
    const QString lower="150000000000000000039";
    QByteArray claims=QByteArray("PGN/GOLD-ROSETTE-CLAIMS/1",26)+compact(3)+claim('\x11',lower,1266)+claim('\x22',lower,1220)+claim('\x33',lower,1174);
    rewards::Ledger ledger(*parsed);rewards::BlockRewards first,second;
    const auto block1=coinbase({{0,opReturn("PGNPROOF-UNAPPROVED-1","proof")},{0,opReturn("PGN-GOLD-ROSETTE-CLAIMS-1",claims)},{171*Coin,p2wpkh('a')}});
    require(ledger.add(1,QString(64,'1'),1700000000,block1,targets,book,&first),"first Gold refused");
    require(first.gold&&first.explained&&first.awards.size()==1&&first.awards[0].kind==Kind::Gold&&first.awards[0].coin==171*Coin,"first Gold misread");
    require(ledger.pendingClaims()==3,"claims of the first Gold are not waiting for the next one");
    // The second Gold pays the pots of two Golds: Silver 128, Bronze 64, Rust 16, each to its only claim.
    const auto block2=coinbase({{0,opReturn("PGNPROOF-UNAPPROVED-1","proof")},{171*Coin,p2wpkh('c')},{192*Coin,p2wpkh('b')},{16*Coin,p2wpkh('c')},{5*Coin,p2wpkh('f')}});
    const auto written=ledger;
    require(ledger.add(2,QString(64,'2'),1700000600,block2,targets,book,&second),"second Gold refused");
    // What a miner waits for is what the next Gold pays it, colour by colour.
    require(written.waiting({},{})==std::array<int,4>{1,1,1,0},"the waiting rosettes are not counted by colour");
    for(const auto& a:second.awards)if(a.kind==Kind::Silver||a.kind==Kind::Rust){const auto mine=written.waiting({a.owner},{});
        require(mine==(a.kind==Kind::Silver?std::array<int,4>{1,1,0}:std::array<int,4>{0,0,1}),"a miner is told the rosettes of another");
        if(!a.ticketNumber.isEmpty())require(written.waiting({},a.ticketNumber)[a.kind==Kind::Silver?0:2]==1,"the rosette of a ticket is not found");}
    require(written.waiting({"nobody"},{})==std::array<int,4>{},"a stranger waits for a rosette");
    require(second.explained,"rosette payments were not matched to their claims");
    QMap<Kind,qint64> paid;QHash<QString,QString> tickets;
    for(const auto& a:second.awards){paid[a.kind]+=a.coin;if(!a.ticketNumber.isEmpty())tickets[a.ticketNumber]=a.owner;}
    require(paid.value(Kind::Gold)==171*Coin&&paid.value(Kind::Silver)==128*Coin&&paid.value(Kind::Bronze)==64*Coin&&paid.value(Kind::Rust)==16*Coin,"pots were not shared as Core pays them");
    require(paid.value(Kind::Audit)==5*Coin,"a payment that is neither Gold nor rosette was not shown as audit pay");
    require(tickets.value("7")==b&&tickets.value("8")==b&&tickets.value("9")==c,"rosettes lost their tickets or owners");
    {QHash<Kind,int> rosettes;for(const auto& a:second.awards)++rosettes[a.kind];for(const auto& a:second.awards)if(a.kind==Kind::Silver||a.kind==Kind::Bronze||a.kind==Kind::Rust)require(a.shares==rosettes[a.kind]&&a.pot==paid[a.kind],"a rosette does not say its share of the pot");else require(!a.shares&&!a.pot,"a Gold or an audit claims a share of a pot");}
    for(const auto& a:second.awards)if(a.kind==Kind::Silver)require(a.claimedAt==1&&std::abs(a.merit-27.25)<0.01,"Silver rosette lost its claim block or merit");
    // A block whose rosette payment differs from its claims is marked, never hidden.
    rewards::Ledger wrong(*parsed);rewards::BlockRewards w1,w2;wrong.add(1,QString(64,'1'),0,block1,targets,book,&w1);
    wrong.add(2,QString(64,'2'),0,coinbase({{0,opReturn("PGNPROOF-UNAPPROVED-1","proof")},{171*Coin,p2wpkh('c')},{191*Coin,p2wpkh('b')},{16*Coin,p2wpkh('c')}}),targets,book,&w2);
    require(!w2.explained&&w2.problem.contains("rosette",Qt::CaseInsensitive),"an unexplained rosette payment was accepted");
    // A claim of a report the book does not know asks for the tickets again, without changing the ledger.
    rewards::Ledger early(*parsed);rewards::BlockRewards e1;rewards::ReportBook empty;
    require(!early.add(1,QString(64,'1'),0,block1,targets,empty,&e1)&&early.height()==0,"an unknown report did not ask for the tickets again");
    // Three equal claims of one colour share the pot; the first ones in gap-identity order take the remainder.
    QByteArray three=QByteArray("PGN/GOLD-ROSETTE-CLAIMS/1",26)+compact(3)+claim('\x11',lower,1174)+claim('\x22',"150000000000000000067",1174)+claim('\x33',"150000000000000000093",1174);
    rewards::Ledger split(*parsed);rewards::BlockRewards s1,s2;
    split.add(1,QString(64,'1'),0,coinbase({{0,opReturn("PGNPROOF-UNAPPROVED-1","p")},{0,opReturn("PGN-GOLD-ROSETTE-CLAIMS-1",three)},{171*Coin,p2wpkh('a')}}),targets,book,&s1);
    const qint64 pot=16*Coin;QVector<qint64> coins;
    split.add(2,QString(64,'2'),0,coinbase({{0,opReturn("PGNPROOF-UNAPPROVED-1","p")},{171*Coin,p2wpkh('a')},{pot/3+1+pot/3,p2wpkh('b')},{pot/3,p2wpkh('c')}}),targets,book,&s2);
    for(const auto& a:s2.awards)if(a.kind==Kind::Rust)coins<<a.coin;
    std::sort(coins.begin(),coins.end());
    require(coins.size()==3&&coins[0]==pot/3&&coins[2]==pot/3+1&&coins[0]+coins[1]+coins[2]==pot,"a shared pot lost or created a coin");
    // The blocks read are kept on disk, and the reading goes on from the last one (Alex 20 Dec 2026: three years of chain).
    {QTemporaryDir folder;const QString genesis(64,'5');rewards::Ledger one(*parsed);rewards::BlockRewards k1,k2;
     require(one.add(1,QString(64,'1'),1700000000,block1,targets,book,&k1),"kept block refused");
     using Store=rewards::RewardStore;const auto lookup=[](const Store& store,int height){return rewards::Ledger::Lookup{[&store,height](int h){return h==height?qint64(28*65536):store.target(h);},[&store](const QString& r){return store.report(r);},[&store](const QString& r){return store.ticketReports(r);}};};
     const QVector<rewards::Report> listed=book.reports.values();bool joined=true;
     {Store store;require(store.open(folder.path(),genesis,"policy")&&!store.last(),"a new store is not empty");
      require(store.beginReports()&&store.addReports(listed,&joined)&&!joined&&store.endReports(),"the first reports were not kept");
      require(store.add(k1,28*65536,one.save()),"a block was not kept");}
     Store again;require(again.open(folder.path(),genesis,"policy"),"the store does not open again");const auto kept=again.last();
     require(kept&&kept->height==1&&kept->hash==QString(64,'1')&&again.target(1)==28*65536&&again.target(2)<0&&again.block(1,kept->hash)&&!again.block(1,QString(64,'9'))&&again.block(1,kept->hash)->awards.size()==1&&again.block(1,kept->hash)->awards[0].coin==171*Coin,"a kept block changed");
     for(const auto& r:listed)require(again.report(r.request).ticketNumber==r.ticketNumber&&again.report(r.request).detailsRoot==r.detailsRoot&&(r.ticketRequest.isEmpty()||!again.ticketReports(r.ticketRequest).isEmpty()),"a kept report changed");
     require(again.ticketReports({}).isEmpty(),"reports without a ticket request were mixed up");
     rewards::Ledger resumed(*parsed);require(resumed.restore(kept->ledger)&&resumed.height()==1&&resumed.pendingClaims()==3,"the ledger was not restored");
     require(resumed.add(2,QString(64,'2'),1700000600,block2,lookup(again,2),&k2),"the block after a restart was refused");
     require(k2.explained&&k2.awards.size()==second.awards.size(),"a restart changed the next block");
     for(int i=0;i<k2.awards.size();++i)require(k2.awards[i].coin==second.awards[i].coin&&k2.awards[i].ticketNumber==second.awards[i].ticketNumber&&k2.awards[i].owner==second.awards[i].owner,"a restart changed a payment");
     require(!rewards::Ledger(*parsed).restore(kept->ledger.left(20)),"a cut ledger was accepted");
     // What the views read: the rows, the sums and one ticket, each equal to what the blocks say.
     require(again.add(k2,28*65536,resumed.save())&&!again.add(k2,28*65536,resumed.save()),"a block was refused, or counted twice");
     {qint64 rows=0,coins=0,mine=0,mineCoins=0;for(const auto& block:{k1,k2})for(const auto& a:block.awards){++rows;coins+=a.coin;if(a.owner==b){++mine;mineCoins+=a.coin;}}
      const auto all=again.totals(),his=again.totals({{b},{}});require(all.rows()==rows&&all.gold+all.rosette+all.audit==coins&&all.golds==2&&all.rosettes==3&&all.audits==1,"the sums of the chain are wrong");
      require(his.rows()==mine&&his.gold+his.rosette+his.audit==mineCoins,"the sums of a miner are wrong");
      {// Robert's ranges: Gold 8, Silver 4, Bronze 2, Rust 1, each reward of a report counted once, best first.
       QHash<QString,int> points,quadrigantium;QHash<QString,qint64> when;for(const auto& block:{k1,k2})for(const auto& a:block.awards){if(a.kind==rewards::Kind::Quadrigantium&&!a.request.isEmpty())++quadrigantium[a.request];if(const int n=Store::pointsOf(a.kind);n&&!a.request.isEmpty()){points[a.request]+=n;if(!when.contains(a.request))when[a.request]=block.time;}}
       const auto best=again.bestRanges(0,100);int last=1<<30;require(!best.isEmpty()&&best.size()==points.size(),"ranges are missing from the ranking");
       for(const auto& r:best){const auto report=again.report(r.request);require(r.points==points.value(r.request)&&r.points==8*r.counts[0]+4*r.counts[1]+2*r.counts[2]+r.counts[3]&&r.time==when.value(r.request)&&r.points<=last,"a range has wrong points, a wrong hour or a wrong place");
        require(r.start==report.start&&r.ticketNumber==report.ticketNumber,"a range lost its ticket");
        require(r.targetQ16==again.target(report.targetHeight),"a range lost the difficulty of its Gold");
        require(r.quadrigantium==quadrigantium.value(r.request),"a range miscounts its Quadrigantium rosettes");last=r.points;}
       require(again.bestRanges(0,1).size()==1&&again.bestRanges(best.last().time+(qint64(1)<<40),100).isEmpty(),"the ranges ignore their limit or their period");}
      const auto listedRows=again.page({},0,100);require(listedRows.size()==rows&&listedRows.first().height==2&&listedRows.last().height==1&&again.page({},2,1)[0].coin==listedRows[2].coin&&again.page({{b},{}},0,100).size()==mine&&again.page({{b,"nobody"},{}},0,100).size()==mine&&again.totals({{b,"nobody"},{}}).rows()==mine,"the rows are not the newest first, or lost some");
      require(again.page({{},{},Store::Group::Rosettes},0,100).size()==3&&again.page({{b},{},Store::Group::Audits},0,100).size()==again.totals({{b},{},Store::Group::Audits}).audits&&again.page({{},"7"},0,9).size()==1&&again.totals({{},"7"}).rows()==1,"a filter lists other rows");
      QList<int> seven{0,0,0,0};for(const auto& a:k2.awards)if(a.ticketNumber=="7")++seven[a.kind==Kind::Silver?1:a.kind==Kind::Bronze?2:a.kind==Kind::Rust?3:0];
      require(again.ticket("7").counts==seven&&again.ticket("7").goldMerit<0&&again.ticket("none").counts==QList<int>{0,0,0,0},"the rosettes of a ticket are wrong");
      {// Read beside the interface, by a thread of its own, while the store stays open.
       Store beside;require(!beside.openToRead({})&&beside.openToRead(again.file())&&beside.last()&&beside.last()->height==again.last()->height,"the store cannot be read beside the interface");
       QSet<QString> seven;for(const auto& a:k2.awards)if(a.ticketNumber=="7"&&a.gap>0&&(a.kind==Kind::Silver||a.kind==Kind::Bronze||a.kind==Kind::Rust))seven.insert(a.lower+":"+QString::number(a.gap));
       require(!seven.isEmpty()&&beside.paidRosettes("7")==seven&&again.paidRosettes("7")==seven&&again.paidRosettes("none").isEmpty(),"the paid rosettes of a ticket are wrong");
       {bool read=true;require(beside.paidRosettes("7",&read)==seven&&read,"a reading that worked is said to have failed");
        Store closed;read=true;require(closed.paidRosettes("7",&read).isEmpty()&&!read,"a store that cannot answer says nothing is paid");}
       require(!beside.beginReports(),"the reader beside the interface can write");}
      require(again.unexplained()==0,"an explained block is counted as unexplained");}
     {// The journal is moved into the file by another thread than the interface's: it stays short, and nothing is lost.
      QTemporaryDir place;Store store;require(store.open(place.path(),genesis,"policy")&&store.beginReports(),"fixture");qint64 longest=0,before=0,cut=0;
      for(int page=0;page<40;++page){QVector<rewards::Report> reports;
       for(int i=0;i<200;++i)reports.append({QString("%1").arg(page*200+i,64,10,QChar('0')),{},QString::number(i),b,QString(1000,'7'),{},"1","2",page,page});
       require(store.addReports(reports),"a page of reports was refused");const auto length=QFileInfo(store.file()+"-wal").size();longest=std::max(longest,length);cut+=length<before;before=length;QThreadPool::globalInstance()->waitForDone();}
      require(longest>Store::JournalBytes&&longest<4*Store::JournalBytes&&cut>0,"the journal is never moved into the file");
      require(QFileInfo(store.file()).size()>4*Store::JournalBytes/2&&store.endReports(),"the file did not receive the journal");
      const auto first=store.report(QString(64,'0')),last=store.report(QString("%1").arg(7999,64,10,QChar('0')));require(first.end=="2"&&last.end=="2","a report was lost with the journal");}
     {// Ticket 392, 22 Dec 2026: a range without a Gold is paid under the request of its ticket, and still finds its report.
      Store store;require(store.open({},genesis,"policy"),"fixture");const auto id=[](char c){return QString(64,c);};
      const auto report=[&](char request,char ticket,const char* number){rewards::Report r;r.request=id(request);if(ticket)r.ticketRequest=id(ticket);r.ticketNumber=number;r.owner=b;r.start="150097750000000000000";r.end="150098000000000000000";r.height=1;r.targetHeight=1;return r;};
      require(store.beginReports()&&store.addReports({report('a','b',"392"),report('c',0,"393")})&&store.endReports(),"fixture");
      rewards::BlockRewards block;block.height=1;block.hash=id('1');for(const char request:{'b','c','d'}){rewards::Award silver;silver.kind=Kind::Silver;silver.owner=b;silver.request=id(request);silver.merit=27.38;block.awards<<silver;}
      require(store.add(block,1802240,"l"),"fixture");QHash<QString,pgn::social::RankedRange> found;for(const auto& r:store.bestRanges(0,100))found.insert(r.request,r);require(found.size()==3,"a report doubled or hid a range");
      const auto byTicket=found.value(id('b')),byReport=found.value(id('c')),unknown=found.value(id('d'));
      require(byTicket.ticketNumber=="392"&&byTicket.start=="150097750000000000000"&&byTicket.targetQ16==1802240,"a range without a Gold lost its ticket, its start or its difficulty");
      require(byReport.ticketNumber=="393"&&byReport.targetQ16==1802240&&unknown.ticketNumber.isEmpty()&&unknown.targetQ16<0,"another range changed, or an unknown one was invented");}
     // The chat's cards read from a few Golds are those the whole list gives.
     {Store many;require(many.open({},genesis,"policy"),"fixture");QVector<pgn::social::ChainGold> whole;const double merits[]{28,31,29.5,30.2,33,32.9,33,34.25,27,36};
      for(int h=1;h<=40;++h){rewards::BlockRewards block;block.height=h;block.hash=QString::number(h).rightJustified(64,'0');block.gold=true;rewards::Award gold;gold.kind=Kind::Gold;gold.owner=QString::number(h*h%7);gold.request=block.hash;gold.ticketNumber=QString::number(h);gold.gap=1300+h;
       gold.merit=h<=10?merits[h-1]:h%9==0?36+h*0.01:28;block.awards<<gold;require(many.add(block,1,"l"),"fixture");whole.append({h,block.hash,0,gold.owner,gold.merit,{1,0,0,0},1300+h});}
      const auto all=pgn::social::chainCardsFromGolds(whole,{});QVector<pgn::social::ChainCard> expected,found;
      for(const auto* channel:{"golds","records-golds"}){expected=pgn::social::chainCardsOf(channel,all,5);found=pgn::social::chainCardsOf(channel,pgn::social::chainCardsFromGolds(many.cardGolds(6),{}),5);
       require(found.size()==5&&std::equal(found.begin(),found.end(),expected.begin(),expected.end(),[](const auto& a,const auto& b){return a.id==b.id&&a.text==b.text&&a.title==b.title&&a.beaten==b.beaten&&a.gap==b.gap&&a.rosettes==b.rosettes;}),channel);}}
     // A later pass over the reports ends at the first known one; a pass cut short is read again whole.
     {rewards::Report fresh;fresh.request="fresh";fresh.ticketNumber="99";
      require(again.beginReports()&&again.addReports({fresh,listed.first()},&joined)&&joined&&again.endReports(),"a later pass did not stop at the known reports");
      require(again.beginReports()&&again.addReports({fresh},&joined)&&joined,"a known report did not end the pass");
      rewards::Report newer=fresh;newer.request="newer";require(again.beginReports()&&again.addReports({newer},&joined)&&!joined,"an unknown report ended the pass");
      require(again.beginReports()&&again.addReports({fresh},&joined)&&!joined&&again.endReports()&&again.beginReports()&&again.addReports({fresh},&joined)&&joined&&again.endReports(),"after a pass cut short the list was not read whole, once");}
     // A Gold read before its report settled gets its ticket when the report comes.
     {rewards::BlockRewards late;late.height=3;late.hash=QString(64,'3');late.gold=true;rewards::Award gold;gold.kind=Kind::Gold;gold.coin=1;gold.owner=b;gold.request="late";gold.merit=30.5;late.awards<<gold;
      require(again.add(late,1,resumed.save())&&again.goldBlocks("late")==QList<qint64>{3}&&again.ticket("500").counts[0]==0,"fixture");rewards::Report r;r.request="late";r.ticketNumber="500";
      require(again.beginReports()&&again.addReports({r})&&again.endReports()&&again.ticket("500").counts[0]==1&&std::abs(again.ticket("500").goldMerit-30.5)<1e-9,"a Gold did not get its ticket");}
     again.close();
     Store other;require(other.open(folder.path(),genesis,"another policy")&&!other.last(),"blocks of another policy were kept");other.close();
     QFile damaged(folder.filePath(genesis.left(16)+"-rewards.sqlite"));require(damaged.open(QIODevice::WriteOnly)&&damaged.write(QByteArray(9000,'x'))==9000,"fixture");damaged.close();
     Store repaired;require(repaired.open(folder.path(),genesis,"policy")&&!repaired.last()&&repaired.add(k1,28*65536,one.save())&&repaired.last(),"a damaged store was not replaced");
     // Another program holds the file, or the disk is full: nothing of it is lost, and the next opening finds it whole.
     {const auto path=folder.filePath(genesis.left(16)+"-rewards.sqlite");repaired.close();
      sqlite3* other=nullptr;require(sqlite3_open(path.toUtf8().constData(),&other)==SQLITE_OK&&sqlite3_exec(other,"PRAGMA locking_mode=EXCLUSIVE;BEGIN EXCLUSIVE",nullptr,nullptr,nullptr)==SQLITE_OK,"fixture");
      const auto before=QFileInfo(path).size();Store refused;require(!refused.open(folder.path(),genesis,"policy")&&refused.held()&&QFileInfo(path).size()==before&&before>0,"a file held by another program was emptied");
      sqlite3_exec(other,"ROLLBACK",nullptr,nullptr,nullptr);sqlite3_close(other);
      Store back;require(back.open(folder.path(),genesis,"policy")&&back.last()&&!back.held(),"the kept blocks were lost with the lock");}
     Store memory;require(memory.open({},genesis,"policy")&&memory.add(k1,28*65536,one.save())&&memory.last()&&memory.totals().golds==1,"without a disk nothing is kept");
     Store copy;require(copy.openImage(memory.image())&&copy.totals().golds==1&&copy.file().isEmpty(),"a store in memory cannot be read by another thread");}
    // Back to 1.48e20 on the same chain (23 Dec 2026): a store kept before is renumbered in place, never read again.
    {QTemporaryDir folder;const QString genesis="551f12d3bf09cd5a48522b80be1846b2df42713422ef93602ceaf86aaa7437bd";
     using Store=rewards::RewardStore;rewards::Ledger one(*parsed);rewards::BlockRewards k1,k2,k3;
     require(one.add(1,QString(64,'1'),1700000000,block1,targets,book,&k1),"moved block refused");
     const auto waiting=one.save();require(one.add(2,QString(64,'2'),1700000600,block2,targets,book,&k2),"moved block refused");
     {Store store;require(store.open(folder.path(),genesis,"policy")&&store.beginReports()&&store.addReports(book.reports.values())&&store.endReports()&&store.add(k1,28*65536,waiting)&&store.add(k2,28*65536,waiting),"fixture");}
     const auto path=folder.filePath(genesis.left(16)+"-rewards.sqlite");
     const auto old=[&]{sqlite3* raw{};require(sqlite3_open(path.toUtf8().constData(),&raw)==SQLITE_OK&&sqlite3_exec(raw,"UPDATE meta SET value=replace(value,':6:',':5:') WHERE key='identity'",nullptr,nullptr,nullptr)==SQLITE_OK&&sqlite3_changes(raw)==1,"fixture");sqlite3_close(raw);};
     old();
     for(int pass=0;pass<2;++pass){Store moved;require(moved.open(folder.path(),genesis,"policy")&&moved.last()&&moved.last()->height==2,"the kept blocks were read again");
      const auto kept=moved.block(2,QString(64,'2'))->awards;int numbered=0;require(kept.size()==k2.awards.size(),"a kept payment was lost");
      for(int i=0;i<kept.size();++i){const auto was=k2.awards[i].ticketNumber;numbered+=!was.isEmpty();require(kept[i].ticketNumber==(was.isEmpty()?was:QString::number(was.toLongLong()+8000)),"the kept rosettes did not follow their tickets, or moved twice");}require(numbered>=3,"fixture");
      for(const auto& r:book.reports)if(!r.ticketNumber.isEmpty())require(moved.report(r.request).ticketNumber==QString::number(r.ticketNumber.toLongLong()+8000),"a kept report kept its old number");
      rewards::Ledger resumed(*parsed);require(resumed.restore(moved.last()->ledger)&&resumed.pendingClaims()==3&&resumed.height()==1,"the waiting rosettes were lost");
      require(resumed.add(2,QString(64,'2'),1700000600,block2,targets,book,&k3),"fixture");int shifted=0;
      for(int i=0;i<k3.awards.size();++i)if(k3.awards[i].kind!=Kind::Gold&&!k2.awards[i].ticketNumber.isEmpty()){require(k3.awards[i].ticketNumber==QString::number(k2.awards[i].ticketNumber.toLongLong()+8000),"a waiting rosette kept its old number");++shifted;}require(shifted==3,"waiting rosettes without a ticket");}}
    // The explorer itself, on a chain of plain blocks: a second opening reads only what is new.
    {QTemporaryDir folder;const QString genesis(64,'5');int tip=30,coinbases=0,ticketPages=0;char branch='a';
     const auto hashOf=[&](int h){return QString::number(h).rightJustified(8,'0')+QString(56,h>25?branch:'a');};
     const auto emptyPage=[&](int height){return QJsonObject{{"height",height},{"tip_height",tip},{"bestblockhash",hashOf(tip)},{"genesis",genesis},{"gold_blocks",0},{"minted_atomic","0"},{"observed_utc","fixture"},{"blocks",QJsonArray{}}};};
     BlockExplorerServices services{[](QString,auto){},[](int,auto){},[](int,auto){}};
     services.coinbase=[&](int h,auto done){++coinbases;done(QJsonObject{{"height",h},{"hash",hashOf(h)},{"previousblockhash",h>1?hashOf(h-1):genesis},{"coinbase_hex",QString::fromLatin1(coinbase({{5,p2wpkh('a')}}).toHex())}},{});};
     services.tickets=[&](int,auto done){++ticketPages;done(QJsonObject{{"reports",QJsonArray{}}},{});};
     services.call=[&](QString method,QJsonArray params,auto done){
         if(method=="getblock")done(QJsonObject{{"tx",QJsonArray{QJsonObject{{"hex",QString::fromLatin1(coinbase({{0,opReturn("PGNTESTNET-REWARDS-1",policy)}}).toHex())}}}}},{});
         else if(method=="getblockhash")done(hashOf(params[0].toInt()),{});
         else done(QJsonObject{{"time",1700000000},{"merit_target_q16",28*65536}},{});};
     services.rewardsDirectory=folder.path();
     // The reports are kept beside the interface: the read ends some moments later.
     const auto settle=[](BlockExplorerView& view){QElapsedTimer clock;clock.start();do QApplication::processEvents(QEventLoop::AllEvents,5);while(view.rewardsReading()&&clock.elapsed()<10000);require(!view.rewardsReading(),"the read of the rewards never ends");};
     const auto opened=[&]{coinbases=0;BlockExplorerView view(services,nullptr,"test");view.wantRewards();view.presentSnapshot(emptyPage(tip));settle(view);return coinbases;};
     require(opened()==30,"the first opening does not read the whole chain");
     require(opened()==0,"a second opening reads the chain again");
     tip=33;require(opened()==3,"an opening after new blocks reads more than them");
     branch='b';require(opened()==33,"blocks of an abandoned branch were kept");
     require(opened()==0,"the new branch was not kept");
     // Tab 02 alone is open: the new blocks are read without another snapshot of the explorer.
     {coinbases=0;BlockExplorerView view(services,nullptr,"test");view.wantRewards();view.presentSnapshot(emptyPage(tip));settle(view);
      int read=0;view.onRewardsRead=[&]{++read;};tip=36;view.followTip(tip);settle(view);
      require(coinbases==3&&read>0,"tab 02 does not read the blocks that arrive while it is open");
      view.followTip(tip);view.followTip(tip-1);settle(view);require(coinbases==3,"the same tip is read twice");}
     // The Records page beside the public list: all the Golds are counted, not those of the page, a Gold already listed does not
     // beat itself, and the date of the list reads the same in every country. No message of Qt about a missing place either.
     {tip=36;opened();sqlite3* raw{};require(sqlite3_open(QDir(folder.path()).filePath(genesis.left(16)+"-rewards.sqlite").toUtf8().constData(),&raw)==SQLITE_OK,"fixture file");
      const auto gold=[&](int n,int gap,const char* lower){const auto sql=QString("INSERT INTO award(height,position,block,time,kind,grp,coin,owner,request,ticket_number,gap,lower,merit,claimed_at,pot,shares) VALUES(%1,%2,'%3',1700000000,0,0,100,'aa','r%2','%2',%4,'%5',%6,%1,0,0)").arg(1+n%30).arg(500+n).arg(hashOf(1+n%30)).arg(gap).arg(QString(lower)).arg(rewards::detail::merit(gap,lower),0,'g',17);require(sqlite3_exec(raw,sql.toUtf8().constData(),nullptr,nullptr,nullptr)==SQLITE_OK,"fixture Gold");};
      gold(0,1500,"150000000000000000001");for(int n=1;n<=129;++n)gold(n,1300,"150000000000000000001");
      static int warned;warned=0;const auto before=qInstallMessageHandler([](QtMsgType,const QMessageLogContext&,const QString& text){warned+=text.contains("QString::arg");});const QLocale was;const QDateTime read(QDate(2026,12,24),QTime(1,5));
      for(const auto& country:{QLocale(QLocale::German,QLocale::Germany),QLocale(QLocale::French,QLocale::France)})for(const int listed:{1500,1300}){QLocale::setDefault(country);
       BlockExplorerView view(services,nullptr,"test");view.worldRecords=[&,listed]{BlockExplorerView::PublicRecords list;list.readAt=read;for(const int gap:{1300,1500}){const QString start=gap==listed?"150000000000000000001":"150000000000000000007";list.starts.insert(gap,start);list.merits.insert(gap,rewards::detail::merit(gap,start)*(1-1e-13));}return list;};
       view.resize(1380,900);view.show();view.wantRewards();view.presentSnapshot(emptyPage(tip));settle(view);view.findChild<QPushButton*>("pgn-explorer-mode-records")->click();auto* table=view.findChild<QTableWidget*>("pgn-explorer-records");auto* source=view.findChild<QLabel*>("pgn-explorer-records-source");
       bool cutAnywhere=false;const auto whole=[](QTableWidget* list,int column){for(int row=0;row<list->rowCount();++row)if(list->sizeHintForIndex(list->model()->index(row,column)).width()>list->columnWidth(column))return false;return list->rowCount()>0;};
       require(static_cast<ExplorerTable*>(table)->emptyText().startsWith("Reading"),"a chain that has Golds is said to have none while its page is read");
       const auto expected=listed==1500?QString("129 Golds of this chain beat it."):QString("1 Gold of this chain beats it.");QElapsedTimer clock;clock.start();while(!source->text().contains(expected)&&clock.elapsed()<5000)QApplication::processEvents(QEventLoop::AllEvents,10);
       require(table->rowCount()==100&&source->text().contains(expected),"the Golds that beat the public list are those of one page");require(source->text().contains("24 December 2026 at 01:05"),"the date of the public list changes with the country");
       require(table->item(0,4)->text().startsWith(listed==1500?"in the list":"beats it")&&table->item(1,4)->text().startsWith(listed==1500?"beats it":"in the list"),"a Gold of the public list beats itself");
       require(whole(table,8),"an hour of the Records list is cut");
       auto* list=view.findChild<QTableWidget*>("pgn-explorer-rewards");list->setFont(QFont("Segoe UI",15));view.findChild<QPushButton*>("pgn-explorer-mode-rewards")->click();clock.restart();while(!list->rowCount()&&clock.elapsed()<5000)QApplication::processEvents(QEventLoop::AllEvents,10);
       require(whole(list,1),"an hour of the Rewards list is cut");
       // No title and no value is cut on any page, on a small, an ordinary and a large window: the miner gives way.
       const auto cells=[](QTableWidget* list,std::initializer_list<int> names){QString cut;for(int c=0;c<list->columnCount();++c)for(int row=0;row<list->rowCount();++row)if(!list->isColumnHidden(c)&&std::find(names.begin(),names.end(),c)==names.end()&&list->sizeHintForIndex(list->model()->index(row,c)).width()>list->columnWidth(c)){cut+=QString(" cell %1/%2").arg(row).arg(c);break;}return cut;};
       if(listed==1500)for(const int width:{1100,1380,1920}){view.resize(width,900);
        for(const char* page:{"blocks","rewards","miners","records"}){view.findChild<QPushButton*>(QString("pgn-explorer-mode-")+page)->click();clock.restart();while(clock.elapsed()<120)QApplication::processEvents(QEventLoop::AllEvents,10);
         auto cut=cutTitlesOn(&view);if(!strcmp(page,"rewards"))cut+=cells(list,{4});if(!strcmp(page,"records"))cut+=cells(table,{5});
         if(!cut.isEmpty())std::cerr<<width<<" "<<page<<": "<<cut.toStdString()<<"\n";cutAnywhere|=!cut.isEmpty();}}
       if(listed==1500)view.resize(1380,900);require(!cutAnywhere,"a title or a value of the Explorer is cut");
       // The lists that name who found a gap credit them as the lists of prime gaps do; a miner without a name, the network.
       if(listed==1500)require(sqlite3_exec(raw,"INSERT OR REPLACE INTO total(owner,grp,rows,coin) VALUES('aa',0,130,13000);INSERT INTO award(height,position,block,time,kind,grp,coin,owner,request,ticket_number,gap,lower,merit,claimed_at,pot,shares) VALUES(3,700,'',1700000000,1,1,5,'aa','n','700',0,'',NULL,0,0,0)",nullptr,nullptr,nullptr)==SQLITE_OK,"fixture total");
       if(listed==1500)for(const QString& chosen:{QString("Zo\u00eb \"Z\", junior"),QString()})for(const char* page:{"records","rewards"}){
        view.minerName=[chosen](const QString& script){return script=="aa"?chosen:QString();};const auto file=folder.filePath("list.csv");view.askFile=[file](QString){return file;};QFile::remove(file);
        view.findChild<QPushButton*>(QString("pgn-explorer-mode-")+page)->click();QApplication::processEvents();view.findChild<QPushButton*>("pgn-explorer-export")->click();clock.restart();while((!QFile::exists(file)||view.findChild<QLabel*>("pgn-explorer-status")->text().startsWith("Writing"))&&clock.elapsed()<30000)QApplication::processEvents(QEventLoop::AllEvents,10);
        QFile saved(file);require(saved.open(QIODevice::ReadOnly),("a list of the Explorer was not written: "+view.findChild<QLabel*>("pgn-explorer-status")->text().toStdString()).c_str());const auto lines=QString::fromUtf8(saved.readAll()).split("\r\n",Qt::SkipEmptyParts);const auto end=chosen.isEmpty()?QString("PGN"):QString("Zo\u00eb \"\"Z\"\", junior, PGN");
        const auto credited=std::count_if(lines.begin(),lines.end(),[&](const QString& line){return line.endsWith(end+'"')||line.endsWith(','+end);});std::cout<<page<<": "<<lines[1].toStdString()<<"\n";
        if(credited!=130)std::cerr<<page<<": "<<credited<<" credits, "<<lines[0].toStdString()<<" / "<<lines[1].toStdString()<<"\n";
        require(lines[0].contains("Credit")&&credited==130,"a gap is not credited to the miner who found it");
        if(!strcmp(page,"rewards"))require(lines.size()==132&&std::count_if(lines.begin(),lines.end(),[](const QString& line){return line.endsWith(",\"\"");})==1,"coins paid without a gap have a credit");}
       if(listed==1500)require(sqlite3_exec(raw,"DELETE FROM award WHERE position=700",nullptr,nullptr,nullptr)==SQLITE_OK,"fixture end");
       {QElapsedTimer cost;cost.start();for(int n=0;n<20;++n)static_cast<ExplorerTable*>(table)->fitValues();std::cout<<"columns of 100 records measured in "<<cost.nsecsElapsed()/2e7<<" ms\n";}
       if(argc>1&&listed==1500){view.grab().save(QString::fromLocal8Bit(argv[1])+"/explorer-rewards.png");view.findChild<QPushButton*>("pgn-explorer-mode-records")->click();QApplication::processEvents();view.grab().save(QString::fromLocal8Bit(argv[1])+"/explorer-records.png");}}
      QLocale::setDefault(was);qInstallMessageHandler(before);require(!warned,"a text has fewer places than values");
      require(sqlite3_exec(raw,"DELETE FROM award WHERE position>=500;DELETE FROM total WHERE owner='aa'",nullptr,nullptr,nullptr)==SQLITE_OK,"fixture end");sqlite3_close(raw);}
     // While the chain is read for the first time, nobody is said to have found nothing.
     for(const bool breaks:{false,true}){QTemporaryDir fresh;auto slow=services;slow.rewardsDirectory=fresh.path();QVector<std::function<void()>> held;bool hold=true;
      slow.coinbase=[&](int h,auto done){if(hold)held.append([&,h,done]{if(breaks)done(QJsonObject{},"Core is unavailable");else services.coinbase(h,done);});else services.coinbase(h,done);};
      slow.block=[&](QString hash,auto done){done(QJsonObject{{"hash",hash},{"height",tip},{"proof_type","prime_gap"},{"time",1700000000}},QString());};
      BlockExplorerView view(slow,nullptr,"test");view.setMiningIdentity("tpgn1q0f72mhnxda6sm8tw96df3g90laap0d0spga63j");view.wantRewards();
      view.findChild<QPushButton*>("pgn-explorer-scope-mine")->click();require(static_cast<ExplorerTable*>(view.findChild<QTableWidget*>("pgn-native-network-blocks"))->emptyText().contains("has not answered yet"),"a chain is said to be read before the node answers");view.presentSnapshot(emptyPage(tip));
      QElapsedTimer clock;clock.start();while(held.isEmpty()&&clock.elapsed()<5000)QApplication::processEvents(QEventLoop::AllEvents,5);require(!held.isEmpty(),"fixture");
      view.inspectHash(hashOf(tip));auto* note=view.findChild<QLabel*>("pgn-explorer-block-rewards-note");require(note->text().startsWith("Reading"),"a block opened during the reading does not say so");
      auto* list=static_cast<ExplorerTable*>(view.findChild<QTableWidget*>("pgn-native-network-blocks"));auto* total=view.findChild<QLabel*>("pgn-explorer-page-total");
      const auto until=[&](auto ready){clock.restart();while(!ready()&&clock.elapsed()<5000)QApplication::processEvents(QEventLoop::AllEvents,5);return ready();};
      require(until([&]{return list->emptyText().startsWith("Reading")&&total->text().isEmpty();}),"a miner is said to have no Gold before the chain is read");
      hold=false;for(const auto& go:std::exchange(held,{}))go();settle(view);
      if(breaks){require(until([&]{return list->emptyText().contains("Core is unavailable");}),"a reading that stopped is said to go on for ever");
       const auto status=[&]{return view.findChild<QLabel*>("pgn-explorer-status")->text();};require(status().contains("not all read"),"why the reading stopped is not said");require(until([&]{return note->text().contains("have not been read")&&note->text().contains("Core is unavailable");}),"the open block still says that its rewards are being read");
       view.findChild<QPushButton*>("pgn-explorer-scope-all")->click();view.findChild<QPushButton*>("pgn-explorer-scope-mine")->click();require(status().contains("not all read"),"a list opened after the reading stopped does not say why");continue;}
      require(until([&]{return list->emptyText().contains("not found a Gold")&&total->text()=="0 blocks";}),"a miner without a Gold is not told so once the chain is read");}
     tip=20;require(opened()==0,"a node still catching up erased the blocks kept");
     tip=36;require(opened()==0,"a node that caught up read everything again");}
    // What the explorer shows of a block: who won it, what it inscribed, what it settled, and who audited.
    {QTemporaryDir folder;using Store=rewards::RewardStore;const auto genesis=QString(64,'6');Store store;require(store.open(folder.path(),genesis,"policy"),"fixture");
     const auto award=[](rewards::Kind kind,const char* owner,const char* ticket,qint64 coin,int claimed){rewards::Award a;a.kind=kind;a.owner=owner;a.ticketNumber=ticket;a.request=QString("r")+ticket;a.coin=coin;a.claimedAt=claimed;a.gap=1300;a.lower="150000000000000000001";a.merit=28.5;return a;};
     const auto block=[&](int height,qint64 time,QVector<rewards::Award> awards){rewards::BlockRewards b;b.height=height;b.hash=QString::number(height).rightJustified(64,'0');b.time=time;b.gold=true;b.awards=std::move(awards);return b;};
     const auto settled=[](const char* number,const char* owner,int height,QStringList auditors){rewards::Report r;r.request=QString("r")+number;r.ticketRequest=QString("t")+number;r.ticketNumber=number;r.owner=owner;r.start="150000000000000000000";r.end="150000250000000000000";r.height=height;r.targetHeight=height;r.auditors=auditors;return r;};
     using K=rewards::Kind;
     require(store.beginReports()&&store.addReports({settled("9","aa",2,{"bb","aa"}),settled("8","bb",1,{"aa","aa"})})&&store.endReports(),"fixture reports");
     require(store.add(block(1,10000,{award(K::Gold,"aa","8",100,1)}),28*65536,"l")&&store.add(block(2,10600,{award(K::Gold,"bb","9",100,2),award(K::Silver,"aa","8",30,1),award(K::Rust,"bb","8",3,1)}),28*65536,"l")
      &&store.add(block(3,21000,{award(K::Gold,"aa","9",100,3),award(K::Bronze,"aa","9",20,2)}),29*65536,"l"),"fixture blocks");
     const auto lines=store.summaries(1,3,true);require(lines.size()==3&&lines[1].owner=="bb"&&lines[1].gap==1300&&lines[1].rosettes[0]==1&&lines[1].rosettes[1]==0&&lines[1].rosettes[2]==1&&lines[1].rosetteCoins==33&&lines[1].coins==133,"one line of a block is wrong");
     require(std::abs(lines[1].searched-5e14)<1e6&&std::abs(lines[2].searched-2.5e14)<1e6,"the power of the network counts other ranges than those of its window");
     require(store.inscribed(1).size()==2&&store.inscribed(1)[0].height==2&&store.inscribed(2).size()==1&&store.inscribed(3).isEmpty(),"the rosettes a block inscribed are not those the next one pays");
     const auto two=store.settled(2);require(two.size()==1&&two[0].report.ticketNumber=="9"&&two[0].report.auditors==QStringList{"bb","aa"}&&two[0].paid==QList<int>{2,0,1,0},"a settled ticket lost its auditors or what it was paid");
     require(store.ticketSettled("8").size()==1&&store.ticketSettled("8")[0].report.auditors==QStringList{"aa","aa"}&&store.ticketSettled("").isEmpty(),"the report of a ticket is not found by its number");
     const auto who=store.miners(3);require(who.size()==2&&who[0].owner=="aa"&&who[0].last100==2&&who[0].golds==2&&who[0].first==1&&who[0].last==3&&who[0].rosettes==2&&who[0].coins==250&&who[1].last1000==1,"the shares of the miners are wrong");
     {const auto one=store.miners(3,{"bb","aa"});const auto all=store.figures({"bb","aa"},3);require(one.size()==1&&one[0].owner=="aa"&&one[0].addresses==2&&one[0].golds==who[0].golds+who[1].golds&&one[0].last100==3&&one[0].last1000==3&&one[0].rosettes==who[0].rosettes+who[1].rosettes&&one[0].coins==who[0].coins+who[1].coins&&one[0].first==1&&one[0].last==3,"two computers of one person make two lines");
      require(all.miner.golds==3&&all.golds.size()==3&&all.streak==3,"the comparison forgets a computer of the person");}
     // The sheet of a miner says what the ranking of the chain says, whichever way its key is given.
     {const auto id=QString::fromLatin1(QCryptographicHash::hash(QByteArray::fromHex("aa"),QCryptographicHash::Sha256).toHex());
      const auto known=store.career(id,{}),named=store.career("none",{"aa"}),stranger=store.career("none",{});const auto figures=store.figures({"aa"},3);
      require(known&&named&&stranger&&stranger->golds==0&&stranger->days.isEmpty(),"a miner the chain never paid was given Golds");
      require(known->golds==2&&named->golds==2&&known->last100==2&&known->golds==figures.golds.size()&&known->longest==figures.streak&&known->tip==3,"the sheet of a miner and the ranking count two different things");
      int counted=0;for(const auto& day:known->days)counted+=day.second;require(counted==2,"the graph of a miner lost a Gold");
      require(known->recent.size()==2&&known->recent[0].height==3&&known->recent[1].height==1&&known->streak==1,"the last Golds of a miner are not the newest first");
      require(std::isnan(figures.best)==std::isnan(known->best.merit)&&(std::isnan(figures.best)||figures.best==known->best.merit),"the best Gold of a miner is not the one of the ranking");}
     const auto best=store.bestGolds(0,2);require(best.size()==2&&best[0].gold.height==1&&std::isnan(best[0].before)&&best[1].gold.height==2&&std::abs(best[1].before-28.5)<1e-9&&store.bestGolds(2,5).size()==1,"the best Golds are not in order");
     { // 25 October 2026 lasts 25 hours in Paris: half past midnight and half past eleven at night are the same day.
      const QTimeZone paris("Europe/Paris");require(paris.isValid(),"the time zones of this computer are missing");Store days;require(days.open({},genesis,"policy")&&days.add(block(1,1792881000LL,{award(K::Gold,"aa","1",100,1)}),28*65536,"l")&&days.add(block(2,1792967400LL,{award(K::Gold,"aa","2",100,2)}),28*65536,"l"),"fixture days");
      const auto best=days.feats(0,paris);require(best.dayGolds==2&&best.day=="2026-10-25","the day the clocks change is cut in two");}
     require(store.heightAt(10001)==2&&store.blockLike(QString(63,'0'))==1&&store.blockLike("ffff")<0,"a block is not found by its time or by the start of its hash");
     // A file kept by an earlier version has no lines: they are made once from what it holds, and its list is read again.
     store.close();sqlite3* raw{};require(sqlite3_open(QDir(folder.path()).filePath(genesis.left(16)+"-rewards.sqlite").toUtf8().constData(),&raw)==SQLITE_OK,"fixture file");
     for(const auto* sql:{"DROP TABLE summary","DROP TABLE audited","DROP TRIGGER summary_gone","DROP INDEX award_claimed","DROP INDEX report_height","DROP INDEX report_number","DELETE FROM meta WHERE key='audited'"})require(sqlite3_exec(raw,sql,nullptr,nullptr,nullptr)==SQLITE_OK,"fixture earlier version");sqlite3_close(raw);
     require(store.open(folder.path(),genesis,"policy")&&store.summaries(1,3).size()==3&&store.summaries(2,2)[0].rosetteCoins==33,"the blocks already read got no line");
     bool joined=true;require(store.beginReports()&&store.addReports({settled("9","aa",2,{"bb","aa"})},&joined)&&!joined&&store.addReports({settled("8","bb",1,{"aa","aa"})},&joined)&&!joined&&store.endReports()&&store.settled(1)[0].report.auditors.size()==2,"the auditors of the reports already kept were not read once");
     require(store.beginReports()&&store.addReports({settled("9","aa",2,{"bb","aa"})},&joined)&&joined&&store.endReports(),"the whole list is read again at each pass");
     // The list of 451 reports is cut after three pages; 30 new ones come first meanwhile. The pass goes on where it was: nothing is
     // missed, and the pages already read are not asked for again. A store emptied meanwhile refuses the page.
     {QTemporaryDir place;QVector<rewards::Report> list;for(int n=450;n>=0;--n)list.append(settled(QByteArray::number(1000+n).constData(),"aa",1,{"bb","cc"}));int asked=0;
      const auto step=[&](Store& s,int at){++asked;return s.keepReports(list.mid(at,100),at,false,s.era());};
      {Store s;require(s.open(place.path(),genesis,"policy")&&!s.reportsComplete(),"fixture");for(int at=0;at<300;){const auto r=step(s,at);require(r.kept&&!r.done&&r.next==at+100,"a page of reports was not followed by the next one");at=r.next;}require(!s.reportsComplete(),"a pass cut short is taken as whole");}
      for(int n=30;n>0;--n)list.prepend(settled(QByteArray::number(2000+n).constData(),"aa",2,{"bb","cc"}));
      Store s;require(s.openToKeepReports(QDir(place.path()).filePath(genesis.left(16)+"-rewards.sqlite")),"no connection to keep the reports");asked=0;for(int at=0;;){const auto r=step(s,at);require(r.kept,"a page was refused");if(r.done)break;at=r.next;}
      require(asked==4&&s.reportsComplete()&&s.settled(1).size()==451&&s.settled(2).size()==30&&s.settled(1)[7].report.auditors.size()==2,"a pass cut short did not go on where it was");
      require(step(s,0).done&&!s.keepReports(list.mid(0,100),0,false,s.era()+1).kept,"a later pass went past the first page, or a page of an emptied store was kept");}
     store.clear();require(store.summaries(1,3).isEmpty()&&store.settled(2).isEmpty()&&store.miners(3).isEmpty(),"a cleared store kept lines");}
    // Rosettes found and not paid yet, read from the node's own file: every miner's, each counted once, none already paid.
    {QTemporaryDir folder;const auto file=folder.filePath("publications.sqlite"),genesis=QString(64,'7');const qint64 target=28*65536;
     const auto ticket=[&](char fill,const char* number){rewards::WaitingTicket t;t.number=number;t.request=request(fill);t.start="150000000000000000000";t.end="150000250000000000000";t.target=target;return t;};
     require(!rewards::waitingRosettes(file,genesis,{ticket('\x11',"7")}),"a missing file is read as no rosette");
     sqlite3* raw{};require(sqlite3_open(file.toUtf8().constData(),&raw)==SQLITE_OK,"fixture file");
     {const rewards::SqlBase db(raw);rewards::SqlQuery q(db);
      for(const auto* sql:{"CREATE TABLE compact_gold_rosette_claims(genesis TEXT,entry BLOB)","CREATE TABLE compact_gold_rosette_reserve(genesis TEXT,entry BLOB)"})require(q.exec(sql),"fixture tables");
      const auto put=[&](const char* table,const QString& chain,const QByteArray& entry){require(q.prepare(QString("INSERT INTO %1(genesis,entry) VALUES(?,?)").arg(table)),"fixture insert");q.bindValue(0,chain);q.bindValue(1,entry);require(q.exec(),"fixture row");};
      put("compact_gold_rosette_claims",genesis,claim('\x11',lower,1266));put("compact_gold_rosette_reserve",genesis,claim('\x11',lower,1266));
      put("compact_gold_rosette_claims",genesis,claim('\x11',"150000000000000000141",1220));put("compact_gold_rosette_claims",genesis,claim('\x11',"150000000000000000261",1174));
      put("compact_gold_rosette_claims",genesis,claim('\x11',"150000000000000000301",1174));
      put("compact_gold_rosette_claims",genesis,claim('\x11',"150000300000000000001",1266));  // outside its range
      put("compact_gold_rosette_claims",genesis,claim('\x11',"150000000000000000401",1100));  // four merits below
      put("compact_gold_rosette_claims",genesis,claim('\x11',"150000000000000000501",1400));  // a Gold is not a rosette
      put("compact_gold_rosette_claims",QString(64,'8'),claim('\x11',"150000000000000000601",1266));  // another chain
      put("compact_gold_rosette_claims",genesis,QByteArray(32,'\x11')+"damaged");
      put("compact_gold_rosette_claims",genesis,claim('\x33',lower,1220));}
     auto found=rewards::waitingRosettes(file,genesis,{ticket('\x11',"7"),ticket('\x22',"8"),ticket('\x33',"9")});
     require(found&&found->size()==2&&found->value("7")==QList<int>{0,1,1,2}&&found->value("9")==QList<int>{0,0,1,0},"waiting rosettes of two miners misread");
     auto partly=ticket('\x11',"7");partly.paid={rewards::pairKey(lower,1266)};found=rewards::waitingRosettes(file,genesis,{partly});
     require(found&&found->value("7")==QList<int>{0,0,1,2},"a paid rosette still waits");
     auto foreign=ticket('\x11',"7");foreign.report=book.reports.value(request('\x11'));found=rewards::waitingRosettes(file,genesis,{foreign});
     require(found&&found->isEmpty(),"a near miss that is not in the settled report is shown");
     {const rewards::SqlBase db(raw);rewards::SqlQuery q(db);require(q.exec("CREATE TABLE compact_gold_rosette_early(genesis TEXT,request TEXT,entry BLOB,received INTEGER)")&&q.prepare("INSERT INTO compact_gold_rosette_early VALUES(?,?,?,0)"),"fixture early");
      q.bindValue(0,genesis);q.bindValue(1,request('\x22'));q.bindValue(2,claim('\x22',lower,1266));require(q.exec(),"fixture early row");}
     found=rewards::waitingRosettes(file,genesis,{ticket('\x22',"8")});require(found&&found->value("8")==QList<int>{0,1,0,0},"a rosette handed over before the audits is not shown");
     sqlite3_close_v2(raw);}
    // Presentation helpers.
    require(explorerScientific("150167000000000000000")=="1.50167e20"&&explorerScientific("150000000000000000000")=="1.5e20","scientific notation of a range start");
    require(explorerShortHash(QString(64,'a'),4)=="aaaa…aaaa","hash shortened in its middle");
    require(explorerAge(1000,1000+125)=="2 min ago"&&explorerAge(0,90061)=="1 d 1 h ago","block age wording");
    std::cout<<"PASS rewards: policy, Gold, rosette pots paid by the next Gold, shared remainders, audit pay, unexplained payments, unknown reports\n";
    return 0;
}
