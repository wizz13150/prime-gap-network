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
#include <QFrame>
#include <QPainterPath>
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
    // Alex 22 Dec 2026, 01:16: mockups of the band on top of tab 02. The real band and the real bar under it, drawn by
    // Horizon; only three things change from one letter to the next: a very light tint between the two, the font of the
    // two titles on the right and the font of their figures. "A" is the band as it is, untouched.
    if(name.startsWith("bandeau")){
        steps<<[&](std::function<void()> done){
            auto* banner=dynamic_cast<pgn::ui::CoverageBanner*>(view->findChild<QLabel*>("pgn-scientific-coverage"));auto* line=animation->findChild<QFrame*>("pgn-audit-graph-line");
            if(!banner||!line){need(false,"band and bar found");done();return;}
            pgn::ui::ScientificCoveragePresentation c;c.available=true;c.text="Confirmed tickets: 2873 · First unconfirmed ticket: 2851";
            c.firstBits=68;c.lastBits=95;c.bits=68;c.domainDone=.31;c.skipped=.08;c.domainPercent="31.4 %";c.searchedFrom="1.4757e20";c.searchedTo="1.5287e20";c.searched="5.30e18";
            c.rangeFrom="1.52e20";c.rangeTo="1.53e20";c.rangePercent="2.9 %";c.rangeDone=.0287;c.rangeTickets=2850;c.rangeTotal=100000;c.confirmedTickets=2873;c.firstMissing="2851";
            banner->present(c);const QString lineStyle=line->styleSheet();
            const QRect band(banner->mapTo(&window,QPoint()),banner->size()),bar(line->mapTo(&window,QPoint()),line->size());
            const QRect crop(0,band.top()-10,window.width(),bar.bottom()+12-(band.top()-10));
            struct Look{QString letter,separation,titles,figures,barStyle;std::function<void(QPainter&)> tint;std::function<QFont()> title;bool caps;std::function<QFont(int)> figure;int size;QColor top={},bottom={};};
            // Only the band's own background takes the new shade: a pixel of its gradient is recoloured, its words and figures are not.
            const auto shade=[band](QImage& image,const QColor& top,const QColor& bottom){const double ratio=image.devicePixelRatio();const QColor from("#06262b"),to("#041a20");
                const auto mix=[](const QColor& a,const QColor& b,double k){return QColor(qRound(a.red()+(b.red()-a.red())*k),qRound(a.green()+(b.green()-a.green())*k),qRound(a.blue()+(b.blue()-a.blue())*k));};
                QPainterPath inside;inside.addRoundedRect(QRectF(band).adjusted(1.5,1.5,-1.5,-1.5),8,8);
                for(int y=qRound(band.top()*ratio);y<qRound((band.bottom()+1)*ratio);++y){const double k=(y/ratio-band.top())/std::max(1,band.height()-1);const QColor was=mix(from,to,k),now=mix(top,bottom,k);
                    for(int x=qRound(band.left()*ratio);x<qRound((band.right()+1)*ratio);++x){if(!inside.contains(QPointF(x/ratio,y/ratio)))continue;const QColor pixel=image.pixelColor(x,y);
                        if(std::abs(pixel.red()-was.red())+std::abs(pixel.green()-was.green())+std::abs(pixel.blue()-was.blue())<=6)image.setPixelColor(x,y,now);}}};
            const auto ui=[](const QString& family,double pixels,int weight,double spacing=0){QFont f(family);f.setPixelSize(qRound(pixels));f.setWeight(QFont::Weight(weight));if(spacing)f.setLetterSpacing(QFont::AbsoluteSpacing,spacing);return f;};
            const auto tabular=[](QFont f){f.setFeature(QFont::Tag("tnum"),1);f.setFeature(QFont::Tag("lnum"),1);return f;};
            const QString barBase="QFrame#pgn-audit-graph-line{background:#0c2a2c;border:1px solid #2c6b66;border-radius:8px;";
            QList<Look> looks{
                {"A","Tel qu'il est","Segoe UI 11 demi-gras, espacé, capitales","Consolas gras 25",{},{},{},true,{},25},
                {"B","un filet clair entre le bandeau et la barre","Segoe UI 11 demi-gras, plus espacé, capitales","Segoe UI demi-gras 26, chiffres tabulaires",{},
                 [&](QPainter& p){const int y=(band.bottom()+bar.top())/2;QLinearGradient g(band.left(),0,band.right(),0);g.setColorAt(0,QColor(105,217,208,0));g.setColorAt(.12,QColor(105,217,208,95));g.setColorAt(.88,QColor(105,217,208,95));g.setColorAt(1,QColor(105,217,208,0));p.fillRect(QRect(band.left()+24,y,band.width()-48,1),g);},
                 [&]{return ui("Segoe UI",11,QFont::DemiBold,1.4);},true,[&](int s){return tabular(ui("Segoe UI",s+1,QFont::DemiBold));},25},
                {"C","la barre un ton plus claire que le bandeau","Segoe UI 12 demi-gras, en minuscules","Segoe UI Variable Display demi-gras 27, chiffres tabulaires",
                 barBase+"background:#123a3e;border-color:#3f8a83;}",{},
                 [&]{return ui("Segoe UI",12,QFont::DemiBold);},false,[&](int s){return tabular(ui("Segoe UI Variable Display",s+2,QFont::DemiBold));},25},
                {"D","le bandeau un ton plus profond que la barre","Segoe UI 10 gras, très espacé, capitales","Segoe UI léger 28, chiffres tabulaires",{},{},
                 [&]{return ui("Segoe UI",10,QFont::Bold,1.8);},true,[&](int s){return tabular(ui("Segoe UI",s+3,QFont::Light));},25,QColor("#031a20"),QColor("#021117")},
                {"E","un liseré clair en haut de la barre","Segoe UI Variable Small 11 demi-gras, capitales","Consolas normal 25 (au lieu de gras)",
                 barBase+"border-top:1px solid #6fd6c8;}",{},
                 [&]{return ui("Segoe UI Variable Small",11,QFont::DemiBold,1.0);},true,[&](int s){return ui("Consolas",s,QFont::Normal);},25},
                {"F","le bandeau légèrement plus bleu","Segoe UI 11 demi-gras, en minuscules","Segoe UI gras 25, chiffres tabulaires, serrés",{},
                 {},
                 [&]{return ui("Segoe UI",11,QFont::DemiBold);},false,[&](int s){auto f=tabular(ui("Segoe UI",s,QFont::Bold));f.setLetterSpacing(QFont::AbsoluteSpacing,-.4);return f;},25,QColor("#072535"),QColor("#051a2a")},
                {"G","une ombre douce sous le bandeau, un reflet en haut de la barre","Bahnschrift 12 demi-gras, capitales (police de Windows, nouvelle dans Horizon)","Bahnschrift demi-gras 27",{},
                 [&](QPainter& p){QLinearGradient g(0,band.bottom()+1,0,bar.top());g.setColorAt(0,QColor(0,0,0,150));g.setColorAt(1,QColor(0,0,0,0));p.fillRect(QRect(band.left()+6,band.bottom()+1,band.width()-12,bar.top()-band.bottom()-1),g);
                                  p.save();QPainterPath rim;rim.addRoundedRect(QRectF(bar).adjusted(.5,.5,-.5,-.5),8,8);p.setClipPath(rim);p.fillRect(QRect(bar.left(),bar.top()+1,bar.width(),1),QColor(255,255,255,40));p.restore();},
                 [&]{return ui("Bahnschrift",12,QFont::DemiBold,1.0);},true,[&](int s){return ui("Bahnschrift",s+2,QFont::DemiBold);},25},
            };
            // Where the band puts its two counters (coverage_banner.h, places() and cell()).
            const int counters=std::clamp(band.width()/4,300,340),room=band.width()-2*18-48-(48+counters),left=int(room*.58),right=room-left,range=18+left+48,tickets=range+right+48;
            QString html="<!doctype html><html lang=fr><meta charset=utf-8><title>Bandeau de l'onglet 02</title><style>body{background:#010b10;color:#c9eee7;font:14px 'Segoe UI';margin:24px}"
                         "h1{font:600 18px 'Segoe UI';color:#69d9d0}section{margin:0 0 28px}h2{font:600 15px 'Segoe UI';margin:0 0 6px}h2 b{display:inline-block;width:28px;height:28px;line-height:28px;text-align:center;border-radius:8px;background:#0d3a40;color:#e8fffb;margin-right:10px}"
                         "p{margin:2px 0 8px;color:#9fc4c4}img{display:block;max-width:100%;border:1px solid #17434d;border-radius:6px}.pair{display:grid;grid-template-columns:2fr 1fr;gap:12px;align-items:start}</style>"
                         "<h1>Bandeau de l'onglet 02 : six propositions et l'actuel</h1><p>Rendu hors écran du vrai onglet 02 (Horizon, branche onglet-02-replis). D'une lettre à l'autre ne changent que la séparation entre le bandeau et la barre, la police des deux titres de droite et celle de leurs chiffres.</p>";
            int fidelity=-1;
            for(const auto& look:looks){
                line->setStyleSheet(look.barStyle.isEmpty()?lineStyle:look.barStyle);for(int i=0;i<4;++i)app.processEvents();banner->present(c);app.processEvents();
                QImage image=window.grab().toImage();const double ratio=image.devicePixelRatio();
                QPainter p(&image);p.setRenderHint(QPainter::Antialiasing);p.setRenderHint(QPainter::TextAntialiasing);
                const bool redraw=look.letter!="A"||fidelity<0;QImage genuine=image.copy();
                if(look.title){
                    // The counters' corner, cleared to the band's own gradient, then written again in the proposed fonts.
                    const QRect clear(band.left()+tickets-12,band.top()+6,band.width()-tickets-6,band.height()-12);
                    QLinearGradient depth(0,band.top(),0,band.bottom());depth.setColorAt(0,QColor("#06262b"));depth.setColorAt(1,QColor("#041a20"));p.fillRect(clear,depth);
                    const auto cell=[&](int x,const QString& title,const QString& value,const char* ink){
                        int size=look.size;while(size>11&&QFontMetrics(look.figure(size)).horizontalAdvance(value)>counters/2-14)--size;
                        p.setFont(look.title());p.setPen(QColor(ink));p.drawText(band.left()+x,band.top()+20,look.caps?title.toUpper():title);
                        p.setFont(look.figure(size));p.setPen(QColor("#eefaf6"));p.drawText(band.left()+x,band.top()+52,value);};
                    cell(tickets,"Confirmed tickets",QString::number(c.confirmedTickets),"#69d9d0");
                    cell(tickets+counters/2,"First missing ticket",c.firstMissing,"#f3c66b");
                }
                if(look.tint)look.tint(p);
                p.end();Q_UNUSED(redraw);Q_UNUSED(genuine);if(look.top.isValid())shade(image,look.top,look.bottom);
                const QRect area(crop.topLeft()*ratio,crop.size()*ratio);image.copy(area).save(folder.filePath("bandeau-"+look.letter+".png"));
                const QRect corner(QPoint(band.left()+tickets-40,crop.top())*ratio,QSize(band.width()-tickets+50,crop.height())*ratio);
                image.copy(corner).scaled(corner.size()*2,Qt::IgnoreAspectRatio,Qt::SmoothTransformation).save(folder.filePath("bandeau-"+look.letter+"-zoom.png"));
                html+=QString("<section><h2><b>%1</b>%2</h2><p>Séparation : %3 · Titres : %4 · Chiffres : %5</p><div class=pair><img src=\"bandeau-%1.png\" alt=\"%1\"><img src=\"bandeau-%1-zoom.png\" alt=\"%1, zoom\"></div></section>")
                            .arg(look.letter,look.letter=="A"?QStringLiteral("L'actuel"):look.titles.section(',',0,0)+" · "+look.separation,look.letter=="A"?QStringLiteral("aucune"):look.separation,look.titles,look.figures);
            }
            line->setStyleSheet(lineStyle);
            // The redraw is faithful: "A" drawn again in today's fonts must match the band as Horizon draws it.
            banner->present(c);app.processEvents();
            {QImage image=window.grab().toImage(),again=image.copy();QPainter p(&again);p.setRenderHint(QPainter::Antialiasing);p.setRenderHint(QPainter::TextAntialiasing);
             const QRect clear(band.left()+tickets-12,band.top()+6,band.width()-tickets-6,band.height()-12);
             QLinearGradient depth(0,band.top(),0,band.bottom());depth.setColorAt(0,QColor("#06262b"));depth.setColorAt(1,QColor("#041a20"));p.fillRect(clear,depth);
             const auto title=[&]{return ui("Segoe UI",11,QFont::DemiBold,.7);};const auto figure=[&](int s){QFont f("Consolas");f.setStyleHint(QFont::Monospace);f.setPixelSize(s);f.setWeight(QFont::Bold);return f;};
             const auto cell=[&](int x,const QString& t,const QString& v,const char* ink){int size=25;while(size>11&&QFontMetrics(figure(size)).horizontalAdvance(v)>counters/2-14)--size;
                 p.setFont(title());p.setPen(QColor(ink));p.drawText(band.left()+x,band.top()+20,t);p.setFont(figure(size));p.setPen(QColor("#eefaf6"));p.drawText(band.left()+x,band.top()+52,v);};
             cell(tickets,"CONFIRMED TICKETS",QString::number(c.confirmedTickets),"#69d9d0");cell(tickets+counters/2,"FIRST MISSING TICKET",c.firstMissing,"#f3c66b");p.end();
             fidelity=0;const double ratio=image.devicePixelRatio();const QRect zone(QPoint(band.left()+tickets-12,band.top()+6)*ratio,QSize(band.width()-tickets-6,band.height()-12)*ratio);
             for(int y=zone.top();y<=zone.bottom();++y)for(int x=zone.left();x<=zone.right();++x){const QColor a=image.pixelColor(x,y),b=again.pixelColor(x,y);
                 if(std::abs(a.red()-b.red())+std::abs(a.green()-b.green())+std::abs(a.blue()-b.blue())>24)++fidelity;}
             report.insert("pixels that differ when A is drawn again",fidelity);report.insert("pixels in the counters' corner",zone.width()*zone.height());}
            QFile page(folder.filePath("index.html"));if(page.open(QIODevice::WriteOnly))page.write((html+"</html>").toUtf8());
            done();};
        next();const int code=app.exec();
        QFile file(folder.filePath(name+".json"));if(file.open(QIODevice::WriteOnly))file.write(QJsonDocument(report).toJson());
        std::printf("%s\n",QJsonDocument(report).toJson(QJsonDocument::Indented).constData());
        return code?code:failures?1:0;
    }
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
        shot(name+"-4-replie",[&,bar](QImage image){crop(image,bar,bar,name+"-5-replie-zoom",10);})([&,fold,done]{fold->click();for(int i=0;i<6;++i)app.processEvents();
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
