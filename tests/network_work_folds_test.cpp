// Tab 02 as Alex sees it (22 Dec 2026): the real NetworkWorkView, its graph and its bar in a real WebView2, off the
// screen. It takes the pictures Alex validates and measures a drag of the split between the graph and the table.
// Arguments: <folder> <name>. Never shown on the screen: the window lives at -30000, -30000 and takes no focus.
#include "ui/network_work_view.h"
#include "ui/audit_animation_view.h"
#include "ui/audit3d/audit_native_surface.h"
#include "ui/panel_style.h"
#include "ui/render/horizon_workspace_style.h"
#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QImage>
#include <QJsonDocument>
#include <QPainter>
#include <QSettings>
#include <QSplitter>
#include <QSplitterHandle>
#include <QTemporaryDir>
#include <algorithm>
#include <cstdio>
#include <memory>

using pgn::ui::NetworkWorkView;
namespace {
const QString genesis(64,'a'),tip=QString(63,'b')+"1";
constexpr qint64 origin=1000000000,width=1000000,tickets=2900,domain=4000;
constexpr int height=2400;
const char* const stages[]{"assigned","pending_audits","audits_assigned","audits_passed","audit_failed"};
QString id(qint64 number){return QString::number(number,16).rightJustified(64,'0');}
int stageOf(qint64 number){
    if(number>tickets-6)return 0;                        // the newest are still searched
    const int k=int(number*7919%23);
    return k<2?1:k<5?2:k==5?4:3;
}
QJsonObject lease(qint64 number,qint64 now){
    const auto start=QString::number(origin+(number-1)*width),end=QString::number(origin+number*width);
    QJsonObject row{{"request",id(number)},{"ticket_number",QString::number(number)},{"start",start},{"end",end},
                    {"issued",height-int((tickets-number)/2)},{"issued_time",now-(tickets-number)*90-600},
                    {"deadline_time",now-(tickets-number)*90+3000},{"deadline_clock","issuer_time"},
                    {"miner_script","0014"+QString(40,QChar('0'+int(number%7)))}};
    if(stageOf(number)==0){row.insert("state","assigned");return row;}
    row.insert("state","reported");row.insert("report_root",QString(64,'c'));row.insert("settlement_height",height-int((tickets-number)/3));
    return row;
}
QJsonObject page(int offset){
    const qint64 now=QDateTime::currentSecsSinceEpoch();QJsonArray leases,reports,audits;
    for(qint64 number=tickets-offset;number>std::max<qint64>(0,tickets-offset-100);--number){
        leases.append(lease(number,now));const int stage=stageOf(number);if(!stage)continue;
        reports.append(QJsonObject{{"request_id",id(number)},{"report_root",QString(64,'c')},{"block",QString(64,'d')},{"height",height-10}});
        QJsonArray jobs;
        if(stage==2)jobs={QJsonObject{{"slot",0},{"attempt",0},{"state","assigned"}},QJsonObject{{"slot",1},{"attempt",0},{"state","committed"}}};
        if(stage==4)jobs={QJsonObject{{"slot",0},{"attempt",0},{"state","failed"}}};
        audits.append(QJsonObject{{"request_id",id(number)},{"audited",stage==3},{"jobs",jobs}});
    }
    return {{"leases",leases},{"reports",reports},{"audits",audits},{"genesis",genesis},{"bestblockhash",tip},{"height",height},{"active_lease_count",tickets}};
}
// A map Core would give for any viewport: exact bins, totals and at most 100 details.
QJsonObject atlas(const QString& from,const QString& to,int bins){
    const qint64 limit=origin+domain*width,first=from.isEmpty()?origin:from.toLongLong(),last=from.isEmpty()?limit:to.toLongLong();
    const qint64 span=last-first,cells=std::max<qint64>(1,std::min<qint64>(bins,span));
    QList<std::array<qint64,5>> positions(cells),counts(cells);std::array<qint64,5> sum{},seen{};QList<qint64> visible;
    for(qint64 n=1;n<=tickets;++n){
        const qint64 a=origin+(n-1)*width,b=a+width;if(b<=first||a>=last)continue;visible.append(n);const int s=stageOf(n);++seen[s];
        for(qint64 c=std::max<qint64>(0,(std::max(a,first)-first)*cells/span);c<cells;++c){
            const qint64 ca=first+span*c/cells,cb=c+1==cells?last:first+span*(c+1)/cells;if(ca>=b)break;
            const qint64 used=std::min(b,cb)-std::max(a,ca);if(used<=0)continue;positions[c][s]+=used;++counts[c][s];sum[s]+=used;}
    }
    QJsonArray cellsOut;
    for(qint64 c=0;c<cells;++c){QJsonObject held;for(int s=0;s<5;++s)held.insert(stages[s],QJsonObject{{"tickets",counts[c][s]},{"positions",QString::number(positions[c][s])}});
        cellsOut.append(QJsonObject{{"start",QString::number(first+span*c/cells)},{"end",QString::number(c+1==cells?last:first+span*(c+1)/cells)},{"stages",held}});}
    QJsonObject totals;for(int s=0;s<5;++s)totals.insert(stages[s],QJsonObject{{"tickets",seen[s]},{"positions",QString::number(sum[s])}});
    QJsonArray details;const qsizetype shown=std::min<qsizetype>(visible.size(),100);
    for(qsizetype k=0;k<shown;++k){const qint64 n=visible[visible.size()<=100?k:k*visible.size()/100];
        details.append(QJsonObject{{"request",id(n)},{"start",QString::number(origin+(n-1)*width)},{"end",QString::number(origin+n*width)},
                                   {"ticket_number",QString::number(n)},{"stage",stages[stageOf(n)]},{"miner_script","0014"+QString(40,QChar('0'+int(n%7)))}});}
    return {{"schema","PGN_TICKET_ATLAS_V1"},{"genesis",genesis},{"bestblockhash",tip},{"height",height},{"current_assignments_complete",true},
            {"range_origin",QString::number(origin)},{"range_limit",QString::number(limit)},{"ticket_width",QString::number(width)},
            {"start",QString::number(first)},{"end",QString::number(last)},{"tracked_assignments",tickets},{"visible_assignments",visible.size()},
            {"details_truncated",visible.size()>100},{"details",details},{"totals",totals},{"bins",cellsOut}};
}
QJsonObject activity(){
    QJsonObject totals{{"active_reports",0},{"active_jobs",0},{"recent_reports",0},{"passed_audits_since_height",0},{"selected_active_reports",0},{"selected_recent_reports",0}};
    return {{"schema","PGN_AUDIT_ACTIVITY_V1"},{"state",QJsonObject{{"genesis",genesis},{"bestblockhash",tip},{"height",height}}},
            {"scope","global_counts_with_bounded_public_job_rows"},{"rebase",true},{"truncated",false},{"totals",totals},{"audits",QJsonArray{}}};
}
// The graph: one block every 150 s, newest first, as Core's ticket series.
QJsonObject series(int offset,int limit){
    const qint64 now=QDateTime::currentSecsSinceEpoch();QJsonArray blocks;
    for(int k=offset;k<std::min(height,offset+limit);++k){const int h=height-k;blocks.append(QJsonArray{now-qint64(k)*150,3+(h*37%11)+(h/200%3)*2});}
    QJsonObject view{{"state",QJsonObject{{"bestblockhash",tip},{"height",height}}},{"offset",offset},{"blocks",blocks},{"previous",QString(64,'e')}};
    if(limit==1)view.insert("winner_script","0014"+QString(40,'3'));
    return view;
}
QString unquote(const QString& json){const auto doc=QJsonDocument::fromJson(("["+json+"]").toUtf8());return doc.array().first().toString();}
}

