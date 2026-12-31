#include <QDir>
// R21. Keep the first map response pending and vary the arrival order of the audit page.
#include "ui/network_work_view.h"
#include "booking/decimal_range.cpp"
#include "ui/scientific_coverage_presentation.cpp"
#include <QApplication>
#include <QSettings>
#include <QJsonDocument>
#include <iostream>
#include <new>

namespace {
const QString origin="147573952589676412928",limit="39614081257132168796771975168";
QJsonObject snapshot(){
    QJsonObject stages;
    for(const auto* name:pgn::wallet::AtlasStates)
        stages.insert(name,QJsonObject{{"tickets",0},{"positions","0"}});
    return {{"schema","PGN_TICKET_ATLAS_V1"},{"genesis",QString(64,'a')},{"bestblockhash",QString(64,'b')},
        {"height",150},{"current_assignments_complete",true},{"range_origin",origin},{"range_limit",limit},
        {"ticket_width","2500000000000"},{"start",origin},{"end",limit},
        {"tracked_assignments",0},{"visible_assignments",0},{"details_truncated",false},
        {"details",QJsonArray{}},{"totals",stages},
        {"bins",QJsonArray{QJsonObject{{"start",origin},{"end",limit},{"stages",stages}}}}};
}
}

int main(int argc,char** argv){
    QApplication app(argc,argv);
    app.setOrganizationName("Isolated");
    app.setApplicationName("Framing");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,QDir::currentPath());
    if(argc!=2||app.platformName()!="offscreen"||QDir::currentPath()!=QDir::fromNativeSeparators(qEnvironmentVariable("PGN_HORIZON_HOME")))return 2;
    const auto order=QString::fromLatin1(argv[1]);
    using namespace pgn::ui;
    TicketAtlasView::Reply pending;
    NetworkWorkView view([](int,auto){},[](const QString&,auto){},nullptr,
        [&](const QString&,const QString&,int,TicketAtlasView::Reply done){pending=std::move(done);});
    view.resize(1360,820);
    view.show();
    // 30 Dec 2026, Beta 156 closed by itself (stack overflow in the regular expression library): as in the application,
    // a change of the view projects the audits again. The first framing happens inside that projection and must not ask
    // for it once more.
    QJsonArray projected;
    view.onAtlasProjectionChanged=[&]{if(!projected.isEmpty())view.auditProjection(projected,&view);};
    view.prepareStartupMap();
    QApplication::processEvents();
    auto* bar=static_cast<TicketAtlasView*>(view.findChild<QWidget*>("pgn-ticket-atlas"));
    if(!bar||!pending)return 3;
    auto bounds=[&]{
        return QJsonArray{bar->property("pgn_ticket_atlas_start").toString(),
                          bar->property("pgn_ticket_atlas_end").toString(),
                          bar->property("pgn_ticket_atlas_bit_scale").toBool()};
    };
    auto observe=[&](QString first,QString end){
        const QJsonArray rows{QJsonObject{{"start",first},{"end",end},{"request_id",QString(64,'c')}}};
        projected=rows;
        view.observeAuditRows(rows);
        view.auditProjection(rows,&view);
    };
    auto firstPage=[&]{observe("150000000000000000000","150000002500000000000");};
    auto zoom=[&]{view.atlasCommand({{"action","zoom"},{"steps",1},{"x_ppm",500000}});};
    QJsonObject out{{"initial",bounds()}};
    if(order=="before")firstPage();
    pending(snapshot(),{});
    out.insert("reply",bounds());
    out.insert("error",bar->property("pgn_ticket_atlas_error").toString());
    if(order=="manual")zoom();
    out.insert("beforePage",bounds());
    firstPage();
    out.insert("focused",bounds());
    observe("150000000100000000000","150000002400000000000");
    out.insert("inside",bounds());
    observe("150000001000000000000","150000001100000000000");
    out.insert("narrow",bounds());
    firstPage();
    if(order!="manual")zoom();
    out.insert("manual",bounds());
    observe("151000000000000000000","151000002500000000000");
    out.insert("later",bounds());
    view.atlasCommand({{"action","active"}});
    out.insert("explicit",bounds());
    // A listener that moves the view again is not called back from inside itself, and one that fails is still called next time.
    const QJsonObject step{{"action","zoom"},{"steps",1},{"x_ppm",500000}};
    int depth=0,deepest=0,calls=0;
    bar->onViewportChanged=[&]{deepest=std::max(deepest,++depth);if(depth<4)bar->embeddedCommand(step);--depth;};
    bar->embeddedCommand(step);
    out.insert("deepest",deepest);
    bar->onViewportChanged=[&]{++calls;throw std::bad_alloc();};
    for(int i=0;i<2;++i)try{bar->embeddedCommand(step);}catch(const std::bad_alloc&){}
    out.insert("callsAfterFailure",calls);
    std::cout<<QJsonDocument(out).toJson(QJsonDocument::Compact).constData()<<'\n';
}
