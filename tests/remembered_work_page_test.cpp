// Tab 02 at opening: the page of the Core alone, completed by the last page of the node's service (Alex, 22 Dec 2026).
#include "ui/remembered_work_page.h"
#include <QCoreApplication>
#include <QTemporaryDir>
#include <iostream>
using pgn::ui::RememberedWorkPage;

int main(int argc,char** argv){
    QCoreApplication app(argc,argv);
    int checks=0,failures=0;
    const auto check=[&](bool yes,const char* why){++checks;if(!yes){++failures;std::cout<<"FAIL "<<why<<std::endl;}};
    constexpr qint64 now=1797966000;
    const QString chain(64,'a');
    const auto id=[](int n){return QString::number(n,16).rightJustified(64,'0');};
    const auto settled=[&](int n,qint64 issued){
        QJsonObject lease{{"request",id(n)},{"ticket_number",QString::number(n)},{"start",QString::number(n*10)},{"end",QString::number(n*10+10)},
            {"miner_script","0014aa"},{"report_root",id(n+5000)},{"settlement_height",800}};
        if(issued>0){lease.insert("issued_time",issued);lease.insert("issued_time_source","issuer_wall");}
        return lease;};
    const auto pending=[&](int n,qint64 issued,bool report=true){
        QJsonObject lease{{"request",id(n)},{"ticket_number",QString::number(n)},{"start",QString::number(n*10)},{"end",QString::number(n*10+10)},
            {"miner_script","0014aa"},{"source","gateway_pending"},{"state",report?"report_submitted":"assigned"}};
        if(report)lease.insert("report_root",id(n+5000));
        if(issued>0){lease.insert("issued_time",issued);lease.insert("deadline_time",issued+3600);}
        return lease;};
    const auto page=[&](const QJsonArray& leases,int total,const QString& genesis){
        QJsonArray reports;for(const auto& value:leases)if(value.toObject().contains("report_root"))reports.append(QJsonObject{{"request_id",value.toObject().value("request")}});
        return QJsonObject{{"genesis",genesis},{"height",843},{"bestblockhash",id(9)},{"active_lease_count",total},{"leases",leases},{"reports",reports},{"audits",QJsonArray{}}};};
    const auto lease=[](const QJsonObject& from,int row){return from.value("leases").toArray().at(row).toObject();};
    QTemporaryDir folder;const auto file=folder.filePath("last-tickets.json");

    const auto core=page({settled(10,0),settled(11,0),settled(12,0),settled(13,0)},4,chain);
    RememberedWorkPage first(file);
    check(first.complete(core,now)==core,"nothing kept yet: the page of the Core as it is");

    // The last session: 20 searching, 21 reported, 22 past its hour, 12 not settled yet, 10 and 11 settled.
    const auto last=page({pending(20,now-600,false),pending(21,now-1200),pending(22,now-3600),pending(12,now-3000),settled(10,now-9000),settled(11,now-9100)},6,chain);
    check(first.keep(last,now-120),"the page of the service is kept");
    check(!first.keep(page({pending(23,now-10)},1,chain),now-100),"not written again within 30 s");
    check(!first.keep(last,now-60),"nor when no ticket changed");

    RememberedWorkPage next(file);const auto done=next.complete(core,now);
    check(done.value("leases").toArray().size()==6,"the two tickets still in their hour, then the four of the chain");
    check(lease(done,0).value("ticket_number")=="20"&&lease(done,1).value("ticket_number")=="21","the tickets under way stand first");
    check(lease(done,2).value("ticket_number")=="10"&&lease(done,2).value("issued_time").toInteger()==now-9000&&lease(done,3).value("issued_time").toInteger()==now-9100,"a settled ticket has its hour at once");
    check(lease(done,4).value("ticket_number")=="12"&&lease(done,4).contains("settlement_height")&&lease(done,4).value("issued_time").toInteger()==now-3000,"settled while Horizon was closed: settled, with its hour");
    check(!lease(done,5).contains("issued_time"),"an hour nobody gave is not invented");
    check(done.value("active_lease_count").toInteger()==6&&done.value("height")==core.value("height")&&done.value("bestblockhash")==core.value("bestblockhash"),"the head stays the one of the Core");
    check(done.value("reports").toArray().size()==5,"with their reports");
    const auto evidence=next.ticket(id(21));
    check(evidence.value("leases").toArray().size()==1&&lease(evidence,0).value("ticket_number")=="21"&&evidence.value("reports").toArray().size()==1,"a click on a ticket under way shows its evidence");
    check(next.ticket(id(10)).isEmpty()&&next.ticket(id(77)).isEmpty(),"every other ticket is still read from the chain");
    check(next.complete(core,now+4000).value("leases").toArray().size()==4,"an hour later no old ticket comes back");
    const auto other=page({settled(10,0)},1,QString(64,'b'));
    check(next.complete(other,now)==other,"another chain takes nothing");

    {   // Before the node answers: the kept page by itself (Alex, 23 Dec 2026).
        RememberedWorkPage opening(file);const auto kept=opening.alone(chain,now);
        check(kept.value("leases").toArray().size()==5&&kept.value("genesis")==chain,"every kept ticket but the one whose hour is over");
        QStringList numbers;for(const auto& value:kept.value("leases").toArray())numbers<<value.toObject().value("ticket_number").toString();
        check(numbers==QStringList({"20","21","12","10","11"}),"in the order they had");
        check(opening.ticket(id(21)).value("leases").toArray().size()==1,"and a click on one under way shows its evidence");
        check(opening.alone(QString(64,'b'),now).isEmpty()&&opening.alone({},now).isEmpty(),"never the tickets of another chain");
        check(opening.complete(core,now)==done,"the page of the Core is completed as before");
        RememberedWorkPage none(folder.filePath("none.json"));check(none.alone(chain,now).isEmpty(),"nothing kept, nothing shown");
    }
    {   // The band above the tickets opens on what was known too, with its block; never a part of it.
        const auto elsewhere=file+".band";auto seen=page({settled(10,0)},1,chain);
        seen.insert("bestblockhash",QString(64,'c'));seen.insert("height",874);
        check(RememberedWorkPage(elsewhere).keep(seen,now)&&!RememberedWorkPage(elsewhere).alone(chain,now).contains("height"),"no coverage, no block kept");
        const QJsonObject coverage{{"genesis",chain},{"height",874},{"validated_ranges",3706}};seen.insert("scientific_coverage",coverage);
        check(RememberedWorkPage(elsewhere).keep(seen,now),"the page and its band are kept");
        const auto kept=RememberedWorkPage(elsewhere).alone(chain,now);
        check(kept.value("scientific_coverage")==coverage&&kept.value("height").toInt()==874&&kept.value("bestblockhash")==QString(64,'c'),"the band comes back whole");
    }
    auto foreign=settled(12,0);foreign.insert("miner_script","0014bb");
    check(!lease(next.complete(page({foreign},1,chain),now),2).contains("issued_time"),"the hour of one miner is never given to another");
    QJsonArray full;for(int n=100;n<200;++n)full.append(settled(n,0));
    check(next.complete(page(full,3000,chain),now).value("leases").toArray().size()==100,"a page stays a page");
    {QFile broken(file);check(broken.open(QIODevice::WriteOnly)&&broken.write("{\"schema\":")>0,"broken file written");}
    check(RememberedWorkPage(file).complete(core,now)==core,"a damaged file changes nothing");
    {   // Written by another thread than the interface's (Alex, 22 Dec 2026: the window must never wait for the disk).
        const auto elsewhere=file+".beside";RememberedWorkPage beside(elsewhere,true);
        check(beside.keep(page({settled(10,0)},1,chain),now),"the page is taken");QThreadPool::globalInstance()->waitForDone();
        check(QFile::exists(elsewhere)&&!RememberedWorkPage(elsewhere).ticket(id(10)).contains("error"),"the page is on the disk");
        QFile written(elsewhere);check(written.open(QIODevice::ReadOnly)&&QJsonDocument::fromJson(written.readAll()).object().value("leases").toArray().size()==1,"and it is whole");
        check(!beside.keep(page({settled(11,0)},1,chain),now+5),"still one write per half minute");
        check(beside.keep(page({settled(11,0)},1,chain),now+31),"and the next one follows");QThreadPool::globalInstance()->waitForDone();
        // A write that failed (its folder is a file) is offered again at the next reading, not half a minute later.
        RememberedWorkPage nowhere(elsewhere+"/inside.json",true);
        check(nowhere.keep(page({settled(12,0)},1,chain),now),"the page is taken");QThreadPool::globalInstance()->waitForDone();
        check(nowhere.keep(page({settled(12,0)},1,chain),now+1),"a write that failed is tried again at the next reading");QThreadPool::globalInstance()->waitForDone();
        // Held by a shared pointer, the kept file is read beside the interface before the Core's page is completed.
        const auto shared=std::make_shared<RememberedWorkPage>(elsewhere,true);bool answered=false;
        shared->whenRead([&]{answered=true;});check(!answered,"the kept file is read on the interface's thread");
        QThreadPool::globalInstance()->waitForDone();QCoreApplication::processEvents();check(answered,"the kept file is never said read");
        bool again=false;shared->whenRead([&]{again=true;});check(again,"a file already read is read again");
    }
    {   // Horizon closes: the next opening shows the last page seen, not one half a minute older (Alex, 24 Dec 2026).
        const auto last=file+".last";RememberedWorkPage closing(last,true);auto seen=page({settled(10,0)},1,chain);seen.insert("active_lease_count",5921);
        check(closing.keep(seen,now)&&!closing.keep(seen,now+31),"a page that shows the same is not written again");QThreadPool::globalInstance()->waitForDone();
        check(!closing.flush(),"and closing has nothing to write");
        auto newer=seen;newer.insert("active_lease_count",5922);check(closing.keep(newer,now+35),"another count is kept too");QThreadPool::globalInstance()->waitForDone();
        auto newest=page({settled(11,0),settled(10,0)},2,chain);newest.insert("active_lease_count",5923);closing.keep(newest,now+36);QThreadPool::globalInstance()->waitForDone();closing.flush();
        const auto again=RememberedWorkPage(last).alone(chain,now+60);
        check(again.value("leases").toArray().size()==2&&again.value("active_lease_count").toInt()==5923&&again.value("seen_at").toInteger()==now+36,"the last page seen, its count and its hour are not kept");
        check(!closing.flush(),"closing writes the same page twice");
    }
    std::cout<<(failures?"FAIL ":"PASS ")<<checks<<" checks, "<<failures<<" failures"<<std::endl;
    return failures?1:0;
}
