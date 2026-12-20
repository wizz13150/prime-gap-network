// Tab 01 of a computer with no ticket of its own (Alex 19 Dec 2026): BEST and RECENT show the network's gaps that
// earned a Gold or a rosette, read from the rewards the explorer keeps, each in the colour of the rosette it was paid.
#include "ui/mining_results_view.h"
#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QLabel>
#include <QTableWidget>
#include <QTemporaryDir>
#include <sqlite3.h>
#include <iostream>

int main(int argc,char** argv){
    QApplication app(argc,argv);QTemporaryDir temp;int failures=0;
    const auto check=[&failures](bool ok,const char* text){if(!ok){++failures;std::cerr<<"FAIL "<<text<<"\n";}};
    const QString genesis(64,'a'),directory=temp.filePath("node");QDir().mkpath(directory);
    const auto file=QDir(directory).filePath(genesis.left(16)+"-rewards.sqlite");
    sqlite3* db{};sqlite3_open(file.toUtf8().constData(),&db);
    // The columns this view reads, with the store's own names and the index it adds (reward_store.h).
    sqlite3_exec(db,"CREATE TABLE award(height INTEGER,position INTEGER,kind INTEGER,gap INTEGER,lower TEXT,merit REAL);"
                    "CREATE INDEX award_merit ON award(merit DESC) WHERE gap>0 AND merit IS NOT NULL AND kind<5;"
                    "CREATE TABLE total(owner TEXT,grp INTEGER,rows INTEGER,coin INTEGER);"
                    "INSERT INTO award VALUES(10,0,0,1482,'150477750000000000011',31.9),"   // Gold
                    "(11,0,4,1100,'150500000000000000003',24.6),"                           // Rust, the latest
                    "(11,1,5,0,'',NULL),"                                                   // audit pay: never a gap
                    "(9,0,2,1300,'1999998',27.0);"                                          // Silver, a carry in the upper prime
                    "INSERT INTO total VALUES('a',0,1,0),('b',1,2,0),('a',2,1,0);",nullptr,nullptr,nullptr);
    sqlite3_stmt* plan{};sqlite3_prepare_v2(db,"EXPLAIN QUERY PLAN SELECT gap,lower,merit,kind FROM award WHERE gap>0 AND merit IS NOT NULL AND kind<5 ORDER BY merit DESC LIMIT 10",-1,&plan,nullptr);
    QString steps;while(sqlite3_step(plan)==SQLITE_ROW)steps+=QString::fromUtf8(reinterpret_cast<const char*>(sqlite3_column_text(plan,3)))+";";
    sqlite3_finalize(plan);sqlite3_close(db);
    check(steps.contains("award_merit")&&!steps.contains("TEMP B-TREE"),"the best gaps follow the merit index, never a sort of the chain");

    auto* view=pgn::ui::createMiningResultsView(temp.filePath("app"),nullptr,true);view->resize(1200,500);view->show();
    pgn::ui::setMiningRewardsDirectory(view,directory);
    pgn::ui::presentMiningNetworkMetrics(view,QJsonObject{{"genesis",genesis},{"height",11},{"points",QJsonArray{}}},genesis);
    QElapsedTimer clock;clock.start();
    while(clock.elapsed()<5000&&!(view->property("pgn_results_network").toBool()&&!view->property("pgn_results_loading").toBool()))app.processEvents(QEventLoop::AllEvents,50);
    check(view->property("pgn_results_network").toBool(),"a computer without a ticket shows the network");
    check(view->property("pgn_results_best_rows").toInt()==3&&view->property("pgn_results_recent_rows").toInt()==3,"three gaps, the audit pay left out");
    check(view->property("pgn_results_points").toLongLong()==3,"the count is the Golds and rosettes of the chain");
    auto* best=view->findChild<QTableWidget*>("pgn-results-best");auto* recent=view->findChild<QTableWidget*>("pgn-results-recent");
    check(best&&best->item(0,0)&&best->item(0,0)->text()=="1482"&&best->item(1,0)->text()=="1300"&&best->item(2,0)->text()=="1100","BEST in merit order");
    check(recent&&recent->item(0,0)&&recent->item(0,0)->text()=="1100"&&recent->item(1,0)->text()=="1482","RECENT in block order");
    check(best&&best->item(0,0)&&best->item(0,0)->data(Qt::UserRole+1).toString().contains("Gold"),"a Gold stays a Gold");
    check(best&&best->item(1,0)&&best->item(1,0)->data(Qt::UserRole+1).toString().contains("Silver"),"a Silver stays a Silver");
    check(best&&best->item(2,0)&&best->item(2,0)->data(Qt::UserRole+1).toString().contains("Rust"),"a Rust stays a Rust");
    check(best&&best->item(1,0)&&best->item(1,0)->toolTip().contains("[1999998, 2001298]"),"the exact upper prime, carries included");
    bool titled=false;for(auto* label:view->findChildren<QLabel*>())titled|=label->text()=="BEST · largest gaps of the network";
    check(titled,"the title says the gaps are the network's");
    delete view;
    if(failures)return 1;
    std::cout<<"PASS network gaps in tab 01 without a ticket: merit index, Gold/Silver/Rust kept, audits left out, exact upper prime, titles\n";
    return 0;
}
