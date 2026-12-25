// R25. No saved data. Registration can precede or follow the first visit.
#include "ui/social_view.h"
#include "social/social_leaderboard.h"
#include <QApplication>
#include <QDir>
#include <QSettings>
#include <QTableWidget>
#include <QPushButton>
#include <QJsonDocument>
#include <QThreadPool>
#include <QTimeZone>
#include <iostream>

namespace {
using namespace pgn::social;
const Identity identity{QString(64,'a'),"0014"+QString(40,'c')};
struct Call { ReadRequest request; Services::Reply reply; };
QJsonObject snapshot(Window period){
    const bool today=period==Window::Day;
    const QJsonObject row{{"operator_id",QString(64,'1')},{"display_name","AsterTest"},
        {"tickets_reported","2"},{"tickets_validated","2"},{"audits_finalized_valid","1"},
        {"validated_search_positions",today?"11":"29"},{"last_activity_height",79}};
    QJsonObject out{{"schema","PGN_LEADERBOARD_V1"},{"genesis",identity.genesis},
        {"bestblockhash",QString(64,'b')},{"height",80},{"offset",0},{"next_offset",1},
        {"total",1},{"more",false},{"sort","validated_search_positions_desc_then_operator_id_asc"},
        {"rows",QJsonArray{row}}};
    if(today){
        const auto start=QDateTime::currentDateTimeUtc().date().startOfDay(QTimeZone::utc()).toSecsSinceEpoch();
        out.insert("period","today_utc");out.insert("utc_start",start);out.insert("utc_end",start+86400);
        out.insert("history_complete",true);out.insert("event_time_source","canonical_block_header_time");
        out.insert("validation_date_scope","latest_current_qualification_episode");
    }
    return out;
}
QJsonObject observe(QString order){
    QVector<Call> pending;
    int requests=0;
    Services services;
    services.read=[&](ReadRequest request,Services::Reply reply){
        if(request.section!=Section::Miners)return;
        ++requests;
        pending.append({request,std::move(reply)});
    };
    pgn::ui::SocialView view(QDir::current().filePath("drafts"),services);
    view.resize(1360,820);
    view.setLeaderboardCacheScope(QDir::current().filePath("leaderboard"),identity.genesis);
    view.show();
    if(order=="after")view.selectSection(Section::Miners);
    view.setIdentity(identity);
    auto* table=dynamic_cast<QTableWidget*>(view.findChild<QObject*>("pgn-social-miners"));
    auto* today=dynamic_cast<QPushButton*>(view.findChild<QObject*>("pgn-social-period-today"));
    auto* total=dynamic_cast<QPushButton*>(view.findChild<QObject*>("pgn-social-period-total"));
    if(!table||!today||!total)throw std::runtime_error("Ranking controls unavailable");
    auto capture=[&]{
        QJsonArray rows;
        for(int i=0;i<table->rowCount();++i){
            auto* name=table->item(i,0);
            if(!name)throw std::runtime_error("Ranking item unavailable");
            QJsonArray row{name->data(Qt::UserRole).toString()};
            for(int col=0;col<table->columnCount();++col){
                auto* item=table->item(i,col);
                row.append(item?item->text():QString{});
            }
            rows.append(row);
        }
        return QJsonObject{{"total",total->isChecked()},{"today",today->isChecked()},
            {"visible",table->isVisible()},{"rows",rows}};
    };
    auto deliver=[&]{
        while(!pending.isEmpty()){
            auto call=pending.takeFirst();
            if(call.request.window!=Window::AllTime&&call.request.window!=Window::Day)continue;
            Snapshot decoded;
            auto error=decodeLeaderboard(call.request,snapshot(call.request.window),decoded);
            if(error.isEmpty())error=validate(decoded,call.request);
            if(!error.isEmpty())throw std::runtime_error(error.toStdString());
            call.reply(std::move(decoded),{});
        }
        QApplication::processEvents();
    };
    if(order=="preload"){
        QApplication::processEvents();
        deliver();
    }
    const int beforeOpen=requests;
    if(order!="after")view.selectSection(Section::Miners);
    QApplication::processEvents();
    QJsonObject out{{"readBeforeClick",requests},{"beforeOpen",beforeOpen},{"waiting",capture()}};
    deliver();
    out.insert("automatic",capture());
    today->click();deliver();out.insert("today",capture());
    total->click();deliver();out.insert("manual",capture());
    return out;
}
}
int main(int argc,char** argv){
    QApplication app(argc,argv);
    app.setOrganizationName("Isolated");
    app.setApplicationName("FirstRanking");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,QDir::currentPath());
    QThreadPool::globalInstance()->setMaxThreadCount(1);
    if(argc!=2||app.platformName()!="offscreen"||QDir::currentPath()!=QDir::fromNativeSeparators(qEnvironmentVariable("PGN_HORIZON_HOME")))return 2;
    try{
        const auto out=observe(QString::fromLatin1(argv[1]));
        QThreadPool::globalInstance()->waitForDone();
        std::cout<<QJsonDocument(out).toJson(QJsonDocument::Compact).constData()<<'\n';
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 3;}
}
