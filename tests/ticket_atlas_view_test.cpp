#include "ui/ticket_atlas_view.h"
#include <QRegularExpression>
#include <QApplication>
#include <QMenu>
#include <QFile>
#include <QElapsedTimer>
#include <QThread>
#include <QDir>
#include <iostream>
using pgn::wallet::AtlasInteger;
using pgn::wallet::atlasInteger;
using pgn::wallet::AtlasStates;
using pgn::ui::TicketAtlasView;
static QJsonObject project(QJsonObject base,const QString& start,const QString& end,int requested){
    const AtlasInteger a=atlasInteger(start.isEmpty()?base.value("range_origin"):QJsonValue(start));
    const AtlasInteger b=atlasInteger(end.isEmpty()?base.value("range_limit"):QJsonValue(end)),span=b-a;
    const int n=span<requested?span.convert_to<int>():requested;QJsonArray details,bins;QJsonObject totals;
    for(const auto& row:base.value("details").toArray())if(atlasInteger(row.toObject().value("start"))<b&&atlasInteger(row.toObject().value("end"))>a)details.append(row);
    for(const auto* state:AtlasStates){qint64 count=0;AtlasInteger positions{};for(const auto& entry:details){const auto row=entry.toObject();if(row.value("stage")!=state)continue;++count;const AtlasInteger l=std::max(a,atlasInteger(row.value("start"))),r=std::min(b,atlasInteger(row.value("end")));positions+=r-l;}totals.insert(state,QJsonObject{{"tickets",count},{"positions",QString::fromStdString(positions.str())}});}
    for(int i=0;i<n;++i){const AtlasInteger left=a+span*i/n,right=a+span*(i+1)/n;QJsonObject stages;
        for(const auto* state:AtlasStates){qint64 count=0;AtlasInteger positions{};for(const auto& entry:details){const auto row=entry.toObject();if(row.value("stage")!=state)continue;const AtlasInteger l=std::max(left,atlasInteger(row.value("start"))),r=std::min(right,atlasInteger(row.value("end")));if(l<r){++count;positions+=r-l;}}stages.insert(state,QJsonObject{{"tickets",count},{"positions",QString::fromStdString(positions.str())}});}
        bins.append(QJsonObject{{"start",QString::fromStdString(left.str())},{"end",QString::fromStdString(right.str())},{"stages",stages}});
    }
    base.insert("start",QString::fromStdString(a.str()));base.insert("end",QString::fromStdString(b.str()));base.insert("bins",bins);base.insert("details",details);base.insert("details_truncated",false);base.insert("visible_assignments",details.size());base.insert("totals",totals);return base;
}
static void settle(int ms){QElapsedTimer timer;timer.start();while(timer.elapsed()<ms){QApplication::processEvents();QThread::msleep(1);}}
int main(int argc,char** argv){QApplication app(argc,argv);size_t checks{};auto need=[&](bool ok,const char* why){++checks;if(!ok)throw std::runtime_error(why);};try{
    need(argc==3,"actual private RPC snapshot and output folder required");
    for(int k=67;k<=95;++k){const AtlasInteger power=AtlasInteger(1)<<k;need(pgn::ui::atlasBitCoordinate(power)==qint64(k)*pgn::ui::AtlasBitUnit,"every power of two owns its exact bit boundary");need(pgn::ui::atlasBitInteger(qint64(k)*pgn::ui::AtlasBitUnit)==power,"inverse bit boundary exact through95bits");const AtlasInteger mid=power+power/2;need(pgn::ui::atlasBitCoordinate(mid)==qint64(k)*pgn::ui::AtlasBitUnit+pgn::ui::AtlasBitUnit/2,"within-bit integer intervals remain linear");}
    for(const auto& start:{QString("150019600000000000000"),QString::fromStdString(((AtlasInteger(1)<<95)-1000000000000000LL).str())}){
        const AtlasInteger a(start.toStdString()),span(8000000000000000LL);QString previous;
        for(int i=0;i<=4;++i){const auto label=pgn::ui::ticketAtlasCoordinateLabel(AtlasInteger(a+span*i/4),span);need(label!=previous,"zoomed 68/95bit axis ticks remain distinct");previous=label;}
    }
    QFile file(QString::fromLocal8Bit(argv[1]));need(file.open(QIODevice::ReadOnly),"snapshot readable");const auto data=file.readAll();need(data.size()<524288,"snapshot byte bound");const auto original=QJsonDocument::fromJson(data).object();const auto genesis=original.value("genesis").toString();
    const auto origin=atlasInteger(original.value("range_origin")),ticketWidth=atlasInteger(original.value("ticket_width"));
    const auto domainEnd=atlasInteger(original.value("range_limit"));
    using pgn::ui::ticketAtlasNumberLabel;
    need(ticketAtlasNumberLabel(origin,origin,ticketWidth)=="#1","first domain position is Ticket 1");
    need(ticketAtlasNumberLabel(origin+ticketWidth-1,origin,ticketWidth)=="#1","excluded right axis bound counts the last visible position");
    need(ticketAtlasNumberLabel(origin+ticketWidth,origin,ticketWidth)=="#2","next range owns its left boundary");
    need(ticketAtlasNumberLabel(domainEnd-1,origin,ticketWidth)=="#"+QString::fromStdString(AtlasInteger((domainEnd-1-origin)/ticketWidth+1).str()),"exact last ticket across the 95-bit domain");
    const auto actualError=pgn::wallet::validateTicketAtlas(original,genesis,{},{},256);
    if(!actualError.isEmpty())std::cerr<<actualError.toStdString()<<'\n';
    need(actualError.isEmpty(),"actual native atlas accepted");
    auto invalid=original;invalid.insert("genesis",QString(64,'c'));need(!pgn::wallet::validateTicketAtlas(invalid,genesis,{},{},256).isEmpty(),"wrong genesis refused");
    invalid=original;auto badBins=invalid.value("bins").toArray();auto first=badBins[0].toObject();first.insert("start","0");badBins[0]=first;invalid.insert("bins",badBins);need(!pgn::wallet::validateTicketAtlas(invalid,genesis,{},{},256).isEmpty(),"broken partition refused");
    invalid=original;invalid.insert("visible_assignments",original.value("tracked_assignments").toInteger()+1);need(!pgn::wallet::validateTicketAtlas(invalid,genesis,{},{},256).isEmpty(),"invented count refused");
    for(int delta:{-1,1}){invalid=original;auto cells=invalid.value("bins").toArray();auto cell=cells[1].toObject();cell.insert("start",QString::fromStdString(AtlasInteger(atlasInteger(cell.value("start"))+delta).str()));cells[1]=cell;invalid.insert("bins",cells);need(!pgn::wallet::validateTicketAtlas(invalid,genesis,{},{},256).isEmpty(),"overlap or gap refused");}
    invalid=original;auto incomplete=invalid.value("bins").toArray();incomplete.removeLast();invalid.insert("bins",incomplete);need(!pgn::wallet::validateTicketAtlas(invalid,genesis,{},{},256).isEmpty(),"missing final viewport cell refused");
    int reads=0,askedBins=0;QString fault,askedStart,askedEnd;QVector<TicketAtlasView::Reply> held;bool hold=false;
    TicketAtlasView view([&](const QString& a,const QString& b,int bins,auto done){++reads;askedStart=a;askedEnd=b;askedBins=bins;if(hold){held.append(std::move(done));return;}done(fault.isEmpty()?project(original,a,b,bins):QJsonObject{},fault);});
    view.resize(1200,320);view.show();
    // A busy computer may need more than the usual 0.2 s; afterwards no third request may follow.
    for(int waited=0;reads<2&&waited<50;++waited)settle(100);settle(300);need(reads==2,"full domain then one active-area request");need(view.property("pgn_ticket_atlas_error").toString().isEmpty(),"valid coherent active area");
    const auto observed=view.property("pgn_ticket_atlas_snapshot").toJsonObject();need(observed.value("bestblockhash")==original.value("bestblockhash"),"anchor retained");need(view.property("pgn_ticket_atlas_end").toString()!=original.value("range_limit").toString(),"initial view focuses tracked work");
    QDir out(QString::fromLocal8Bit(argv[2]));need(out.exists()||QDir{}.mkpath(out.path()),"output folder");need(view.grab().save(out.filePath("atlas-wide.png")),"wide render saved");
    view.resize(430,300);settle(30);need(view.grab().save(out.filePath("atlas-narrow.png")),"narrow render saved");view.resize(1200,320);settle(20);
    const auto detail=observed.value("details").toArray().first().toObject();const AtlasInteger a=atlasInteger(observed.value("start")),b=atlasInteger(observed.value("end")),middle=(atlasInteger(detail.value("start"))+atlasInteger(detail.value("end")))/2;
    const double fraction=((middle-a)*1000000/(b-a)).convert_to<double>()/1000000.;size_t stage=0;while(stage<5&&detail.value("stage")!=AtlasStates[stage])++stage;
    const QPointF pos=view.inspectionPoint(detail.value("request").toString());need(pos.x()>=0,"rendered exact request is reachable");QString selected;view.inspect=[&](const QString& id,const QString& number){selected=id;need(!number.isEmpty(),"clicked Atlas entry keeps ticket number");};
    QMouseEvent press(QEvent::MouseButtonPress,pos,view.mapToGlobal(pos.toPoint()),Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);QApplication::sendEvent(&view,&press);QMouseEvent release(QEvent::MouseButtonRelease,pos,view.mapToGlobal(pos.toPoint()),Qt::LeftButton,Qt::NoButton,Qt::NoModifier);QApplication::sendEvent(&view,&release);
    need(selected==detail.value("request").toString(),"a click selects the exact request, without any menu");
    const auto retained=view.property("pgn_ticket_atlas_snapshot");fault="Injected offline atlas transport";view.findChild<QPushButton*>("pgn-atlas-overview")->click();settle(180);need(!view.property("pgn_ticket_atlas_error").toString().isEmpty(),"transport loss shown");need(view.property("pgn_ticket_atlas_snapshot")==retained,"transport loss retains prior verified data");
    fault.clear();view.findChild<QPushButton*>("pgn-atlas-overview")->click();settle(180);need(view.property("pgn_ticket_atlas_end").toString()==original.value("range_limit").toString(),"whole95bitdomain available");need(view.property("pgn_ticket_atlas_error").toString().isEmpty(),"transport recovery");
    const auto bitTicks=view.property("pgn_ticket_atlas_bit_ticks").toJsonArray();need(view.property("pgn_ticket_atlas_bit_scale").toBool(),"domain uses bit bands");const int lowBit=boost::multiprecision::msb(atlasInteger(original.value("range_origin")))+1,highBit=boost::multiprecision::msb(AtlasInteger(atlasInteger(original.value("range_limit"))-1))+1;need(bitTicks.size()==highBit-lowBit+1,"one visible graduation for every bit without omissions");for(int i=0;i<bitTicks.size();++i){const auto tick=bitTicks[i].toObject();need(tick.value("bits").toInt()==lowBit+i,"bit labels are consecutive");need(tick.value("scientific").toString().contains(QRegularExpression("^≈ \\d(\\.\\d+)?e\\d+$")),"every bit has a scientific coordinate");}
    need(view.grab().save(out.filePath("atlas-bit-domain-wide.png")),"complete bit axis wide render");view.resize(430,300);settle(30);need(view.grab().save(out.filePath("atlas-bit-domain-narrow.png")),"complete bit axis narrow render");view.resize(1200,320);settle(20);
    selected.clear();const QPointF clustered=view.inspectionPoint(detail.value("request").toString());
    QMouseEvent clusterPress(QEvent::MouseButtonPress,clustered,view.mapToGlobal(clustered.toPoint()),Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);QApplication::sendEvent(&view,&clusterPress);
    QMouseEvent clusterRelease(QEvent::MouseButtonRelease,clustered,view.mapToGlobal(clustered.toPoint()),Qt::LeftButton,Qt::NoButton,Qt::NoModifier);QApplication::sendEvent(&view,&clusterRelease);settle(180);
    need(selected.isEmpty(),"overlapping markers never select arbitrary request");need(view.property("pgn_ticket_atlas_end").toString()==original.value("range_limit").toString(),"ambiguous marker never changes zoom");
    const auto beforeMissStart=view.property("pgn_ticket_atlas_start"),beforeMissEnd=view.property("pgn_ticket_atlas_end");
    const QPointF miss(1190,100);QMouseEvent missPress(QEvent::MouseButtonPress,miss,view.mapToGlobal(miss.toPoint()),Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);QApplication::sendEvent(&view,&missPress);QMouseEvent missRelease(QEvent::MouseButtonRelease,miss,view.mapToGlobal(miss.toPoint()),Qt::LeftButton,Qt::NoButton,Qt::NoModifier);QApplication::sendEvent(&view,&missRelease);settle(180);
    need(view.property("pgn_ticket_atlas_start")==beforeMissStart&&view.property("pgn_ticket_atlas_end")==beforeMissEnd,"missed click preserves both viewport bounds");
    view.setSelected({});view.embeddedCommand({{"action","ticket"},{"ticket_number",detail.value("ticket_number")}});settle(20);
    need(selected==detail.value("request").toString(),"a click on a grouped mark opens the ticket its bubble names");
    need(view.property("pgn_ticket_atlas_start")==beforeMissStart&&view.property("pgn_ticket_atlas_end")==beforeMissEnd,"opening a grouped ticket never changes zoom");
    selected.clear();for(const char* refused:{"0","-1","x","9999999999999999999"}){view.embeddedCommand({{"action","ticket"},{"ticket_number",refused}});settle(5);}
    need(selected.isEmpty(),"a ticket number outside the domain opens nothing");
    need(view.findChildren<QMenu*>().isEmpty(),"no menu is left on the bar");
    view.findChild<QPushButton*>("pgn-atlas-overview")->click();settle(180);
    hold=true;view.focusActive();settle(180);need(held.size()==1,"one in-flight request");view.findChild<QPushButton*>("pgn-atlas-overview")->click();settle(180);held.takeFirst()(observed,{});settle(180);need(held.size()==1,"stale viewport replaced by latest request");need(view.property("pgn_ticket_atlas_snapshot").toJsonObject().value("end")==original.value("range_limit"),"stale response not adopted");
    held.takeFirst()(original,{});hold=false;settle(20);
    view.focusActive();settle(180);
    const auto bounds=[&]{return view.property("pgn_ticket_atlas_end").toString();};
    const auto initialEnd=atlasInteger(bounds());
    const auto newStart=initialEnd+3*ticketWidth;
    const auto newEnd=newStart+ticketWidth;
    const auto coordinate=[](const AtlasInteger& n){return QString::fromStdString(n.str());};
    view.observeAuditExtent(QJsonArray{QJsonObject{{"start",coordinate(newStart)},{"end",coordinate(newEnd)}}});
    need(atlasInteger(bounds())>=newEnd,"active view follows a new report outside the previous extent");
    view.embeddedCommand({{"action","zoom"},{"steps",1}});
    const auto manualEnd=bounds();
    view.observeAuditExtent(QJsonArray{QJsonObject{{"start",coordinate(newEnd+3*ticketWidth)},{"end",coordinate(newEnd+4*ticketWidth)}}});
    need(bounds()==manualEnd,"manual zoom survives live activity");
    view.focusActive();
    need(atlasInteger(bounds())>=newEnd+4*ticketWidth,"active area resumes following live activity");
    {
        // Alex 20 Dec 2026: a ticket the table shows past the end moves the end at once, without a new block.
        const auto genesis=view.property("pgn_ticket_atlas_snapshot").toJsonObject().value("genesis").toString();
        const auto tableEnd=atlasInteger(bounds())+5*ticketWidth;
        const auto row=[&](const AtlasInteger& end){return QJsonArray{QJsonObject{{"request",QString(64,'a')},{"stage","assigned"},{"start",coordinate(end-ticketWidth)},{"end",coordinate(end)}}};};
        view.setTableStages(row(tableEnd),genesis);
        need(atlasInteger(bounds())>=tableEnd,"the bar ends at the table's newest ticket at once");
        view.embeddedCommand({{"action","zoom"},{"steps",1}});const auto zoomed=bounds();
        view.setTableStages(row(tableEnd+9*ticketWidth),genesis);need(bounds()==zoomed,"a manual zoom stays when the table gets a new ticket");
        view.setTableStages({},{});view.focusActive();
    }
    {
        // Robert 20 Dec 2026: the bar opens a few tickets before the first missing one, not on the settled history.
        const auto start=[&]{return atlasInteger(view.property("pgn_ticket_atlas_start").toString());};
        const AtlasInteger end=atlasInteger(bounds()),before=start(),from=end-(end-before)/101-60*ticketWidth;  // 60 tickets before the newest one: a view leaves 1 % of its width after it
        need(before<from,"the whole history is framed before");
        view.setSettledFrom(from);need(start()<=from&&from-start()<ticketWidth&&atlasInteger(bounds())+(end-before)/50>=end,"the bar starts just before the first missing ticket and still reaches the newest one");
        view.embeddedCommand({{"action","zoom"},{"steps",-1}});const auto zoomed=view.property("pgn_ticket_atlas_start");
        view.setSettledFrom(from+ticketWidth);need(view.property("pgn_ticket_atlas_start")==zoomed,"a zoom by hand stays when the first missing ticket moves");
        view.embeddedCommand({{"action","history"}});need(start()<from-ticketWidth&&view.property("pgn_ticket_atlas_whole_history").toBool(),"All tickets shows the settled history again (Alex 20 Dec)");
        view.embeddedCommand({{"action","active"}});need(start()<=from+ticketWidth&&from+ticketWidth-start()<ticketWidth&&!view.property("pgn_ticket_atlas_whole_history").toBool(),"Active area goes back to Robert's view");
        view.setSettledFrom(std::nullopt);view.focusActive();
    }
    {
        // Alex 24 Dec 2026: after the search went back to its start, the bar showed 1,000 tickets while the newest one was
        // near the 500th: it ends at the newest ticket found there, and follows it.
        const auto genesis=view.property("pgn_ticket_atlas_snapshot").toJsonObject().value("genesis").toString();
        const auto last=[&]{return AtlasInteger((atlasInteger(bounds())-origin)/ticketWidth);};
        const auto rows=[&](int newest){QJsonArray a;for(const qint64 n:{qint64(20),qint64(newest),qint64(90000)})a.append(QJsonObject{{"request",QString(64,n==20?'d':n==90000?'e':'f')},{"stage","assigned"},{"start",coordinate(origin+ticketWidth*(n-1))},{"end",coordinate(origin+ticketWidth*n)}});return a;};
        view.setTableStages(rows(505),genesis);view.setSettledFrom(origin+17*ticketWidth);view.focusActive();
        std::cout<<"restarted search ends at ticket "<<last().str()<<'\n';
        need(last()>=505&&last()<=560,"the bar ends at the newest ticket of the search under way");
        view.setTableStages(rows(720),genesis);need(last()>=720&&last()<=800,"the bar follows a newer ticket at once");
        view.setTableStages(rows(505),genesis);need(last()>=505&&last()<=560,"a bar far wider than its tickets closes in again");
        view.setTableStages(rows(300),genesis,false);need(last()>=505&&last()<=560,"a filter or another page does not hide the tickets of the others");
        view.setTableStages({},{});view.setSettledFrom(std::nullopt);view.focusActive();
    }
    {
        // Alex 26 Dec 2026: the bar stopped at ticket 1024 while tickets were taken up to the 2134th. It covers what can be
        // drawn: the holes of the chain at block 1240, from the 20th to the 500th one, and no ticket of the old search above.
        auto done=original;QJsonArray rows;const auto sample=original.value("details").toArray().first().toObject();
        const auto add=[&](qint64 number){auto row=sample;const auto id=QString("%1").arg(number,64,16,QChar('0'));row.insert("request",id);row.insert("audit_request","f"+id.mid(1));
            row.insert("ticket_number",QString::number(number));row.insert("start",coordinate(origin+ticketWidth*(number-1)));row.insert("end",coordinate(origin+ticketWidth*number));row.insert("stage","audits_passed");rows.append(row);};
        QSet<qint64> holes;for(qint64 n=1;n<=2055;++n)if(n==20||(n>550&&(n*7919)%1000<(n-550)/3))holes.insert(n);else add(n);
        qint64 hole500=0,after=2055;QList<qint64> ordered(holes.cbegin(),holes.cend());std::sort(ordered.begin(),ordered.end());
        hole500=ordered.size()>=500?ordered[499]:after+500-ordered.size();
        for(qint64 n=7700;n<=9000;++n)add(n);
        done.insert("details",rows);done.insert("tracked_assignments",rows.size());done.insert("overlapping_assignments",0);
        const auto answer=[&](const QString& a,const QString& b,int bins){auto value=project(done,a,b,bins);const auto all=value.value("details").toArray();QJsonArray shown;for(qsizetype i=0;i<std::min<qsizetype>(100,all.size());++i)shown.append(all[i]);
            value.insert("details",shown);value.insert("details_truncated",all.size()>shown.size());return value;};
        QString refused;TicketAtlasView bar([&](const QString& a,const QString& b,int bins,auto give){const auto value=answer(a,b,bins);
            const auto error=pgn::wallet::validateTicketAtlas(value,value.value("genesis").toString(),a,b,bins);if(!error.isEmpty())refused=error;give(value,error);});
        bar.resize(1200,320);bar.show();settle(400);
        const auto genesis=done.value("genesis").toString();const auto live=[&](int newest){QJsonArray a;for(const qint64 n:{qint64(20),qint64(newest)})a.append(QJsonObject{{"request",QString(64,n==20?'d':'f')},{"stage",n==20?"audits_passed":"assigned"},{"start",coordinate(origin+ticketWidth*(n-1))},{"end",coordinate(origin+ticketWidth*n)}});return a;};
        const auto last=[&]{return (AtlasInteger((atlasInteger(QJsonValue(bar.property("pgn_ticket_atlas_end").toString()))-origin)/ticketWidth)).convert_to<qint64>();};
        bar.setTableStages(live(int(hole500)-20),genesis);bar.setSettledFrom(origin+15*ticketWidth);settle(600);
        std::cout<<"holes "<<ordered.size()<<", 500th "<<hole500<<", bar ends at "<<last()<<' '<<refused.toStdString()<<'\n';
        need(refused.isEmpty(),"the counted atlas is valid");
        need(hole500>1500&&last()>=hole500-20&&last()<=hole500+40,"the bar covers from the first hole to the newest ticket that could be drawn");
        need(bar.grab().save(out.filePath("atlas-draw.png")),"draw render saved");
    }
    settle(400);
    {
        // One bin per ticket, on ticket boundaries, while the viewport keeps its own bounds.
        const AtlasInteger a=atlasInteger(askedStart),b=atlasInteger(askedEnd),cell=(b-a)/askedBins;
        const AtlasInteger from=atlasInteger(view.property("pgn_ticket_atlas_start").toString()),to=atlasInteger(bounds());
        need((a-origin)%ticketWidth==0&&(b-a)%askedBins==0&&cell%ticketWidth==0,"every bin holds whole tickets");
        need(cell==ticketWidth||(b-a)/ticketWidth>512,"a missing ticket is never hidden inside a wider bin");
        need(a<=from&&from-a<cell&&b>=to&&b-to<cell,"the request covers the viewport and no more");
        need(view.property("pgn_ticket_atlas_error").toString().isEmpty(),"whole-ticket bins accepted");
    }
    {
        // A second click on the selected ticket releases it.
        QString chosen;int dismissed=0;
        view.inspect=[&](const QString& id,const QString&){chosen=id;view.setSelected(id);};
        view.dismiss=[&]{++dismissed;view.setSelected({});};
        const QJsonObject click{{"action","inspect"},{"request",detail.value("request")},{"ticket_number",detail.value("ticket_number")}};
        const auto id=detail.value("request").toString();
        view.embeddedCommand(click);need(chosen==id&&!dismissed&&view.property("pgn_ticket_atlas_selected")==id,"first click selects");
        view.embeddedCommand(click);need(dismissed==1&&view.property("pgn_ticket_atlas_selected").toString().isEmpty(),"second click releases");
        chosen.clear();view.embeddedCommand(click);need(chosen==id&&dismissed==1,"third click selects again");
    }
    {
        // Alex 20 Dec 2026: the bubble shows a ticket nobody took as a hole. The bar reads the tickets around the arrow one by one.
        QWidget surface;surface.resize(1200,300);view.embed();settle(20);
        const auto pages=[&]{return view.auditProjection({},&surface).value("__atlas").toObject().value("ticket_pages").toArray();};
        const auto near=[&](qint64 number){view.embeddedCommand({{"action","near"},{"ticket_number",QString::number(number)}});settle(2);};
        need(pages().isEmpty(),"nothing is read before the arrow asks");
        const qint64 number=detail.value("ticket_number").toString().toLongLong(),first=(number-1)/512*512+1;
        reads=0;near(number);const auto one=pages();
        need(reads==1&&askedBins==512&&one.size()==1&&one[0].toObject().value("first")==QString::number(first),"one page of 512 tickets around the arrow");
        need(one[0].toObject().value("tip")==original.value("bestblockhash"),"a page names its block");
        const auto stages=one[0].toObject().value("stages").toString();QSet<qint64> taken;
        for(const auto& entry:original.value("details").toArray())taken.insert(entry.toObject().value("ticket_number").toString().toLongLong());
        bool exact=stages.size()==512;for(int i=0;exact&&i<512;++i)exact=(stages[i]!=QChar('.'))==taken.contains(first+i);
        need(exact,"every ticket taken has its stage and every other one is a hole");
        for(const char* refused:{"0","-3","x","99999999999999999999"}){view.embeddedCommand({{"action","near"},{"ticket_number",refused}});}
        need(reads==1&&pages().size()==1,"a wrong number reads nothing");
        for(int i=1;i<=30;++i)near(first+512*i);
        need(pages().size()==24,"the pages kept are bounded, whatever the length of the chain");
        need(view.property("pgn_ticket_atlas_end").toString()==bounds(),"reading a page never moves the bar");
    }
    view.hide();
    std::cout<<"PASS "<<checks<<" ticketatlas widget checks;actualRPCgeometry,narrow/widerender,exactselection,95bitoverview,transportpreservation,staleviewportrefusal;offscreenonly\n";return 0;
    }catch(const std::exception& e){std::cerr<<"FAIL after "<<checks<<": "<<e.what()<<'\n';return 1;}}
