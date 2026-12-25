// Draws every Wallet page offscreen with sample data, at the three sizes the pages are reviewed at.
// Test fixtures only. Usage: pgn-wallet-pages-capture <output directory> [--management-only]
#include "ui/network_metrics_view.h"
#include "ui/panel_style.h"
#include "ui/render/horizon_workspace_style.h"
#include "ui/vanity_view.h"
#include "ui/wallet_console_view.h"
#include "ui/wallet_core_view.h"
#include "ui/wallet_management_panel.h"
#include "ui/wallet_peers_view.h"
#include <QDateTime>
#include <QFileInfo>
#include <QFont>
#include <QFontDatabase>
#include <QPushButton>
#include <QScrollArea>
#include <QVBoxLayout>
#if __has_include("ui/wallet_account_panel.h")
#include "ui/wallet_account_panel.h"
#include "ui/wallet_backup_dialog.h"
#include <QLineEdit>
#include <QLabel>
#define PGN_CORE_ACCOUNT 1
#endif
#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QElapsedTimer>
#include <QHash>
#include <algorithm>
#include <QImage>
#include <QStackedWidget>
#include <QTabWidget>
#include <QTableWidget>
#include <QTemporaryDir>
#include <array>
#include <iostream>
#include "wallet_human.h"
#include "header_fit.h"
#include <memory>
namespace {
int titlesCut=0;
int managementFailures=0;
constexpr qint64 Now=1798060000; // fixed clock: 23 Dec 2026
const qint64 PortfolioAsOf=QDateTime(QDate(2026,12,23),QTime(21,6)).toSecsSinceEpoch();
QJsonObject money(const QJsonObject& fields){return {{"_pgn_atomic",fields}};}
QString address(int i){return human::address(i%4+1);}
QJsonArray history(int count){
 QJsonArray rows;const QStringList kinds{"immature","receive","generate","send","generate","receive","send","generate"};
 for(int i=0;i<count;++i){
  const auto kind=kinds[i%kinds.size()];const bool sent=kind=="send";
  auto amount=QString::number((sent?-1:1)*(kind=="generate"||kind=="immature"?1714285714286LL+i*1234567LL:(80+i*7)*10000000000LL));
  QJsonObject exact{{"amount",amount}};if(sent)exact.insert("fee","-15300");
  rows.append(QJsonObject{{"category",kind},{"time",Now-600-i*i*937},{"txid",QString::number(0x9f3a0c11u+unsigned(i)*2654435761u,16).rightJustified(8,'0').repeated(8)},{"vout",i%3},
   {"address",address(i)},{"label",i%8==1?"Robert":""},{"confirmations",i==1?0:i*3+1},{"blockhash",i==1?QString():QString("0000a1b2c3d4e5f6").repeated(4)},{"blockheight",874-i*3},{"_pgn_atomic",exact}});
 }
 return rows;
}
pgn::ui::WalletAccountRequest account(bool core,int entries){
 return [core,entries](const QString& method,const QJsonArray& args,auto done){
  if(method=="getwalletinfo")done(core?QJsonObject{{"walletname","PGN"},{"txcount",entries},{"unlocked_until",0},{"private_keys_enabled",true},{"lastprocessedblock",QJsonObject{{"hash","aa"},{"height",874}}}}:QJsonObject{{"account_status","Wallet keys protected on this computer"},{"payment_pending",false}},{});
  else if(method=="getbalances")done(QJsonObject{{"mine",money(entries?QJsonObject{{"trusted","128463517420194"},{"untrusted_pending",core?"870000000000":""},{"immature","1714285714286"}}:QJsonObject{{"trusted","0"},{"untrusted_pending","0"},{"immature","0"}})}},{});
  else if(method=="listtransactions"){const int count=args.size()>1?args[1].toInt():entries;const int skip=args.size()>2?args[2].toInt():0;static QHash<int,QJsonArray> all;if(!all.contains(entries))all.insert(entries,history(entries));const auto& source=all[entries];QJsonArray rows;for(int i=core?skip:0;i<source.size()&&rows.size()<(core?count:entries);++i)rows.append(source[i]);done(rows,{});}
  else if(method=="listreceivedbyaddress"){
   QJsonArray rows;if(core&&entries)for(int i=0;i<4;++i)rows.append(QJsonObject{{"label",QStringList{"Mining pool","Robert","","Savings"}[i]},{"address",address(i)},{"confirmations",i==2?0:40+i},{"txids",i==2?QJsonArray{}:QJsonArray{"a"}},{"_pgn_atomic",QJsonObject{{"amount",QString::number(i==2?0:(i+2)*13000000000000LL)}}}});
   if(!core)rows.append(QJsonObject{{"label","Local wallet"},{"address",address(1)}});
   done(rows,{});
  }
  else if(method=="validateaddress")done(QJsonObject{{"isvalid",args[0].toString().startsWith("tpgn1")&&args[0].toString().size()==44}},{});
  else if(method=="walletcreatefundedpsbt")done(QJsonObject{{"_pgn_atomic",QJsonObject{{"fee","15300"}}}},{});
  else if(method=="getnewaddress")done(address(2),{});
  else done({},"Not in the sample");
 };
}
QJsonObject metrics(){
 QJsonArray points;for(int h=1;h<=140;++h)points.append(QJsonObject{{"time",Now-(140-h)*617},{"height",h},{"hash",QString("%1").arg(h,64,16,QChar('0'))},{"gold_count",h},{"merit_target_q16",26*65536+(h%17)*3000},{"window_seconds",600},{"reported_positions",QString::number(1500000000LL+(h%23)*31000000LL)},{"audited_positions",QString::number(300000000LL+(h%19)*9000000LL)}});
 return {{"schema","PGN_NETWORK_METRICS_V1"},{"height",140},{"bestblockhash",QString("%1").arg(140,64,16,QChar('0'))},{"median_time_past",Now},{"window_seconds",600},{"span_seconds",86400},{"points",points}};
}
QJsonArray peers(){
 QJsonArray rows;const QStringList clients{"/PGN-Core:2026.12.23.1/","/PGN Light Miner:1/","/PGN-Core:2026.12.23.1/","/PGN-Core:2026.12.19.2/","/PGN Light Miner:1/","/PGN-Core:2026.12.23.1/","/PGN Light Miner:1/"};
 for(int i=0;i<7;++i)rows.append(QJsonObject{{"id",i+3},{"addr",QString("192.0.2.%1:31569").arg(10+i*7)},{"network","ipv4"},{"subver",clients[i]},{"inbound",i%2==1},{"conntime",Now-3600*(i*i+1)},{"pingtime",.012*(i+1)*(i+1)},{"minping",.01*(i+1)},{"bytesrecv",820000*(i+1)},{"bytessent",510000*(7-i)},{"transport_protocol_type",i==3?"v1":"v2"},{"version",70016},{"synced_blocks",874},{"synced_headers",874},
  {"bytesrecv_per_msg",QJsonObject{{"block",400000*(i+1)},{"pgnwork",200000},{"inv",90000},{"ping",9000}}},{"bytessent_per_msg",QJsonObject{{"pgnwork",300000},{"headers",60000},{"inv",40000}}}});
 return rows;
}
QString target;
void settle(int ms=60){QElapsedTimer t;t.start();while(t.elapsed()<ms)QApplication::processEvents(QEventLoop::AllEvents,10);}
void shoot(QWidget* page,const QString& name){
 // No title of a table is cut, on a small, an ordinary and a large window.
 for(const int width:{1100,1380,1920}){page->resize(width,900);page->show();settle();if(const auto cut=cutTitlesOn(page);!cut.isEmpty()){++titlesCut;std::cerr<<"CUT "<<name.toStdString()<<" at "<<width<<": "<<cut.toStdString()<<"\n";}}
 for(const auto size:{QSize(1280,640),QSize(1440,740),QSize(1920,920)}){ // window minus Horizon's own header, tabs and footer
  page->resize(size);page->show();settle();
  if(page->height()>size.height()||page->width()>size.width())std::cerr<<"CUT "<<name.toStdString()<<" "<<size.width()<<"x"<<size.height()<<" needs "<<page->width()<<"x"<<page->height()<<"\n";
  QImage image(size,QImage::Format_ARGB32);image.fill(QColor("#010b10"));page->render(&image);
  if(!image.save(QDir(target).filePath(QString("%1-%2.png").arg(name).arg(size.width()))))std::cerr<<"not saved "<<name.toStdString()<<"\n";
 }
 page->hide();
}

bool loadHorizonFonts(QApplication& app)
{
#ifdef Q_OS_WIN
 const QDir fontDirectory(QDir(qEnvironmentVariable("WINDIR","C:/Windows")).filePath("Fonts"));
#else
 const QDir fontDirectory(QStringLiteral("/mnt/c/Windows/Fonts"));
#endif
 // The production UI uses Windows' Segoe UI and Consolas. On WSL, register
 // the host fonts for this process only so the capture does not use a substitute.
 if(!QFontDatabase::families().contains("Segoe UI")){
  for(const auto* file:{"segoeui.ttf","segoeuib.ttf","seguisb.ttf","segoeuii.ttf"}){
   const auto path=fontDirectory.filePath(file);
   if(QFileInfo::exists(path))QFontDatabase::addApplicationFont(path);
  }
 }
 if(!QFontDatabase::families().contains("Consolas")){
  for(const auto* file:{"consola.ttf","consolab.ttf"}){
   const auto path=fontDirectory.filePath(file);
   if(QFileInfo::exists(path))QFontDatabase::addApplicationFont(path);
  }
 }
 const auto cascadia=fontDirectory.filePath("CascadiaMono.ttf");
 if(!QFontDatabase::families().contains("Cascadia Mono")&&QFileInfo::exists(cascadia))
  QFontDatabase::addApplicationFont(cascadia);
 const auto families=QFontDatabase::families();
 if(families.contains("Segoe UI")){
  auto font=app.font();
  font.setFamily("Segoe UI");
  app.setFont(font);
 }else{
  std::cerr<<"Capture font unavailable: Segoe UI\n";
 }
 if(!families.contains("Consolas")){
  std::cerr<<"Capture font unavailable: Consolas\n";
 }
 return families.contains("Segoe UI")&&families.contains("Consolas");
}

void shootManagement(QScrollArea& page,const QString& name,const QString& selected)
{
 auto* table=page.findChild<QTableWidget*>("pgn-wallet-selector");
 if(!table){
  std::cerr<<"Missing management table in "<<name.toStdString()<<'\n';
  ++managementFailures;
  return;
 }
 for(const int width:{1100,1370,1600}){
  const QSize size(width,900);
  page.resize(size);
  page.show();
  settle(220);
  if(!selected.isEmpty()){
   bool found=false;
   for(int row=0;row<table->rowCount();++row){
    const auto* item=table->item(row,1);
    if(!item||item->text()!=selected)continue;
    table->setCurrentCell(row,1);
    table->scrollToItem(table->item(row,1));
    found=true;
    break;
   }
   if(!found){std::cerr<<"Missing capture fixture selection: "<<selected.toStdString()<<'\n';++managementFailures;}
  }
  settle(100);
  if(page.size()!=size){
   std::cerr<<"Wrong management capture size for "<<name.toStdString()<<": "<<page.width()<<"x"<<page.height()<<'\n';
   ++managementFailures;
  }
  if(name=="full"&&width==1600&&table->viewport()->height()<9*table->rowHeight(0)){
   std::cerr<<"The full list still fits at most eight rows at "<<width<<" px\n";
   ++managementFailures;
  }
  const auto cut=cutTitlesOn(&page);
  if(!cut.isEmpty()){
   std::cerr<<"CUT "<<name.toStdString()<<" at "<<width<<": "<<cut.toStdString()<<'\n';
   ++managementFailures;
  }
  const auto file=QDir(target).filePath(QString("manage-%1-%2.png").arg(name).arg(width));
  if(!page.grab().save(file)){
   std::cerr<<"Not saved: "<<file.toStdString()<<'\n';
   ++managementFailures;
  }
 }
 page.hide();
}

qint64 managementBalance(const QString& name,std::size_t sample)
{
 if(name=="PGN")return std::array<qint64,4>{126501000000000,127771600000000,126743500000000,128463500000000}[sample];
 if(name=="Wizz")return std::array<qint64,4>{300000000000,335000000000,335000000000,352500000000}[sample];
 if(name=="Old laptop")return std::array<qint64,4>{1800000000000,2000000000000,1900000000000,2002550000000}[sample];
 return std::array<qint64,4>{8310000000000,8501230000000,8205610000000,9025510000000}[sample];
}

QJsonArray managementOperations(const QString& wallet,bool rpc)
{
 const auto entry=[rpc](const char* category,qint64 secondsAgo,qint64 amount,int confirmations){
  QJsonObject row{{"category",category},{"time",PortfolioAsOf-secondsAgo},{"confirmations",confirmations},{"trusted",true}};
  if(rpc)row.insert("_pgn_atomic",QJsonObject{{"amount",QString::number(amount)}});
  else row.insert("atoms",QString::number(amount));
  return row;
 };
 if(wallet=="Mining wallet")return {
  entry("receive",1800,12750000000LL,17),
  entry("send",3600,-3100000000LL,32),
  entry("receive",12600,25000000000LL,122),
 };
 if(wallet=="Wizz")return {
  entry("receive",1800,17500000000LL,16),
  entry("receive",22000,35000000000LL,113),
 };
 if(wallet=="Old laptop")return {
  entry("receive",2700,102550000000LL,25),
  entry("send",5900,-100000000000LL,66),
  entry("receive",22000,200000000000LL,200),
 };
 if(wallet=="PGN")return {
  entry("generate",1800,1720000000000LL,124),
  entry("send",5900,-1028100000000LL,67),
  entry("receive",22000,1270600000000LL,260),
 };
 return {
  entry("receive",1800,819900000000LL,24),
  entry("send",5900,-295620000000LL,71),
  entry("receive",22000,191230000000LL,230),
 };
}

void captureManagement()
{
#ifdef Q_OS_WIN
 const auto coreFolder=QStringLiteral("C:/Users/you/AppData/Local/PGN/Core");
#else
 const auto coreFolder=QStringLiteral("/home/you/.local/share/PGN/Core");
#endif
 auto capture=[&](const QString& name,QStringList loaded,const QStringList& onDisk,
                  const QString& selection,bool mining=true,bool absent=false,bool loading=false,
                  const QString& closeAfterRefresh={}){
  constexpr std::array<qint64,4> sampleOffsets{86400,14400,3600,0};
  std::size_t sample=0;
  if(!closeAfterRefresh.isEmpty())loaded.append(closeAfterRefresh);
  pgn::wallet::WalletManager manager([&](const QString& method,const QJsonArray& args,const QString& wallet,pgn::wallet::WalletReply done){
   if(method=="listwallets"){
    if(!loading)done(QJsonArray::fromStringList(loaded),{});
   }else if(method=="listwalletdir"){
    QJsonArray wallets;
    for(const auto& item:onDisk)wallets.append(QJsonObject{{"name",item}});
    done(QJsonObject{{"wallets",wallets}},{});
   }else if(method=="getwalletinfo"){
    done(QJsonObject{{"walletname",wallet},{"private_keys_enabled",wallet!="Wizz"}},{});
   }else if(method=="getbalances"){
    const auto balance=money({{"trusted",QString::number(managementBalance(wallet,sample))},
                             {"immature",wallet=="PGN"?"1714285714286":"0"},
                             {"untrusted_pending",wallet=="PGN"?"8500000000":"0"}});
    done(QJsonObject{{"mine",balance}},{});
   }else if(method=="listtransactions"){
    const auto recentFirst=managementOperations(wallet,true);
    QJsonArray coreOrder;
    for(auto at=recentFirst.size();at>0;--at)coreOrder.append(recentFirst.at(at-1));
    done(coreOrder,{});
   }else if(method=="unloadwallet"){
    const auto name=args.at(0).toString();
    if(args.at(1).toBool(true)||!loaded.removeOne(name))done({},"Expected a loaded wallet and false for load on startup");
    else done(QJsonObject{{"warning",""}},{});
   }else if(method=="listlabels"){
    done(QJsonArray{"Receive"},{});
   }else if(method=="getaddressesbylabel"){
    done(QJsonObject{{address(wallet=="Wizz"?2:0),QJsonObject{{"purpose","receive"}}}},{});
   }else{
    done({},"RPC outside the fixture");
   }
  });
  manager.setClock([&]{return PortfolioAsOf-sampleOffsets.at(sample);});
  QScrollArea page;
  page.setObjectName("pgn-wallet-management-scroll");
  page.setWidgetResizable(true);
  page.setFrameShape(QFrame::NoFrame);
  page.setAlignment(Qt::AlignTop);
  auto* content=new QWidget;
  auto* layout=new QVBoxLayout(content);
  layout->setContentsMargins(20,8,20,16);
  layout->setSpacing(10);
  auto* back=new QPushButton("← Back to overview",content);
  back->setObjectName("pgn-wallet-overview");
  back->setAccessibleName("Back to overview");
  back->setStyleSheet(pgn::ui::dataPanelStyle());
  layout->addWidget(back,0,Qt::AlignLeft);
  auto* panel=new pgn::ui::WalletManagementPanel(&manager,content);
  layout->addWidget(panel,1);
  page.setWidget(content);
  panel->onBackup=[](const QString&){};
  panel->lastBackup=[](const QString& name){
   if(name=="PGN")return QStringLiteral("2026-12-24 18:30");
   if(name=="Savings")return QStringLiteral("2026-10-20 12:48");
   if(name=="Old laptop")return QStringLiteral("2026-09-16 10:20");
   return QString{};
  };
  manager.onChanged=[&]{panel->refresh();};
  panel->setMiningWalletPresent(mining);
  if(mining){
   panel->setDefaultMiningMain(true);
   panel->setMiningWalletDetails(address(1),true,76400000000LL,170003460092LL,
                                QDateTime::fromSecsSinceEpoch(PortfolioAsOf-1800).toString("yyyy-MM-dd HH:mm"),0);
   panel->setMiningWalletActivity(managementOperations("Mining wallet",false),
    QJsonArray{QJsonObject{{"time",PortfolioAsOf-86400},{"atoms","41750000000"}},
               QJsonObject{{"time",PortfolioAsOf-12600},{"atoms","66750000000"}},
               QJsonObject{{"time",PortfolioAsOf-3600},{"atoms","63650000000"}},
               QJsonObject{{"time",PortfolioAsOf},{"atoms","76400000000"}}});
  }
  panel->present("test",absent?QString():coreFolder,!absent);
  if(!absent){
   manager.activate(QString(64,'b'),"test",coreFolder,"PGN",{});
   if(!loading){
    const auto finishReads=[&]{
     QElapsedTimer timer;
     timer.start();
     while(manager.readingList()&&timer.elapsed()<1000)QApplication::processEvents(QEventLoop::AllEvents,10);
     if(manager.readingList()){
      std::cerr<<"Fake wallet metadata did not finish in "<<name.toStdString()<<'\n';
      ++managementFailures;
      return false;
     }
     return true;
    };
    for(std::size_t next=1;next<sampleOffsets.size()&&finishReads();++next){
     sample=next;
     manager.refresh();
    }
    finishReads();
    if(!closeAfterRefresh.isEmpty()){
     manager.unload(closeAfterRefresh);
     bool cached=false;
     for(const auto value:manager.wallets()){
      const auto row=value.toObject();
      if(row.value("name").toString()==closeAfterRefresh)
       cached=row.value("lastKnownAvailableAtoms").toString()==QString::number(managementBalance(closeAfterRefresh,sample))&&
              row.value("balanceAsOf").toInteger()==PortfolioAsOf;
     }
     if(manager.isLoaded(closeAfterRefresh)||!cached){
      std::cerr<<"Closed capture fixture did not preserve the last verified balance\n";
      ++managementFailures;
     }
    }
   }
  }
  shootManagement(page,name,selection);
 };
 const QStringList loaded{"PGN","Savings","Wizz"};
 QStringList onDisk=loaded;
 onDisk.append("Old laptop");
 for(int i=1;i<=16;++i)onDisk.append(QString("Archive %1").arg(i,2,10,QChar('0')));
 capture("full",loaded,onDisk,"PGN");
 capture("single",{"PGN"},{"PGN"},"PGN",false);
 capture("closed",loaded,onDisk,"Old laptop",true,false,false,"Old laptop");
 capture("read-only",loaded,onDisk,"Wizz");
 capture("core-absent",{},{},"Mining wallet",true,true);
 capture("loading",loaded,onDisk,"Mining wallet",true,false,true);
}
}
int main(int argc,char** argv){
 qputenv("QT_QPA_PLATFORM","offscreen");QApplication app(argc,argv);if(argc<2)return 2;target=QString::fromLocal8Bit(argv[1]);QDir().mkpath(target);
 QTemporaryDir home;qputenv("PGN_HORIZON_HOME",home.path().toUtf8()); // contacts and payments of this run only
 {auto& book=pgn::wallet::AddressBook::shared(true);int i=0;for(const auto* name:{"Robert","Dejan","Exchange"}){pgn::wallet::Contact c;c.name=name;c.address=address(i++);c.color=i;c.added=QDateTime::fromSecsSinceEpoch(Now);if(const auto e=book.add({c});!e.isEmpty())std::cerr<<e.toStdString()<<"\n";}}
 app.setStyleSheet("QMainWindow,QWidget{background:#010b10;color:#c9eee7;}"+HorizonWorkspaceControlStyle());
 const bool managementOnly=argc>2&&QByteArray(argv[2])=="--management-only";
 const bool horizonFonts=loadHorizonFonts(app);
 captureManagement();
 if(managementOnly){
  std::cout<<"CAPTURED "<<QDir(target).entryList({"manage-*.png"}).size()<<" management images\n";
  return managementFailures||!horizonFonts?1:0;
 }
 QObject owner;auto* hub=new pgn::ui::NetworkMetricsHub([](int,auto done){done(metrics(),{});},&owner);
 for(const bool core:{false,true}){
#ifndef PGN_CORE_ACCOUNT
  if(core)continue;
#endif
  for(const int entries:{0,24}){
   std::unique_ptr<QWidget> page;
#ifdef PGN_CORE_ACCOUNT
   if(core)page.reset(new pgn::ui::WalletAccountPanel(account(true,entries),[]{return true;},hub,true,false,nullptr));
#endif
   if(!core)page.reset(pgn::ui::createLightWalletAccountView(account(false,entries),hub,true));
   settle();auto* tabs=page->findChild<QTabWidget*>();const QString prefix=QString(core?"core":"mining")+(entries?"":"-empty");
#ifdef PGN_CORE_ACCOUNT
   auto* panel=static_cast<pgn::ui::WalletAccountPanel*>(page.get());
   if(core){panel->onBackup=[](const QString&){};panel->onShowBlock=[](const QString&){};panel->lastBackup=[](const QString&){return QString();};panel->setMiningWalletPresent(true);panel->refreshWallet();}
#endif
   for(int i=0;i<tabs->count();++i){tabs->setCurrentIndex(i);settle();shoot(page.get(),prefix+"-"+tabs->tabText(i).toLower());}
#ifdef PGN_CORE_ACCOUNT
   if(core&&entries){
    tabs->setCurrentIndex(1);page->show();page->findChild<QLineEdit*>("pgn-wallet-recipient")->setText(address(1));page->findChild<QLineEdit*>("pgn-wallet-amount")->setText("250.5");settle(500);shoot(page.get(),"core-send-filled");
   }
#endif
  }
 }
#ifdef PGN_CORE_ACCOUNT
 const auto dialog=[](QWidget* window,const QString& name){window->show();settle(200);window->grab().save(QDir(target).filePath(name+".png"));window->hide();};
 {pgn::ui::WalletPaymentReview review({QString::fromUtf8("PGN Core wallet · PGN"),"tPGN",{{address(1),2505000000000LL,"Dejan",{},true,{},{}}},15300,{}},nullptr);dialog(&review,"dialog-review-wait");settle(3300);dialog(&review,"dialog-review");}
 for(const bool encrypted:{false,true}){
  pgn::ui::WalletBackupService service;service.chain="test";service.miningWallet=true;
  service.read=[encrypted](const QString& name,auto done){QJsonObject info{{"walletname",name},{"private_keys_enabled",true}};if(encrypted)info.insert("unlocked_until",0);done(info,QString());};
  service.save=[encrypted](const QString&,const QString& file,auto done,auto){done(QJsonObject{{"file",file},{"size",12288},{"same_drive",!encrypted}},QString());};
  service.choose=[](QWidget*,const QString& suggested){return QString("E:/Backups/")+QFileInfo(suggested).fileName();};
  auto* backup=new pgn::ui::WalletBackupDialog(service,"PGN",nullptr);const QString name=encrypted?"dialog-backup-encrypted":"dialog-backup";
  dialog(backup,name);backup->findChild<QPushButton*>("pgn-wallet-backup-save")->click();dialog(backup,name+"-saved");delete backup;
 }
 // Long history, unreadable wallet, small window; and the time each page takes on the window's thread.
 {pgn::ui::WalletAccountPanel long5000(account(true,5000),[]{return true;},hub,true,false,nullptr);long5000.resize(1440,740);long5000.show();settle();auto* tabs=long5000.findChild<QTabWidget*>();
  for(int i=0;i<tabs->count();++i){QElapsedTimer t;t.start();tabs->setCurrentIndex(i);QApplication::processEvents();long5000.grab();std::cout<<"TAB "<<tabs->tabText(i).toStdString()<<" "<<t.elapsed()<<" ms\n";}
  qint64 worst=0;auto* older=long5000.findChild<QPushButton*>("pgn-wallet-history-older");while(!older->isHidden()&&older->isEnabled()){QElapsedTimer t;t.start();older->click();worst=std::max(worst,t.elapsed());QApplication::processEvents();}
  std::cout<<"HISTORY rows "<<long5000.property("pgn_wallet_history_rows").toInt()<<" slowest page "<<worst<<" ms\n";
  QElapsedTimer t;t.start();long5000.findChild<QLineEdit*>("pgn-wallet-history-search")->setText("robert");std::cout<<"SEARCH "<<t.elapsed()<<" ms\n";settle();shoot(&long5000,"core-long-history");
 }
 {pgn::ui::WalletAccountPanel broken([](const QString&,const QJsonArray&,auto done){done({},"Core RPC error (-28): Loading wallet…");},[]{return true;},hub,true,false,nullptr);auto* tabs=broken.findChild<QTabWidget*>();broken.show();broken.refreshWallet();settle();
  for(int i=0;i<tabs->count();++i){tabs->setCurrentIndex(i);settle();shoot(&broken,"core-error-"+tabs->tabText(i).toLower());}
 }
 {pgn::ui::WalletAccountPanel small(account(true,24),[]{return true;},hub,true,false,nullptr);small.onBackup=[](const QString&){};small.setMiningWalletPresent(true);auto* tabs=small.findChild<QTabWidget*>();small.show();
  for(int i=0;i<tabs->count();++i){tabs->setCurrentIndex(i);small.resize(960,555);settle();if(small.width()>960||small.height()>555)std::cerr<<"CUT small "<<i<<" needs "<<small.width()<<"x"<<small.height()<<"\n";small.grab().save(QDir(target).filePath("core-small-"+tabs->tabText(i).toLower()+"-960.png"));}
 }
#endif
 {pgn::ui::WalletPeersView view([](auto done){done(peers(),{});},[](auto done){done(QJsonArray{3,5,6,8},{});});view.setClock([]{return Now;});view.show();settle();shoot(&view,"peers-map");view.showTable();settle();shoot(&view,"peers-table");}
 {pgn::ui::WalletPeersView view([](auto done){done(QJsonArray{},{});});view.show();settle();shoot(&view,"peers-empty");}
 {pgn::ui::WalletConsoleView view([](QString,QByteArray,bool,auto done){done(R"({"result":{"chain":"test","blocks":874,"headers":874},"error":null,"id":"x"})",QString());});view.show();settle();shoot(&view,"console");}
 {
  QTemporaryDir folder;std::unique_ptr<QWidget> view(pgn::ui::createVanityView(folder.path(),nullptr,folder.path(),true));view->show();settle(300);shoot(view.get(),"vanity");
 }
 {QTemporaryDir folder;std::unique_ptr<QWidget> view(pgn::ui::createWalletCoreView(folder.path(),{},true,account(false,24),true));view->show();settle(400);
  if(auto* pages=view->findChild<QStackedWidget*>("pgn-wallet-pages"))pages->setCurrentIndex(0);settle(200);shoot(view.get(),"whole-wallet");}
 std::cout<<"CAPTURED "<<QDir(target).entryList({"*.png"}).size()<<" images\n";return titlesCut||managementFailures?1:0;
}
