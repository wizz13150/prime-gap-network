// Rewards of the block explorer: the reading of read_awards (horizon_range_awards.py) on synthetic coinbases.
// Two Gold blocks: the first publishes three rosette claims, the second pays them from the pots of their colours.
#include "ui/block_explorer_view.h"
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
    require(ledger.add(2,QString(64,'2'),1700000600,block2,targets,book,&second),"second Gold refused");
    require(second.explained,"rosette payments were not matched to their claims");
    QMap<Kind,qint64> paid;QHash<QString,QString> tickets;
    for(const auto& a:second.awards){paid[a.kind]+=a.coin;if(!a.ticketNumber.isEmpty())tickets[a.ticketNumber]=a.owner;}
    require(paid.value(Kind::Gold)==171*Coin&&paid.value(Kind::Silver)==128*Coin&&paid.value(Kind::Bronze)==64*Coin&&paid.value(Kind::Rust)==16*Coin,"pots were not shared as Core pays them");
    require(paid.value(Kind::Audit)==5*Coin,"a payment that is neither Gold nor rosette was not shown as audit pay");
    require(tickets.value("7")==b&&tickets.value("8")==b&&tickets.value("9")==c,"rosettes lost their tickets or owners");
    for(const auto& a:second.awards)if(a.kind==Kind::Silver)require(a.claimedAt==1&&std::abs(a.merit-27.25)<0.01,"Silver rosette lost its claim block or merit");
    // A block whose rosette payment differs from its claims is marked, never hidden.
    rewards::Ledger wrong(*parsed);rewards::BlockRewards w1,w2;wrong.add(1,QString(64,'1'),0,block1,targets,book,&w1);
    wrong.add(2,QString(64,'2'),0,coinbase({{0,opReturn("PGNPROOF-UNAPPROVED-1","proof")},{171*Coin,p2wpkh('c')},{191*Coin,p2wpkh('b')},{16*Coin,p2wpkh('c')}}),targets,book,&w2);
    require(!w2.explained&&w2.problem.contains("Rosette"),"an unexplained rosette payment was accepted");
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
     {rewards::RewardStore store;require(store.open(folder.path(),genesis,"policy")&&!store.load(),"a new store is not empty");
      require(store.add(k1,28*65536,one.save(),book.reports.values()),"a block was not kept");}
     rewards::RewardStore again;require(again.open(folder.path(),genesis,"policy"),"the store does not open again");const auto kept=again.load();
     require(kept&&kept->height==1&&kept->hash==QString(64,'1')&&kept->targets.value(1)==28*65536&&kept->blocks.at(1).awards.size()==1&&kept->blocks.at(1).awards[0].coin==171*Coin&&kept->book.size()==3&&kept->book.tickets.size()==book.tickets.size(),"a kept block changed");
     rewards::Ledger resumed(*parsed);require(resumed.restore(kept->ledger)&&resumed.height()==1&&resumed.pendingClaims()==3,"the ledger was not restored");
     auto known=kept->targets;known.insert(2,28*65536);require(resumed.add(2,QString(64,'2'),1700000600,block2,known,kept->book,&k2),"the block after a restart was refused");
     require(k2.explained&&k2.awards.size()==second.awards.size(),"a restart changed the next block");
     for(int i=0;i<k2.awards.size();++i)require(k2.awards[i].coin==second.awards[i].coin&&k2.awards[i].ticketNumber==second.awards[i].ticketNumber&&k2.awards[i].owner==second.awards[i].owner,"a restart changed a payment");
     require(!rewards::Ledger(*parsed).restore(kept->ledger.left(20)),"a cut ledger was accepted");again.close();
     rewards::RewardStore other;require(other.open(folder.path(),genesis,"another policy")&&!other.load(),"blocks of another policy were kept");other.close();
     QFile damaged(folder.filePath(genesis.left(16)+"-rewards.sqlite"));require(damaged.open(QIODevice::WriteOnly)&&damaged.write(QByteArray(9000,'x'))==9000,"fixture");damaged.close();
     rewards::RewardStore repaired;require(repaired.open(folder.path(),genesis,"policy")&&!repaired.load()&&repaired.add(k1,28*65536,one.save(),{})&&repaired.load(),"a damaged store was not replaced");}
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
     const auto opened=[&]{coinbases=0;BlockExplorerView view(services,nullptr,"test");view.wantRewards();view.presentSnapshot(emptyPage(tip));QApplication::processEvents();return coinbases;};
     require(opened()==30,"the first opening does not read the whole chain");
     require(opened()==0,"a second opening reads the chain again");
     tip=33;require(opened()==3,"an opening after new blocks reads more than them");
     branch='b';require(opened()==33,"blocks of an abandoned branch were kept");
     require(opened()==0,"the new branch was not kept");
     tip=20;require(opened()==0,"a node still catching up erased the blocks kept");
     tip=33;require(opened()==0,"a node that caught up read everything again");}
    // Presentation helpers.
    require(explorerScientific("150167000000000000000")=="1.50167e20"&&explorerScientific("150000000000000000000")=="1.5e20","scientific notation of a range start");
    require(explorerShortHash(QString(64,'a'),4)=="aaaa…aaaa","hash shortened in its middle");
    require(explorerAge(1000,1000+125)=="2 min ago"&&explorerAge(0,90061)=="1 d 1 h ago","block age wording");
    std::cout<<"PASS rewards: policy, Gold, rosette pots paid by the next Gold, shared remainders, audit pay, unexplained payments, unknown reports\n";
    return 0;
}