int main(int argc,char** argv){
    qputenv("QT_QPA_PLATFORM","windows"); // WebView2 needs a real window; it stays off the screen.
    QApplication app(argc,argv);app.setStyleSheet(pgn::ui::dataPanelStyle());
    if(argc!=3)return 2;
    QTemporaryDir settingsHome;QSettings::setDefaultFormat(QSettings::IniFormat);QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,settingsHome.path());
    app.setOrganizationName("PGN-QA");app.setApplicationName("tab-02-folds");
    const QDir folder(QString::fromLocal8Bit(argv[1]));QDir().mkpath(folder.path());const QString name=QString::fromLocal8Bit(argv[2]);
    QJsonObject report{{"name",name}};int failures=0;
    const auto need=[&](bool ok,const QString& what){report.insert("check: "+what,ok);if(!ok){++failures;std::printf("FAIL %s\n",qPrintable(what));}};

    QWidget window;window.setStyleSheet("QMainWindow,QWidget{background:#010b10;color:#c9eee7;}"+HorizonWorkspaceControlStyle());
    auto* box=new QVBoxLayout(&window);box->setContentsMargins(0,0,0,0);
    int projections=0;
    auto* view=new NetworkWorkView([](int offset,auto done){done(page(offset),{});},[](const QString& request,auto done){
        auto one=page(0);for(const auto* key:{"leases","reports","audits"}){QJsonArray rows;for(const auto& row:one[key].toArray())if(row.toObject()[key==QString("leases")?"request":"request_id"].toString()==request)rows.append(row);one[key]=rows;}done(one,{});},
        nullptr,[](const QString& start,const QString& end,int bins,auto done){done(atlas(start,end,bins),{});});
    auto* animation=new pgn::ui::AuditAnimationView([](qint64,const QString&,const QJsonArray&,auto done){done(activity(),{});},
        [view,&projections](const QJsonArray& rows,QWidget* surface){++projections;return view->auditProjection(rows,surface);});
    animation->setTicketSeriesReader([](int offset,int limit,auto done){done(series(offset,limit),{});});
    view->onAtlasProjectionChanged=[animation]{animation->reproject();};
    animation->onAtlasCommand=[view](const QJsonObject& command){view->atlasCommand(command);};
    view->setAuditAnimation(animation);box->addWidget(view);
    window.resize(1600,980);window.setAttribute(Qt::WA_ShowWithoutActivating);window.setWindowFlag(Qt::Tool,true);window.move(-30000,-30000);window.show();

    pgn::audit3d::Surface* surface=nullptr;for(auto* child:animation->findChildren<QWidget*>())if(auto* s=dynamic_cast<pgn::audit3d::Surface*>(child))surface=s;
    auto* split=view->findChild<QSplitter*>("pgn-network-map-split");auto* table=view->findChild<QTableWidget*>("pgn-network-ticket-table");
    if(!surface||!split||!table){std::printf("tab 02 not built\n");return 3;}

    // One step after another; each says when it is done.
    QList<std::function<void(std::function<void()>)>> steps;qsizetype at=0;std::function<void()> next;
    next=[&]{if(at>=steps.size()){app.quit();return;}auto step=steps[at++];step([&]{QTimer::singleShot(0,&app,[&]{next();});});};
    const auto waitFor=[&](std::function<bool()> ready,int ms,QString what){return [=,&app,&need](std::function<void()> done){
        auto clock=std::make_shared<QElapsedTimer>();clock->start();auto* poll=new QTimer(&app);poll->setInterval(40);
        QObject::connect(poll,&QTimer::timeout,&app,[=,&need]{if(!ready()&&clock->elapsed()<ms)return;poll->stop();poll->deleteLater();need(ready(),what);done();});poll->start();};};
    const auto pause=[&](int ms){return [ms,&app](std::function<void()> done){QTimer::singleShot(ms,&app,done);};};
    const auto evaluate=[&](QString script,std::function<void(QString)> then){surface->evaluate(script,[then](QString json){then(json);});};
    // The window as drawn by Qt, the WebView's own pixels laid over its place.
    const auto shot=[&](QString file,std::function<void(QImage)> then={}){return [=,&window](std::function<void()> done){
        const auto web=folder.filePath(file+".webview.png");
        surface->capture(web,[=,&window](bool saved){auto image=window.grab().toImage();
            if(saved){QPainter p(&image);p.drawImage(QRect(surface->mapTo(&window,QPoint()),surface->size()),QImage(web));}
            QFile::remove(web);image.save(folder.filePath(file+".png"));if(then)then(image);done();});};};
    const auto crop=[&](const QImage& image,QWidget* from,QWidget* to,const QString& file,int margin=8){
        const double ratio=image.devicePixelRatio();const QPoint a=from->mapTo(&window,QPoint());const QPoint b=to->mapTo(&window,QPoint(to->width(),to->height()));
        const QRect area=QRect(QPoint(0,a.y()-margin),QPoint(window.width()-1,b.y()+margin)).intersected(window.rect());
        image.copy(QRect(area.topLeft()*ratio,area.size()*ratio)).save(folder.filePath(file+".png"));};
    const auto modelState=[&](QString key){return [=,&report](std::function<void()> done){
        evaluate("JSON.stringify((()=>{const m=document.querySelector('model-viewer');return{element:!!m,loaded:!!m?.loaded,"
                 "display:m?getComputedStyle(m).display:'absent',graph:!document.querySelector('#pgn-ticket-graph')?.hidden,ready:document.body.classList.contains('audit-ready')}})())",
                 [=,&report](QString json){report.insert(key,QJsonDocument::fromJson(unquote(json).toUtf8()).object());done();});};};

    steps<<waitFor([&]{return surface->property("pgn_audit3d_ready").toBool()&&animation->loadingStep().isEmpty()&&table->rowCount()>0;},30000,"tab 02 opened with its graph");
    steps<<pause(2500);
    steps<<modelState("model at opening (graph shown)");
    steps<<[&](std::function<void()> done){report.insert("model file requested at opening",surface->property("pgn_audit3d_model_requests").toInt());done();};
    steps<<shot(name+"-1-onglet",[&](QImage image){
        auto* bar=view->findChild<QWidget*>("pgn-work-table-bar");auto* pager=view->findChild<QWidget*>("pgn-work-pager");
        if(bar)crop(image,bar,bar,name+"-2-filtres",10);
        if(pager)crop(image,table,pager,name+"-3-pagination",0);
        if(bar)report.insert("filter bar height",bar->height());
        if(pager)report.insert("pager height",pager->height());
        report.insert("table top",table->mapTo(&window,QPoint()).y());report.insert("table height",table->height());});
    // The fold, when this build has one.
    steps<<[&](std::function<void()> done){
        auto* fold=view->findChild<QAbstractButton*>("pgn-work-filters-fold");report.insert("fold present",fold!=nullptr);
        if(!fold){done();return;}
        auto* bar=view->findChild<QWidget*>("pgn-work-table-bar");const int open=bar->height(),top=table->mapTo(&window,QPoint()).y();
        fold->click();for(int i=0;i<6;++i)app.processEvents();
        report.insert("folded bar height",bar->height());report.insert("rows gained by folding",(top-table->mapTo(&window,QPoint()).y()));
        need(bar->height()<open&&!view->findChild<QWidget*>("pgn-work-ticket-search")->isVisible(),"folding hides the filters");
        need(QSettings().value("network-work/filters-folded").toBool(),"the folded state is remembered");
        shot(name+"-4-replie",[&](QImage image){crop(image,bar,bar,name+"-5-replie-zoom",10);})([&,fold,done]{fold->click();for(int i=0;i<6;++i)app.processEvents();
            need(view->findChild<QWidget*>("pgn-work-ticket-search")->isVisible()&&!QSettings().value("network-work/filters-folded").toBool(),"unfolding brings the filters back");done();});
    };
    // The drag: 70 moves down then 70 up, one every 8 ms, as a hand does.
    QWidget* const win=&window;
    auto drag=std::make_shared<QJsonObject>();
    const auto dragSplit=[&](QString key,bool pictures){return [=,&app,&report](std::function<void()> done){
        auto* handle=split->handle(split->count()-1);const QPoint grip=handle->rect().center();
        evaluate("(()=>{const s=window.__drag={gaps:[],long:0,on:true,last:performance.now()};"
                 "try{s.observer=new PerformanceObserver(l=>{s.long+=l.getEntries().length});s.observer.observe({entryTypes:['longtask']})}catch(e){}"
                 "const f=t=>{s.gaps.push(t-s.last);s.last=t;if(s.on)requestAnimationFrame(f)};requestAnimationFrame(f);return 1})()",[=,&app,&report](QString){
            // Where the hand is, from where it took the handle: the handle itself moves under it.
            const QPoint held=handle->mapToGlobal(grip);
            const auto send=[handle,held](QEvent::Type type,QPoint shift){const QPoint global=held+shift;QMouseEvent event(type,QPointF(handle->mapFromGlobal(global)),QPointF(global),Qt::LeftButton,
                type==QEvent::MouseButtonRelease?Qt::NoButton:Qt::LeftButton,Qt::NoModifier);QApplication::sendEvent(handle,&event);};
            send(QEvent::MouseButtonPress,{});
            auto costs=std::make_shared<QList<qint64>>();auto lateness=std::make_shared<QList<qint64>>();auto clock=std::make_shared<QElapsedTimer>();clock->start();
            auto stepAt=std::make_shared<int>(0);auto* timer=new QTimer(&app);timer->setInterval(8);timer->setTimerType(Qt::PreciseTimer);
            auto last=std::make_shared<qint64>(0);const int startSize=split->sizes().first();
            QObject::connect(timer,&QTimer::timeout,&app,[=,&app,&report]{
                const qint64 now=clock->nsecsElapsed();if(*last)lateness->append((now-*last)/1000);*last=now;
                const int n=(*stepAt)++;const int offset=n<67?n*3:(134-n)*3;
                QElapsedTimer cost;cost.start();send(QEvent::MouseMove,QPoint(0,offset));
                QCoreApplication::sendPostedEvents(nullptr,QEvent::LayoutRequest);win->repaint();costs->append(cost.nsecsElapsed()/1000);
                const bool middle=pictures&&n==50;
                if(n<134&&!middle)return;
                timer->stop();
                const auto finish=[=,&app,&report]{
                    send(QEvent::MouseButtonRelease,{});timer->deleteLater();
                    evaluate("(()=>{const s=window.__drag;s.on=false;s.observer?.disconnect();const g=s.gaps.slice(2).sort((a,b)=>a-b);"
                             "return JSON.stringify({frames:g.length,mean:g.reduce((a,b)=>a+b,0)/Math.max(1,g.length),p95:g[Math.floor(g.length*.95)]??0,max:g.at(-1)??0,long_tasks:s.long})})()",
                             [=,&report](QString json){
                        auto sorted=*costs;std::sort(sorted.begin(),sorted.end());auto late=*lateness;std::sort(late.begin(),late.end());
                        qint64 total=0;for(auto c:sorted)total+=c;
                        QJsonObject out{{"moves",sorted.size()},{"qt_ms_mean",total/1000.0/std::max<qsizetype>(1,sorted.size())},
                                        {"qt_ms_p95",sorted.isEmpty()?0:sorted[sorted.size()*95/100]/1000.0},{"qt_ms_max",sorted.isEmpty()?0:sorted.last()/1000.0},
                                        {"tick_gap_ms_p95",late.isEmpty()?0:late[late.size()*95/100]/1000.0},{"tick_gap_ms_max",late.isEmpty()?0:late.last()/1000.0},
                                        {"drag_ms",clock->elapsed()},{"page",QJsonDocument::fromJson(unquote(json).toUtf8()).object()},{"graph_height_before",startSize},{"graph_height_after",split->sizes().first()}};
                        report.insert(key,out);std::printf("%s %s\n",qPrintable(key),QJsonDocument(out).toJson(QJsonDocument::Compact).constData());done();});
                };
                if(!middle){finish();return;}
                // Mid-drag picture: the button is still held, the graph is half way.
                shot(name+"-6-pendant-le-glissement")([=]{(*stepAt)=n+1;timer->start();});
                Q_UNUSED(finish);
            });
            timer->start();
        });};};
    steps<<[&](std::function<void()> done){projections=0;done();};
    steps<<dragSplit("drag with a picture (pause, not measured)",true);
    steps<<pause(800);
    steps<<[&](std::function<void()> done){projections=0;done();};
    steps<<dragSplit("drag",false);
    steps<<[&](std::function<void()> done){report.insert("map projections during the drag",projections);done();};
    steps<<pause(800);
    steps<<modelState("model after the drags (graph shown)");
    steps<<[&](std::function<void()> done){report.insert("model file requested after the drags",surface->property("pgn_audit3d_model_requests").toInt());done();};
    // The small reset arrow under the graph: the bar's zoom and, since 22 Dec, the split too.
    steps<<[&](std::function<void()> done){auto sizes=split->sizes();sizes.first()+=180;sizes.last()-=180;split->setSizes(sizes);report.insert("graph height moved",split->sizes().first());done();};
    steps<<pause(300);
    steps<<shot(name+"-7-avant-reinitialisation");
    steps<<[&](std::function<void()> done){evaluate("document.querySelector('#rail-home')?.click(),1",[&,done](QString){done();});};
    steps<<pause(900);
    steps<<[&](std::function<void()> done){report.insert("graph height after reset",split->sizes().first());done();};
    steps<<shot(name+"-8-apres-reinitialisation");
    // A page typed in the gap between the page numbers, when this build has one.
    steps<<[&](std::function<void()> done){
        QLineEdit* jump=nullptr;for(auto* field:view->findChildren<QLineEdit*>("pgn-work-page-jump"))if(field->isVisible())jump=field;
        report.insert("page jump present",jump!=nullptr);if(!jump){done();return;}
        jump->setFocus();jump->setText("17");for(int i=0;i<4;++i)app.processEvents();
        auto* pager=static_cast<pgn::ui::TablePager*>(view->findChild<QWidget*>("pgn-work-pager"));
        need(pager->page()==0,"typing alone opens no page");
        shot(name+"-9-saisie-page",[&](QImage image){crop(image,table,view->findChild<QWidget*>("pgn-work-pager"),name+"-9-saisie-page-zoom",0);})([&,jump,pager,done]{
            QKeyEvent enter(QEvent::KeyPress,Qt::Key_Return,Qt::NoModifier);QApplication::sendEvent(jump,&enter);for(int i=0;i<10;++i)app.processEvents();
            need(pager->page()==16,"Enter opens the page typed");
            QTimer::singleShot(600,&app,[&,done]{shot(name+"-10-page-17",[&](QImage image){crop(image,table,view->findChild<QWidget*>("pgn-work-pager"),name+"-10-page-17-zoom",0);})(done);});});
    };
    // The animation, switched on then off again: off, nothing of it is painted.
    steps<<[&](std::function<void()> done){auto* on=animation->findChild<QAbstractButton*>("pgn-audit-mode-animation");if(on)on->click();done();};
    steps<<waitFor([&]{return animation->property("pgn_audit_animation_height").toLongLong()>0;},8000,"the animation reads its activity");
    steps<<pause(9000);
    steps<<modelState("model with the animation on");
    steps<<shot(name+"-11-animation-activee");
    steps<<[&](std::function<void()> done){auto* on=animation->findChild<QAbstractButton*>("pgn-audit-mode-animation");if(on)on->click();done();};
    steps<<pause(1500);
    steps<<modelState("model with the animation off again");
    steps<<dragSplit("drag after the animation was on",false);
    steps<<[&](std::function<void()> done){QFile file(folder.filePath(name+".json"));if(file.open(QIODevice::WriteOnly))file.write(QJsonDocument(report).toJson());done();};
    QTimer::singleShot(150000,&app,[&]{std::printf("timeout at step %lld\n",qint64(at));app.exit(4);});
    next();
    const int code=app.exec();
    QFile file(folder.filePath(name+".json"));if(file.open(QIODevice::WriteOnly))file.write(QJsonDocument(report).toJson());
    std::printf("%s\n",QJsonDocument(report).toJson(QJsonDocument::Indented).constData());
    return code?code:failures?1:0;
}
