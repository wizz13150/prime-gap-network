#include "ui/network_work_view.h"
#include <QJsonDocument>
#include <QSettings>
#include <QTemporaryDir>
#include <iostream>

namespace {
using View = pgn::ui::NetworkWorkView;
constexpr qint64 firstTime = 1797177600;
const QString first(64, 'a'), second(64, 'b');

QJsonObject pageOf(QString block, bool signedHour = false)
{
    QJsonArray leases, reports, audits;
    for (int i = 1; i <= 20; ++i) {
        const auto id = QString("%1").arg(i, 64, 16, QLatin1Char('0'));
        const auto root = QString("%1").arg(i+40, 64, 16, QLatin1Char('0'));
        QJsonObject lease{{"request",id},{"ticket_number",QString::number(i)},
            {"start",QString::number(i*100)},{"end",QString::number(i*100+100)},
            {"state","audits_passed"},{"report_root",root},{"settlement_height",165}};
        if (signedHour && i==1) {
            lease.insert("issued_time",firstTime-300);
            lease.insert("deadline_clock","issuer_time");
            lease.insert("compute_deadline_source","issuer_hour");
            lease.insert("deadline_time",firstTime+3300);
        }
        leases.append(lease);
        reports.append(QJsonObject{{"request_id",id},{"report_root",root},{"block",block},
            {"height",165},{"commitment_block",block},{"commitment_height",165}});
        audits.append(QJsonObject{{"request_id",id},{"audited",true}});
    }
    return {{"leases",leases},{"reports",reports},{"audits",audits},
        {"bestblockhash",block},{"genesis",QString(64,'c')},{"height",165},{"active_lease_count",20}};
}

QJsonObject test(bool late, bool mismatch=false)
{
    auto page = pageOf(first);
    std::vector<std::function<void(QString,qint64)>> pending;
    int calls = 0;
    View view([&](int, View::Result complete){complete(page,{});},
              [&](const QString&, View::Result complete){complete(page,{});});
    view.setBlockTimeReader([&](qint64 height, auto done){
        if (height != 165) std::exit(2);
        ++calls;
        if (late && calls==1) pending.push_back(done);
        else if (mismatch && page["bestblockhash"]==second) done(first,firstTime);
        else done(page["bestblockhash"].toString(),page["bestblockhash"]==first ? firstTime : firstTime+7200);
    });
    view.resize(1200,850);
    view.show();
    const auto pump=[](){ for(int n=0;n<4;++n) QApplication::processEvents(); };
    auto* refresh = dynamic_cast<QPushButton*>(view.findChild<QObject*>("pgn-work-refresh"));
    auto* table = dynamic_cast<QTableWidget*>(view.findChild<QObject*>("pgn-network-ticket-table"));
    if (!refresh || !table) std::exit(3);
    // Read through the production action. Showing the view queues its own refresh.
    refresh->click();
    pump();
    if (table->rowCount()!=20) std::exit(3);
    const auto date=[](qint64 seconds) {
        return QDateTime::fromSecsSinceEpoch(seconds).toString("yyyy-MM-dd HH:mm");
    };
    auto counts=[&](){
        int old=0,current=0,settled=0,signedCount=0;
        for(int i=0;i<table->rowCount();++i) {
            const auto issued=table->item(i,5)->text(), bound=table->item(i,5)->toolTip(), expiry=table->item(i,6)->text();
            old += issued=="—" && bound.contains(date(firstTime));
            current += issued=="—" && bound.contains(date(firstTime+7200));
            settled += expiry == "Settled";
            signedCount += issued==date(firstTime-300) && expiry=="Settled";
        }
        return QJsonObject{{"old",old},{"current",current},{"settled",settled},
                           {"signed",signedCount},{"calls",calls},{"count",table->rowCount()}};
    };
    QJsonObject result{{"initial",counts()}};
    page=pageOf(second);
    refresh->click();
    pump();
    for (auto& finish:pending) finish(first,firstTime);
    pump();
    result.insert("replacement",counts());
    if(mismatch){
        mismatch=false;
        refresh->click();
        pump();
        result.insert("recovered",counts());
    }
    page=pageOf(second,true);
    refresh->click();
    pump();
    result.insert("mixed",counts());
    return result;
}

QJsonObject staleDetail()
{
    auto one=[](QString hash) {
        auto row=pageOf(hash);
        for (auto k : {"leases","reports","audits"}) row.insert(k,QJsonArray{row[k].toArray().first()});
        row.insert("active_lease_count",1);
        return row;
    };
    auto page=one(first);
    page.insert("audits",QJsonArray{});
    View::Result next;
    View view([&](int, View::Result complete){complete(page,{});},
              [&](const QString&, View::Result complete){
                  if (page["bestblockhash"]==first) complete(one(first),{});
                  else next=std::move(complete);
              });
    view.resize(1200,850);view.show();
    const auto pump=[](){for(int n=0;n<4;++n) QApplication::processEvents();};
    auto* refresh=dynamic_cast<QPushButton*>(view.findChild<QObject*>("pgn-work-refresh"));
    if(!refresh)std::exit(4);
    refresh->click();pump();
    auto selected=[&](){return view.property("pgn_selected_ticket_evidence").toJsonObject()
                             .value("bestblockhash").toString();};
    // The tab opens with no ticket selected (Alex): the reader picks one.
    auto* table=dynamic_cast<QTableWidget*>(view.findChild<QObject*>("pgn-network-ticket-table"));
    if(!table||!table->rowCount())std::exit(6);
    table->selectRow(0);pump();
    QJsonObject result{{"before",selected()}};
    page=one(second);
    page.insert("audits",QJsonArray{});
    refresh->click();pump();
    result.insert("waiting",selected());
    if(!next)std::exit(5);
    auto foreign=std::move(next);next={};
    foreign(one(first),{});pump();
    result.insert("foreign",selected());
    refresh->click();pump();
    if(next)next(one(second),{});
    pump();
    result.insert("after",selected());
    return result;
}
}

int main(int argc,char **argv)
{
    QApplication app(argc,argv);
    QTemporaryDir settings;
    if (!settings.isValid()) return 7;
    app.setOrganizationName("Isolated");
    app.setApplicationName("NetworkBlockTimes");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, settings.path());
    const QJsonObject observations{{"cached",test(false)},{"late",test(true)},
                                   {"mismatch",test(false,true)},{"thin",staleDetail()}};
    std::cout << QJsonDocument(observations).toJson(QJsonDocument::Compact).toStdString();
}
