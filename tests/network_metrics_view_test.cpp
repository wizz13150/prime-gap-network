#include <QThread>
#include "ui/network_metrics_view.h"
#include "ui/network_metrics_caption.h"
#include "ui/panel_style.h"
#include "ui/render/horizon_workspace_style.h"
#include <QLabel>
#include <QTimeZone>
#include <QLocale>
#include "ui/network_series_chart.h"
#include "wallet/difficulty_history.h"
#include <QFontInfo>
#include <memory>
#include <QApplication>
#include <QDir>
#include <QImage>
#include <QJsonArray>
#include <QPushButton>
#include <QMouseEvent>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>
#include <QEventLoop>
#include <deque>
#include <iostream>
#include <stdexcept>
using namespace pgn::ui;
static void require(bool okay,const char* message){if(!okay)throw std::runtime_error(message);}
// The hub adds the power of the cards to what the Core gives. Here one reading per point, at the rate the test chose.
static QJsonObject withPower(QJsonObject snapshot){
    QJsonArray power;
    for(const auto& value:snapshot.value("points").toArray()){
        const auto point=value.toObject();const auto seconds=point.value("window_seconds").toDouble();
        if(point.value("height").toInteger()==0)continue;
        power.append(QJsonObject{{"time",point.value("time")},{"seconds",seconds},{"rate",seconds>0?QJsonValue(point.value("reported_positions").toString().toDouble()/seconds):QJsonValue(QJsonValue::Null)}});
    }
    snapshot.insert("power",power);
    snapshot.insert("power_now",power.isEmpty()?QJsonValue(QJsonValue::Null):power.last().toObject().value("rate"));
    return snapshot;
}
// The same chain read again draws nothing again: the power is asked for new tickets, a new block or a new minute.
static void powerOnlyWhenNew(){
    std::function<void(QJsonObject,QString)> answer;
    NetworkMetricsHub hub([&](int,auto callback){answer=std::move(callback);});
    int asked=0;quint64 revision=1;
    hub.readPower=[&](const std::vector<qint64>& times){++asked;return std::vector<std::optional<double>>(times.size(),2e12+asked);};
    hub.powerRevision=[&]{return revision;};
    std::unique_ptr<QWidget> view(createNetworkMetricsView(&hub));view->resize(1100,400);view->show();QApplication::processEvents();
    const auto now=QDateTime::currentSecsSinceEpoch();
    QJsonArray points;for(int i=0;i<3;++i)points.append(QJsonObject{{"time",now-86400+i*34200},{"height",i+1},{"gold_count",i+1},{"hash",QString(64,QChar(u'a'+i))},
        {"merit_target_q16",28*65536},{"window_seconds",600},{"reported_positions","0"},{"audited_positions","0"}});
    const auto read=[&]{hub.refresh();require(bool(answer),"The hub asked nothing");std::exchange(answer,nullptr)(QJsonObject{{"height",points.size()},{"bestblockhash",QString(64,'c')},{"points",points},{"span_seconds",86400}},{});QApplication::processEvents();
        return view->property("pgn_network_metrics_snapshot").toJsonObject().value("power");};
    // Never across the end of a minute.
    while(QDateTime::currentSecsSinceEpoch()%60>55)QThread::msleep(200);
    const auto first=read();const int once=asked;
    require(read()==first&&read()==first&&asked==once,"The same chain read again worked the power out again");
    ++revision;require(read()!=first&&asked==once+1,"New tickets must be told at once");
    points.append(QJsonObject{{"time",now-60},{"height",4},{"gold_count",4},{"hash",QString(64,'d')},{"merit_target_q16",28*65536},{"window_seconds",600},{"reported_positions","0"},{"audited_positions","0"}});
    read();require(asked==once+2,"A new block must be told at once");
}
// The power is asked at regular times up to now, whatever the blocks do.
static void powerReadings(){
    std::function<void(QJsonObject,QString)> answer;
    NetworkMetricsHub hub([&](int,auto callback){answer=std::move(callback);});
    const auto now=QDateTime::currentSecsSinceEpoch();std::vector<qint64> asked;
    hub.readPower=[&](const std::vector<qint64>& times){asked=times;std::vector<std::optional<double>> out(times.size(),2.2e12);out.front().reset();return out;};
    std::unique_ptr<QWidget> view(createNetworkMetricsView(&hub));view->resize(1100,400);view->show();QApplication::processEvents();
    hub.refresh();
    // The last block is five hours old and brought nothing: every card works.
    QJsonArray points;for(int i=0;i<3;++i)points.append(QJsonObject{{"time",now-86400+i*34200},{"height",i+1},{"gold_count",i+1},{"hash",QString(64,QChar(u'a'+i))},
        {"merit_target_q16",28*65536},{"window_seconds",600},{"reported_positions","0"},{"audited_positions","0"}});
    require(bool(answer),"The hub asked nothing");
    answer(QJsonObject{{"height",3},{"bestblockhash",QString(64,'c')},{"points",points},{"span_seconds",86400}},{});QApplication::processEvents();
    require(asked.size()>200&&asked.size()<=256&&asked.front()>=now-86400&&asked.back()>=now,"The power is not read over the whole period up to now");
    const auto shown=view->property("pgn_network_metrics_snapshot").toJsonObject();
    require(shown["power_now"].toDouble()==2.2e12&&shown["power"].toArray().first().toObject()["rate"].isNull(),"A time without a reading must stay without one");
    bool said=false;for(auto* label:view->findChildren<QLabel*>())said=said||(label->text().contains("Network power 2.2 Tpos/s")&&label->text().contains("no block since"));
    require(said,"A long wait for a block changed the power shown");
    auto* chart=view->findChild<QWidget*>("pgn-wallet-network-chart");view->grab();
    require(chart->property("pgn_rate_plot_bounds").toList()[1].toDouble()>=double(now)*1000.,"The curve stops at the last block");
}
// Alex, 10 Dec 2026: the axis said 17:46 where the bubble said 18:46. A sample ending on a block is placed at that
// block's own time (its median time past is about an hour behind on a 10-minute chain); the caption follows, in this
// computer's time or in UTC.
static void blockTimes(){
    using namespace pgn::ui;
    const qint64 t0=1793550000;
    QJsonArray points;
    for(int i=0;i<3;++i)points.append(QJsonObject{{"time",t0+i*600},{"height",i+1},{"hash",QString(64,char('a'+i))},
        {"gold_count",i+1},{"merit_target_q16",28*65536},{"window_seconds",600},{"reported_positions","1000"},{"audited_positions","0"}});
    QJsonObject snapshot{{"schema","PGN_NETWORK_METRICS_V1"},{"height",3},{"bestblockhash",QString(64,'c')},{"points",points},
        {"median_time_past",t0+1200},{"window_seconds",600},{"span_seconds",86400}};
    NetworkSeriesChart chart;chart.resize(900,300);
    chart.setSnapshot(snapshot);
    require(std::abs(chart.tipTimeMs()-double(t0+1200)*1000.)<1.,"Without blocks a sample keeps the Core's time");
    auto series=std::make_shared<pgn::wallet::DifficultySeries>();
    series->genesis=QString(64,'a');series->tipHash=QString(64,'c');series->complete=true;series->points.resize(4);
    for(int h=1;h<=3;++h){auto& point=series->points[std::size_t(h)];point.medianTime=t0+(h-1)*600;point.time=point.medianTime+3600;
        point.meritQ16=28*65536;point.value=28.;}
    chart.setBlockDifficulty(series);
    require(std::abs(chart.tipTimeMs()-double(t0+1200+3600)*1000.)<1.,"A sample is not placed at its block's own time");
    const auto end=QDateTime::fromSecsSinceEpoch(t0+1200+3600,QTimeZone::utc());
    const auto now=end.addSecs(60);
    const auto utc=networkMetricsCaption(snapshot,{},now,true,chart.tipTimeMs());
    const auto local=networkMetricsCaption(snapshot,{},now,false,chart.tipTimeMs());
    require(utc.contains(QLocale::c().toString(end,"d MMM HH:mm")+" UTC")&&!utc.contains("Historical"),"The UTC caption does not name the block's time");
    require(local.contains(QLocale::c().toString(end.toLocalTime(),"d MMM HH:mm"))&&!local.contains("UTC"),"The local caption does not use this computer's time");
    chart.setUtc(true);require(chart.utc(),"The chart does not keep the UTC choice");
}
// Alex, 10 Dec 2026: while the chain is younger than a day, 24 h, 7 d and All draw the same points and scales.
static void youngChain(){
    using namespace pgn::ui;
    std::deque<std::pair<int,std::function<void(QJsonObject,QString)>>> reads;
    NetworkMetricsHub hub([&](int span,auto callback){reads.push_back({span,std::move(callback)});});
    const qint64 t0=1793550000;
    QJsonArray points;for(int i=0;i<3;++i)points.append(QJsonObject{{"time",t0+i*600},{"height",i+1}});
    const QJsonObject young{{"height",3},{"points",points},{"median_time_past",t0+1200}};
    hub.refresh();require(reads.size()==1&&reads.front().first==604800,"The first read does not ask the chosen period");
    auto answer=[&](const QJsonObject& s){auto r=std::move(reads.front());reads.pop_front();r.second(s,{});};
    answer(young);
    auto choose=[&](int span){if(hub.span()==span)hub.refresh();else hub.setSpan(span);};
    for(const int span:{604800,86400}){choose(span);
        require(reads.size()==1&&reads.front().first==86400,"A young chain is not read over the day that holds all of it");answer(young);}
    QJsonArray later=points;later.removeFirst();
    choose(604800);answer(QJsonObject{{"height",3},{"points",later},{"median_time_past",t0+1200}});
    hub.refresh();require(reads.size()==1&&reads.front().first==604800,"A chain older than the day is not read over the chosen period");
    answer(young);
}
int main(int argc,char** argv){
    QApplication app(argc,argv);app.setStyleSheet(dataPanelStyle()+HorizonWorkspaceControlStyle());std::deque<std::pair<int,std::function<void(QJsonObject,QString)>>> pending;
    blockTimes();youngChain();powerReadings();powerOnlyWhenNew();
    NetworkMetricsHub hub([&](int span,auto callback){pending.push_back({span,std::move(callback)});});
    auto* home=createNetworkMetricsView(&hub);auto* history=createNetworkMetricsView(&hub);
    home->resize(700,260);history->resize(1100,600);home->show();history->show();app.processEvents();
    require(pending.size()==1,"Two views opened duplicate parallel requests");
    require(pending.front().first==604800,"Wallet chart did not open on seven days");
    require(home->findChild<QPushButton*>("pgn-network-metrics-span-604800")->isChecked()&&
            !home->findChild<QPushButton*>("pgn-network-metrics-span-3600"),
            "Wallet period controls lost the seven-day default or expose one hour");
    // The dashed average is on by default (Alex, 10 Dec 2026); the measured points are drawn either way.
    require(home->findChild<QPushButton*>("pgn-wallet-network-chart-smooth")->isChecked(),
            "The chart must open with the dashed average of the hashrate");
    home->findChild<QPushButton*>("pgn-wallet-network-chart-smooth")->click();  // the checks below start from the measured values alone
    QJsonArray points;for(int i=0;i<3;++i)points.append(QJsonObject{{"time",1793550000+i*300},{"height",i+1},
        {"gold_count",i},{"hash",QString(64,QChar(u'a'+i))},{"merit_target_q16",28*65536+i*137},{"window_seconds",600},{"reported_positions","600000000000000"},{"audited_positions","200000000000000"}});
    auto snapshot=withPower({{"height",3},{"bestblockhash",QString(64,'c')},{"points",points}});
    auto answer=[&](QJsonObject value,QString error={}){auto callback=std::move(pending.front().second);pending.pop_front();callback(value,error);app.processEvents();};
    answer(snapshot);if(!pending.empty())answer(snapshot);
    require(networkGoldCount(snapshot)==2,"Primary Gold count must not be the coordination ledger height");
    require(networkMetricsCaption(snapshot,{}).contains("Gold blocks 2"),"Primary caption does not show Gold blocks");
    const auto sampleEnd=QDateTime::fromSecsSinceEpoch(1793550600,Qt::UTC);
    auto zeroLast=points.last().toObject();
    zeroLast.insert("reported_positions","0");
    zeroLast.insert("audited_positions","0");
    auto zeroPoints=points;
    zeroPoints.replace(2,zeroLast);
    auto zeroSnapshot=snapshot;
    zeroSnapshot.insert("points",zeroPoints);
    // Nobody works any more: a real zero.
    zeroSnapshot=withPower(zeroSnapshot);
    const auto freshZero=networkMetricsCaption(zeroSnapshot,{},sampleEnd.addSecs(120));
    require(freshZero.contains("Network power 0 pos/s")&&freshZero.contains("last block 1 Nov 16:30 UTC"),
            "A real zero must remain visible beside the time of the last block");
    const auto oldZero=networkMetricsCaption(zeroSnapshot,{},sampleEnd.addSecs(16*3600));
    require(oldZero.contains("no block since 1 Nov 16:30 UTC"),
            "A long wait for a block must be said");
    zeroLast.remove("reported_positions");
    zeroPoints.replace(2,zeroLast);
    auto unavailable=zeroSnapshot;
    unavailable.insert("points",zeroPoints);
    unavailable.insert("power_now",QJsonValue::Null);
    const auto unknown=networkMetricsCaption(unavailable,{},sampleEnd.addSecs(16*3600));
    require(unknown.contains("Network power no reading")&&!unknown.contains("0 pos/s"),
            "A missing reading must never be shown as zero");
    auto malformed=snapshot;auto badPoints=points;auto bad=badPoints.last().toObject();bad.remove("gold_count");badPoints.replace(2,bad);malformed.insert("points",badPoints);
    require(!networkGoldCount(malformed)&&networkMetricsCaption(malformed,{}).contains("unavailable"),"Absent Gold data invented a count");
    bad.insert("gold_count",0);badPoints.replace(2,bad);malformed.insert("points",badPoints);require(networkGoldCount(malformed)==0,"Verified zero Gold count was hidden");
    bad.insert("gold_count",4);badPoints.replace(2,bad);malformed.insert("points",badPoints);require(!networkGoldCount(malformed),"Gold count exceeded ledger height");
    bad.insert("gold_count",1.5);badPoints.replace(2,bad);malformed.insert("points",badPoints);require(!networkGoldCount(malformed),"Fractional Gold count accepted");
    malformed=snapshot;malformed.insert("bestblockhash",QString(64,'d'));require(!networkGoldCount(malformed),"Mixed branch Gold count accepted");
    malformed=snapshot;malformed.insert("height",4);require(!networkGoldCount(malformed),"Mixed height Gold count accepted");
    require(networkMetricsCaption(snapshot,"Connection lost").contains("unavailable")&&!networkMetricsCaption(snapshot,"Connection lost").contains("Gold blocks 2"),"Stale count presented as current after transport failure");
    require(networkMetricsTechnicalTip(snapshot).contains("3"),"Technical ledger height was lost");
    require(home->property("pgn_network_metrics_snapshot").toJsonObject()==snapshot&&history->property("pgn_network_metrics_snapshot").toJsonObject()==snapshot,"Views do not share one exact snapshot");
    for(auto* view:{home,history}){bool caption=false;for(auto* label:view->findChildren<QLabel*>())if(label->text().contains("Gold blocks 2")){caption=true;require(label->toolTip().contains("3"),"Actual caption lost technical ledger tooltip");}require(caption,"Actual graph widget does not show the verified Gold count");}
    auto shows=[](QWidget* view,const QString& text){
        const auto labels=view->findChildren<QLabel*>();
        return std::any_of(labels.begin(),labels.end(),[&](const auto* label){return label->text().contains(text);});
    };
    hub.refresh();
    answer(zeroSnapshot);
    require(shows(home,"Network power 0 pos/s")&&shows(history,"no block since"),
            "Both Wallet charts must show a real zero in the visible caption");
    require(home->property("pgn_network_metrics_snapshot").toJsonObject().value("points").toArray()==
            zeroSnapshot.value("points").toArray(),"Historical zero samples must be preserved");
    hub.refresh();
    answer(snapshot);
    QJsonObject reported{{"scope","gateway_signed_search_reports"},{"window_seconds",600},
        {"coverage_seconds",2},{"reports",1},{"reported_positions","600000000000000"}};
    // One power on the screen: what a node received lately is a detail, in the bubble.
    auto told=[](QWidget* view,const QString& text){const auto labels=view->findChildren<QLabel*>();return std::any_of(labels.begin(),labels.end(),[&](const auto* label){return label->toolTip().contains(text);});};
    hub.observeGatewaySearch(QString(64,'b'),reported);
    require(!told(home,"Reports this node received"),"Observation for a different branch changed the graph");
    hub.observeGatewaySearch(QString(64,'c'),reported);
    require(told(home,"counting since 2 s")&&told(history,"counting since 2 s"),
        "Paired graph views presented partial observations as a complete window");
    reported.insert("coverage_seconds",600);
    hub.observeGatewaySearch(QString(64,'c'),reported);
    require(told(home,"received in the last 10 min: 1 Tpos/s")&&told(history,"received in the last 10 min")&&!shows(home,"received"),"Verified gateway observation is missing");
    require(home->property("pgn_network_metrics_snapshot").toJsonObject().value("points").toArray()==points,
        "Gateway observation changed the confirmed history");
    hub.observeGatewaySearch(QString(64,'c'),{});
    auto* walletChart=home->findChild<QWidget*>("pgn-wallet-network-chart");
    require(walletChart,"Wallet balances does not expose the unified chart");
    auto draw=[&](QWidget* view){
        app.processEvents();
        QImage image(view->size(),QImage::Format_ARGB32);
        image.fill(Qt::transparent);
        view->render(&image);
        return image;
    };
    auto plotFor=[&]{
        const auto frame=walletChart->property("pgn_network_chart_geometry").toJsonArray();
        require(frame.size()==1,"Wallet balances must expose exactly one plot");
        const auto geometry=frame[0].toObject();
        require(geometry["lower_axis"].toString().contains("power")&&geometry["upper_axis"].toString().contains("difficulty"),
                "Wallet chart band units are swapped or absent");
        require(geometry["horizontal_ticks"].toInt()>=2,"Wallet chart lost regular time graduations");
        return QRectF(geometry["x"].toDouble(),geometry["y"].toDouble(),geometry["width"].toDouble(),geometry["height"].toDouble());
    };
    auto bounds=[&]{return walletChart->property("pgn_rate_plot_bounds").toList();};
    auto rateBand=[&]{
        const auto r=walletChart->property("pgn_network_chart_geometry").toJsonArray()[0].toObject()["rate_band"].toObject();
        return QRectF(r["x"].toDouble(),r["y"].toDouble(),r["width"].toDouble(),r["height"].toDouble());
    };
    auto hoverText=[&]{return walletChart->property("pgn_network_chart_hover_text").toString();};
    auto mouse=[&](QEvent::Type type,QPointF at,Qt::MouseButton button,Qt::MouseButtons buttons){
        QMouseEvent event(type,at,walletChart->mapToGlobal(at.toPoint()),button,buttons,Qt::NoModifier);
        QCoreApplication::sendEvent(walletChart,&event);
    };
    for(const int width:{520,800,1400}){
        home->resize(width,330);home->resize(width,std::max(330,home->minimumSizeHint().height()));  // a layout gives it no less
        const auto image=draw(home);
        const auto plot=plotFor();
        const auto rate=bounds(), merit=walletChart->property("pgn_merit_plot_bounds").toList();
        require(rate[0]==merit[0]&&rate[1]==merit[1]&&rate[2]!=merit[2],"Wallet bands are not independent on one time viewport");
        require(merit[3].toDouble()-merit[2].toDouble()<1.,"Wallet merit axis lost its own scale");
        int ratePixels=0,meritPixels=0;
        const auto origin=walletChart->mapTo(home,QPoint());
        for(int y=int(plot.top());y<=plot.bottom();++y)for(int x=int(plot.left()+4);x<plot.right()-4;++x){
            const auto color=image.pixelColor(origin+QPoint(x,y));
            if(color.green()>110&&color.green()-color.red()>50&&color.green()>color.blue())++ratePixels;
            if(color.red()>130&&color.green()>100&&color.green()-color.blue()>50)++meritPixels;
        }
        require(ratePixels>30&&meritPixels>30,"Both exact-source curves must paint in the shared plot");
        const auto middle=plot.center();
        mouse(QEvent::MouseMove,middle,Qt::NoButton,Qt::NoButton);
        const auto hover=walletChart->property("pgn_network_chart_hover").toJsonObject();
        require(hover["sample_index"].toInt()==1&&hover["reported_positions"]==points[1].toObject()["reported_positions"],
                "Wallet hover did not retain an actual observation");
        require(!hoverText().contains("Average:")&&hoverText().contains("Network power:")&&hoverText().contains("Exact target")&&hoverText().contains("Audited:"),
                "Wallet tooltip must show the measurement alone while smoothing is off");
        const auto drawn=walletChart->property("pgn_network_chart_geometry").toJsonArray()[0].toObject();
        require(drawn["raw_points"].toInt()==3&&drawn["smoothed_points"].toInt()==0,
                "Every measured sample must be drawn as its own point, and no estimate by default");
        if(argc>1)require(image.save(QString::fromLocal8Bit(argv[1])+QString("/wallet-%1.png").arg(width)),"Wallet render receipt failed");
    }
    const auto plot=plotFor();
    const auto center=plot.center();
    const auto screen=walletChart->mapToGlobal(center.toPoint());
    const auto unzoomed=bounds();
    walletChart->setProperty("pgn_network_chart_instant_zoom",true); // the glide itself is drawn, not waited for, here
    QWheelEvent wheel(center,screen,{},QPoint(0,480),Qt::NoButton,Qt::NoModifier,Qt::ScrollUpdate,false);
    QCoreApplication::sendEvent(walletChart,&wheel);
    draw(home);
    const auto zoomed=bounds();
    require(zoomed[1].toDouble()-zoomed[0].toDouble()<unzoomed[1].toDouble()-unzoomed[0].toDouble(),"Wallet scroll did not zoom");
    require(std::abs((zoomed[0].toDouble()+zoomed[1].toDouble())-(unzoomed[0].toDouble()+unzoomed[1].toDouble()))<.1,
            "Wallet zoom changed the timestamp below the middle of the pointer");
    mouse(QEvent::MouseButtonPress,center,Qt::RightButton,Qt::RightButton);
    const auto left=center-QPointF(plot.width()/10.,0.);
    mouse(QEvent::MouseMove,left,Qt::NoButton,Qt::RightButton);
    draw(home);
    const auto during=bounds();
    require(during[0].toDouble()>zoomed[0].toDouble(),"Wallet pan redraws only after button release");
    mouse(QEvent::MouseButtonRelease,left,Qt::RightButton,Qt::NoButton);
    draw(home);
    require(during==bounds()&&pending.empty(),"Wallet pan snapped or requested data on release");
    home->findChild<QPushButton*>("pgn-wallet-network-chart-reset")->click();
    draw(home);
    require(bounds()==unzoomed,"Wallet reset did not recover the full selected period");
    QJsonArray noisy;
    for(int i=0;i<21;++i){
        auto point=points[0].toObject();
        point.insert("time",1793550000+i*30);
        point.insert("height",i+1);
        point.insert("reported_positions", i==10?"1200000000000000":"600000000000000");
        noisy.append(point);
    }
    auto noisySnapshot=snapshot;noisySnapshot.insert("points",noisy);
    noisySnapshot.insert("span_seconds",3600);noisySnapshot.insert("window_seconds",600);noisySnapshot=withPower(noisySnapshot);
    hub.refresh();answer(noisySnapshot);draw(home);
    mouse(QEvent::MouseMove,plotFor().center(),Qt::NoButton,Qt::NoButton);
    const auto measured=walletChart->property("pgn_network_chart_hover").toJsonObject();
    require(measured["reported_positions"]=="1200000000000000"&&measured["visible_rate"].toDouble()==2e12&&!measured.contains("smoothed_rate"),
            "The one-sample spike must be shown at its measured value by default");
    const auto drawnPoints=[&]{return walletChart->property("pgn_network_chart_geometry").toJsonArray()[0].toObject();};
    require(drawnPoints()["raw_points"].toInt()==21&&drawnPoints()["smoothed_points"].toInt()==0,"Measured points are missing");
    const auto rawBounds=bounds();
    home->findChild<QPushButton*>("pgn-wallet-network-chart-smooth")->click();
    const auto smoothedImage=draw(home);
    {
        // The legend's switches (Alex, 26 Dec 2026): a hidden tier leaves its height, and the last curve stays.
        const auto curve=[&](const char* name){return home->findChild<QPushButton*>(QString("pgn-wallet-network-chart-")+name);};
        const auto tall=[&](const char* band){return drawnPoints()[band].toObject()["height"].toDouble();};
        const auto rate=tall("rate_band"),merit=tall("merit_band");
        curve("difficulty")->click();draw(home);
        require(tall("rate_band")>rate+merit&&tall("merit_band")==0,"The network power does not take the room of the hidden difficulty");
        require(!hoverText().contains("Difficulty"),"A hidden curve is still read");
        curve("smooth")->click();curve("power")->click();draw(home);
        require(curve("power")->isChecked(),"The last curve can be hidden");
        curve("difficulty")->click();curve("power")->click();draw(home);
        require(tall("merit_band")>rate&&tall("rate_band")==0,"The difficulty does not take the whole height");
        curve("power")->click();curve("smooth")->click();draw(home);
        require(tall("rate_band")==rate&&tall("merit_band")==merit,"The curves do not come back as they were");
    }
    mouse(QEvent::MouseMove,plotFor().center(),Qt::NoButton,Qt::NoButton);
    const auto filtered=walletChart->property("pgn_network_chart_hover").toJsonObject();
    require(filtered["visible_rate"].toDouble()==2e12&&filtered["smoothed_rate"].toDouble()>1.0e12&&filtered["smoothed_rate"].toDouble()<1.1e12,
            "Smoothing must add an attenuated estimate beside the measurement, never replace it");
    require(hoverText().contains("Network power:")&&hoverText().contains("Average:"),
            "Wallet tooltip conflates exact and smoothed values");
    require(drawnPoints()["raw_points"].toInt()==21&&drawnPoints()["smoothed_points"].toInt()==21&&bounds()==rawBounds,
            "Smoothing removed measured points or moved their scale");
    {
        // The spike itself stays on screen under the dashed estimate.
        const auto plot=rateBand();const auto axis=bounds();const auto origin=walletChart->mapTo(home,QPoint());
        const double y=plot.bottom()-(2e12-axis[2].toDouble())*plot.height()/(axis[3].toDouble()-axis[2].toDouble());
        const auto pixel=smoothedImage.pixelColor(origin+QPointF(plot.center().x(),y).toPoint());
        require(pixel.green()>170&&pixel.green()-pixel.red()>65,"The measured spike is not painted while smoothing is on");
    }
    home->findChild<QPushButton*>("pgn-wallet-network-chart-smooth")->click();
    draw(home);
    mouse(QEvent::MouseMove,plotFor().center(),Qt::NoButton,Qt::NoButton);
    require(walletChart->property("pgn_network_chart_hover").toJsonObject()["visible_rate"].toDouble()==2e12
            &&!walletChart->property("pgn_network_chart_hover").toJsonObject().contains("smoothed_rate"),
            "Unchecking Smooth did not remove the estimate");
    auto* week = home->findChild<QPushButton*>("pgn-network-metrics-span-604800");
    auto* homeDay = home->findChild<QPushButton*>("pgn-network-metrics-span-86400");
    homeDay->click();
    require(pending.size()==1&&pending.front().first==86400,"Wallet period did not dispatch the shared request");
    week->click();
    answer(noisySnapshot);
    require(pending.size()==1&&pending.front().first==604800,"Superseded Wallet period response was not discarded");
    require(home->property("pgn_network_metrics_snapshot").toJsonObject()==noisySnapshot,"Stale period replaced Wallet frame");
    answer(noisySnapshot);
    homeDay->click();
    require(pending.size()==1&&pending.front().first==86400,"Wallet could not select a day after a week");

    QJsonArray daily;
    for(int i=0;i<133;++i){
        auto point=points[0].toObject();
        const int work=310+int(120.*std::sin(i*0.07))+((i%4==0)?130:-45)+(i>53&&i<82?165:0);
        point.insert("time",1793516400+i*600);
        point.insert("height",i+1);
        point.insert("gold_count",i/3);
        point.insert("merit_target_q16",27*65536+(i/12)*1638+(i>94?6554:0));
        point.insert("reported_positions",QString::number(qint64(work)*600000000000LL));
        if(i==28)point.insert("window_seconds",0);
        daily.append(point);
    }
    auto dailySnapshot=snapshot;
    dailySnapshot.insert("height",133);
    dailySnapshot.insert("bestblockhash", QString(64,'a'));
    dailySnapshot.insert("span_seconds",86400);
    dailySnapshot.insert("window_seconds",600);
    dailySnapshot.insert("points",daily);
    dailySnapshot=withPower(dailySnapshot);
    answer(dailySnapshot);
    require(homeDay->isChecked()&&!week->isChecked(),"Wallet period selector and shared snapshot diverged");
    home->findChild<QPushButton*>("pgn-wallet-network-chart-smooth")->click();
    home->resize(1140,345);
    const auto dailyImage=draw(home);
    const auto dailyPlot=plotFor();
    require(walletChart->property("pgn_network_chart_time_ticks").toList().size()>=5,"Wide daily view lacks enough time ticks");
    const double missingFraction=28./132.;
    mouse(QEvent::MouseMove,QPointF(dailyPlot.left()+missingFraction*dailyPlot.width(),dailyPlot.center().y()),Qt::NoButton,Qt::NoButton);
    require(!walletChart->property("pgn_network_chart_hover").toJsonObject().contains("visible_rate"),
            "Wallet rate filter filled an unavailable sample");
    if(argc>1)require(dailyImage.save(QString::fromLocal8Bit(argv[1])+"/wallet-illustrative-day.png"),"Daily render receipt failed");

    QEvent leave(QEvent::Leave);
    QCoreApplication::sendEvent(walletChart,&leave);
    const auto shortDay=draw(walletChart);
    // Without a pointer the newest point stays selected in the line above the chart (Alex, 24 Dec 2026).
    auto info=[&]{return walletChart->property("pgn_network_chart_info").toString();};
    const auto newest=info();
    require(!newest.isEmpty()&&hoverText().isEmpty(),"The newest point is not selected without a pointer");
    mouse(QEvent::MouseMove,QPointF(dailyPlot.left()+3.,dailyPlot.center().y()),Qt::NoButton,Qt::NoButton);draw(walletChart);
    require(!info().isEmpty()&&info()!=newest&&!hoverText().isEmpty(),"The pointer does not replace the newest point");
    QCoreApplication::sendEvent(walletChart,&leave);draw(walletChart);
    require(info()==newest,"The newest point does not come back when the pointer leaves");
    auto sameObservations=dailySnapshot;
    sameObservations.insert("span_seconds",604800);
    week->click();answer(sameObservations);
    require(draw(walletChart)==shortDay,"Changing the time span distorted the same observed series");
    homeDay->click();answer(dailySnapshot);

    hub.refresh();answer(snapshot);draw(home);

    hub.refresh();answer({},"Injected connection loss");require(home->property("pgn_network_metrics_snapshot").toJsonObject()==snapshot,"Read failure erased the last verified frame");
    auto* day=history->findChild<QPushButton*>("pgn-network-metrics-span-86400");
    auto* historyWeek=history->findChild<QPushButton*>("pgn-network-metrics-span-604800");historyWeek->click();
    require(pending.size()==1&&pending.front().first==604800,"History button did not select its bounded request");
    day->click();answer(snapshot);
    require(pending.size()==1&&pending.front().first==86400,"Stale history response was not replaced");answer(snapshot);
    require(day->isChecked()&&!historyWeek->isChecked(),"Span selection is ambiguous");
    // A full bounded source history stays exact; no resampling/interpolation is
    // promoted to a data observation. The first real sample also renders.
    QJsonArray dense;for(int i=0;i<256;++i){auto point=points[0].toObject();point.insert("time",1793550000+i*60);point.insert("height",i+1);point.insert("merit_target_q16",28*65536+i);dense.append(point);}
    auto render=[&](QWidget* view){app.processEvents();QImage image(view->size(),QImage::Format_ARGB32);image.fill(Qt::transparent);view->render(&image);return image;};
    hub.refresh();answer(QJsonObject{{"height",256},{"points",dense}});render(home);require(walletChart->property("pgn_network_chart_geometry").toJsonArray()[0].toObject().value("samples")==256,"Dense bounded history lost source points");require(walletChart->property("pgn_network_chart_hover").toJsonObject().isEmpty(),"Changed snapshot retained old sample hover");
    hub.refresh();answer(withPower({{"height",1},{"points",QJsonArray{points.first()}}}));render(home);require(walletChart->property("pgn_rate_plot_bounds").toList()[3].toDouble()>0,"Single-sample rate is degenerate");
    auto genesisPoint=points.first().toObject();
    genesisPoint.insert("height",0);
    genesisPoint.insert("time",1793400000);
    hub.refresh();
    answer(QJsonObject{{"height",0},{"points",QJsonArray{genesisPoint}}});
    render(home);
    require(walletChart->property("pgn_network_chart_geometry").toJsonArray().isEmpty(),
            "Genesis metadata anchored the chart without any confirmed Gold sample");
    hub.refresh();
    answer(QJsonObject{{"height",1},{"points",QJsonArray{genesisPoint,points.first()}}});
    render(home);
    require(walletChart->property("pgn_network_chart_geometry").toJsonArray()[0].toObject().value("samples")==1,
            "The first real observation was lost alongside Genesis metadata");
    hub.refresh();answer(QJsonObject{{"height",0},{"points",QJsonArray{}}});render(home);require(walletChart->property("pgn_merit_plot_bounds").toList().isEmpty()&&walletChart->property("pgn_rate_plot_bounds").toList().isEmpty(),"Empty source kept old data bounds");
    {
        // A local node: one-hour period, and the difficulty of every block from the header archive.
        std::deque<std::pair<int,std::function<void(QJsonObject,QString)>>> reads;
        NetworkMetricsHub node([&](int span,auto callback){reads.push_back({span,std::move(callback)});});
        node.setFinestSpan(3600);
        std::unique_ptr<QWidget> full(createNetworkMetricsView(&node));
        full->resize(1100,600);full->show();app.processEvents();
        // A narrow window gives the legend its own line, a wide one takes it back: the status never piles up.
        for(const int width:{700,1100,1900,1100}){
            full->resize(width,600);app.processEvents();
            auto* power=full->findChild<QWidget*>("pgn-wallet-network-chart-power");
            auto* day=full->findChild<QWidget*>("pgn-network-metrics-span-86400");
            const int legend=power->mapTo(full.get(),QPoint()).y(),chips=day->mapTo(full.get(),QPoint()).y();
            if(full->width()>std::max(width,1000)||(width==1900)!=(std::abs(legend-chips)<8)||power->mapTo(full.get(),QPoint(power->width(),0)).x()>full->width())
                throw std::runtime_error("the legend has no room of its own at "+std::to_string(width));
        }
        auto* chart=full->findChild<QWidget*>("pgn-wallet-network-chart");
        auto* hour=full->findChild<QPushButton*>("pgn-network-metrics-span-3600");
        auto* all=full->findChild<QPushButton*>("pgn-network-metrics-span-all");
        require(chart&&hour&&all&&!hour->isChecked()&&!all->isChecked(),"A local node must offer 1 h and All beside 24 h and 7 d");
        require(reads.size()==1,"The node chart did not ask for its first snapshot");
        reads.front().second(dailySnapshot,{});reads.pop_front();app.processEvents();
        if(!reads.empty()){reads.front().second(dailySnapshot,{});reads.pop_front();app.processEvents();}
        const auto frame=[&]{
            app.processEvents();
            QImage image(full->size(),QImage::Format_ARGB32);image.fill(Qt::transparent);full->render(&image);
            return image;
        };
        const auto geometry=[&]{frame();return chart->property("pgn_network_chart_geometry").toJsonArray()[0].toObject();};
        const auto band=[&](const char* name){
            const auto r=geometry()[name].toObject();
            return QRectF(r["x"].toDouble(),r["y"].toDouble(),r["width"].toDouble(),r["height"].toDouble());
        };
        const auto meritBounds=[&]{frame();return chart->property("pgn_merit_plot_bounds").toList();};
        const auto send=[&](QEvent::Type type,QPointF at,Qt::MouseButton button,Qt::MouseButtons buttons){
            QMouseEvent event(type,at,chart->mapToGlobal(at.toPoint()),button,buttons,Qt::NoModifier);
            QCoreApplication::sendEvent(chart,&event);
        };
        const auto hoverTime=[&](double seconds){
            const auto b=meritBounds();const auto plot=band("merit_band");
            send(QEvent::MouseMove,QPointF(plot.left()+(seconds*1000.-b[0].toDouble())*plot.width()/(b[1].toDouble()-b[0].toDouble()),plot.center().y()),Qt::NoButton,Qt::NoButton);
            return chart->property("pgn_network_chart_hover").toJsonObject();
        };
        require(geometry()["merit_source"].toString()=="samples"&&geometry()["merit_values_in_view"].toInt()==133,
                "Without an archive the difficulty band must show the Core's samples");
        require(geometry()["upper_axis"].toString().contains("difficulty")&&geometry()["lower_axis"].toString().contains("power")
                &&band("merit_band").top()>band("rate_band").bottom()&&band("merit_band").top()-band("rate_band").bottom()<=12.
                &&band("merit_band").left()==band("rate_band").left()&&band("merit_band").width()==band("rate_band").width()
                &&band("rate_band").height()>2.*band("merit_band").height(),
                "Mockup v5 (Alex, 13 Dec 2026): the rate on top, the difficulty in its own tier right under it, one time axis");
        require(geometry()["axis_font_px"].toInt()>=12,"Chart text must be at least 12 px");
        for(auto* label:full->findChildren<QLabel*>()){label->ensurePolished();require(QFontInfo(label->font()).pixelSize()>=12,"Chart caption must be at least 12 px");}
        for(auto* button:full->findChildren<QPushButton*>()){button->ensurePolished();require(QFontInfo(button->font()).pixelSize()>=12,"Chart buttons must be at least 12 px");}

        // 9 000 blocks, 28 s apart, starting two days before the Core's samples and ending on the last one.
        const qint64 firstSample=1793516400,origin=firstSample-172800;
        const int spike=7000,missing=7500;
        auto series=std::make_shared<pgn::wallet::DifficultySeries>();
        series->genesis=QString(64,'a');series->tipHash=QString(64,'b');series->complete=true;
        series->points.resize(9001);
        for(int height=0;height<=9000;++height){
            auto& point=series->points[std::size_t(height)];
            // The header time places the block (Beta 88); the median time past lags behind it, as on a real chain.
            point.time=origin+qint64(height)*28;point.medianTime=point.time-90;
            if(height==missing)continue;
            point.meritQ16=height==spike?31*65536+12345:28*65536+(height/300)*97;
            point.value=double(point.meritQ16)/65536.;
        }
        node.setBlockDifficulty(series);
        auto shown=geometry();
        // Blocks 6172..9000 fall in the sampled period; one of them has no difficulty.
        require(shown["merit_source"].toString()=="blocks"&&shown["blocks"].toInt()==9000&&shown["merit_values_in_view"].toInt()==2828,
                "Every block of the visible period must be counted in the difficulty band");
        require(meritBounds()[3].toDouble()>=double(31*65536+12345)/65536.&&meritBounds()[2].toDouble()<=28.2,
                "A one-block difficulty spike was reduced away");
        {
            const auto image=frame();const auto plot=band("merit_band");const auto b=meritBounds();
            const double spikeMs=double(origin+qint64(spike)*28)*1000.;
            const int column=int((spikeMs-b[0].toDouble())*double(int(plot.width()))/(b[1].toDouble()-b[0].toDouble()));
            const double middle=plot.bottom()-(29.6-b[2].toDouble())*plot.height()/(b[3].toDouble()-b[2].toDouble());
            const auto origin2=chart->mapTo(full.get(),QPoint());
            const auto pixel=image.pixelColor(origin2+QPoint(int(plot.left())+column,int(middle)));
            require(pixel.red()>190&&pixel.green()>140&&pixel.blue()<170,"The spike's own pixel column does not reach its height");
        }
        auto exact=hoverTime(double(origin+qint64(spike)*28));
        require(exact["block_height"].toInt()==spike&&exact["block_merit_target_q16"].toInt()==31*65536+12345
                &&exact["block_difficulty"].toString()=="31.188370"&&exact["block_time"].toInteger()==origin+qint64(spike)*28
                &&exact.contains("sample_index"),"The pointer must read the exact block and the nearest measured sample");
        auto spoken=chart->property("pgn_network_chart_hover_text").toString();
        require(spoken.contains("Block 7000")&&spoken.contains("Exact target: 2043961 / 65536")&&spoken.contains("In this pixel")
                &&spoken.contains("Network power:"),"The bubble must name the block, its exact target and what shares its pixel");
        const auto beside=hoverTime(double(origin+qint64(missing)*28));
        require((beside["block_height"].toInt()==missing-1||beside["block_height"].toInt()==missing+1)&&beside["block_difficulty"].toString()!="0",
                "A block without a difficulty must never be read as zero");
        if(argc>1){hoverTime(double(origin+qint64(spike)*28));require(frame().save(QString::fromLocal8Bit(argv[1])+"/network-bands-1100.png"),"Band render receipt failed");}

        // Zoom until blocks stand apart: each is then its own dot and shares its pixel with no other.
        const auto unzoomed=meritBounds();chart->setProperty("pgn_network_chart_instant_zoom",true);
        require(!geometry().contains("overview")&&!full->findChild<QPushButton*>("pgn-wallet-network-chart-reset")->isEnabled(),"No overview strip (v5) and an idle reset");
        for(int turn=0;turn<12&&geometry()["merit_values_in_view"].toInt()>40;++turn){
            const auto b=meritBounds();const auto plot=band("merit_band");
            const QPointF at(plot.left()+(double(origin+qint64(spike)*28)*1000.-b[0].toDouble())*plot.width()/(b[1].toDouble()-b[0].toDouble()),plot.center().y());
            QWheelEvent wheel(at,chart->mapToGlobal(at.toPoint()),{},QPoint(0,360),Qt::NoButton,Qt::NoModifier,Qt::ScrollUpdate,false);
            QCoreApplication::sendEvent(chart,&wheel);
        }
        require(geometry()["merit_values_in_view"].toInt()<=40&&geometry()["merit_values_in_view"].toInt()>=2,"Zoom did not reach single blocks");
        exact=hoverTime(double(origin+qint64(spike)*28));
        require(exact["block_height"].toInt()==spike&&!chart->property("pgn_network_chart_hover_text").toString().contains("In this pixel"),
                "A zoomed block must stand alone in its pixel");
        require(full->findChild<QPushButton*>("pgn-wallet-network-chart-reset")->isEnabled(),"Reset must wake up once zoomed");
        if(argc>1)require(frame().save(QString::fromLocal8Bit(argv[1])+"/network-bands-zoom.png"),"Zoom render receipt failed");
        send(QEvent::MouseButtonDblClick,band("merit_band").center(),Qt::LeftButton,Qt::LeftButton);
        require(meritBounds()==unzoomed,"Double-click did not restore the whole period");

        // All: the chain from its first block. Difficulty is there; the node has no older search rate.
        // The chart reads the node every five seconds: on a busy computer one of these readings came meanwhile.
        while(!reads.empty()){reads.front().second(dailySnapshot,{});reads.pop_front();app.processEvents();}
        all->click();
        require(all->isChecked()&&!full->findChild<QPushButton*>("pgn-network-metrics-span-604800")->isChecked()&&reads.empty(),
                "All must reuse the seven-day snapshot and stand as its own choice");
        require(meritBounds()[0].toDouble()==double(origin+28)*1000.&&geometry()["merit_values_in_view"].toInt()==8999,
                "All must start at the first block and count every block");
        require(chart->property("pgn_rate_plot_bounds").toList()[0]==meritBounds()[0],"Both bands must keep one time axis");
        if(argc>1)require(frame().save(QString::fromLocal8Bit(argv[1])+"/network-bands-all.png"),"All render receipt failed");
        hour->click();
        require(reads.size()==1&&reads.front().first==3600&&hour->isChecked()&&!all->isChecked(),"1 h did not ask the node for one hour");
        reads.front().second(dailySnapshot,{});reads.pop_front();app.processEvents();
        require(meritBounds()[0].toDouble()==double(firstSample)*1000.,"Leaving All must return to the sampled period");
    }
    delete home;delete history;hub.refresh();answer(snapshot); // Closing subscribers cannot leave dangling callbacks.
    // Mining consumes the shared snapshot through an ordinary QWidget,
    // unlike the graph subclass. Test that exact subscription boundary.
    std::deque<std::function<void(QJsonObject,QString)>> visibilityReads;
    NetworkMetricsHub visibilityHub([&](int,auto callback){visibilityReads.push_back(std::move(callback));});
    QWidget miningPage,secondPage;int observations=0;
    visibilityHub.subscribe(&miningPage,[&](const auto&,const auto&){++observations;});
    visibilityHub.subscribe(&secondPage,[&](const auto&,const auto&){++observations;});
    visibilityHub.refresh();auto seed=std::move(visibilityReads.front());visibilityReads.pop_front();seed(snapshot,{});
    QEventLoop hiddenWait;QTimer::singleShot(5600,Qt::PreciseTimer,&hiddenWait,&QEventLoop::quit);hiddenWait.exec();
    require(visibilityReads.empty(),"Hidden pages must not poll a retained snapshot");
    miningPage.show();secondPage.show();app.processEvents();app.processEvents();
    if(visibilityReads.size()!=1){std::cerr<<"Hidden-page return did not request one fresh snapshot immediately; pending="<<visibilityReads.size()<<"\n";return 7;}
    miningPage.hide();miningPage.show();secondPage.hide();secondPage.show();app.processEvents();app.processEvents();
    require(visibilityReads.size()==1,"Showing two subscribers queued duplicate concurrent refreshes");
    auto fresh=std::move(visibilityReads.front());visibilityReads.pop_front();fresh(snapshot,{});app.processEvents();
    require(visibilityReads.empty()&&observations==4,"A visibility refresh queued an unnecessary follow-up read");
    miningPage.hide();miningPage.show();app.processEvents();app.processEvents();
    require(visibilityReads.empty(),"Rapid page toggles ignored the fresh five-second budget");
    std::deque<std::function<void(QJsonObject,QString)>> branchReads;
    NetworkMetricsHub branchHub([&](int,auto callback){branchReads.push_back(std::move(callback));});
    QWidget branchSubscriber;
    QJsonObject delivered;
    int deliveries=0;
    branchHub.subscribe(&branchSubscriber,[&](const auto& value,const auto&){delivered=value;++deliveries;});
    const auto genesis=QString(64,'a'), hashA=QString(64,'b'), hashB=QString(64,'c'), hashC=QString(64,'d');
    const auto runBranchRead=[&](const QJsonObject& data){
        require(branchReads.size()==1,"Each ledger branch has one in-flight metrics read");
        auto finish=std::move(branchReads.front());branchReads.pop_front();finish(data,{});
    };
    branchHub.observeTip(genesis,hashA,10);
    const QJsonObject oldSnapshot{{"genesis",genesis},{"height",10},{"bestblockhash",hashA}};
    runBranchRead(oldSnapshot);
    branchHub.refresh();
    branchHub.observeTip(genesis,hashB,10);
    require(deliveries==2&&delivered.isEmpty(),"Subscribers must immediately retire metrics from a known old branch");
    branchHub.observeTip(genesis,hashC,11);
    runBranchRead(oldSnapshot);
    require(deliveries==2,"An old in-flight metrics result crossed a known branch change");
    const QJsonObject verifiedNewSnapshot{{"genesis",genesis},{"height",12},{"bestblockhash",QString(64,'e')}};
    runBranchRead(verifiedNewSnapshot);
    require(deliveries==3&&delivered==verifiedNewSnapshot,"Verified metrics at a different height must flow during catch-up");
    std::cout<<"PASS wallet network chart and graph hub: shared frame, three two-band wallet renders, exact painted bubble, every block of the header archive with a one-block spike kept, single blocks when zoomed, overview strip, 1 h / All periods, pointer-anchored zoom, live pan, smoothing and raw mode, readable value/time axes, exact-sample crosshair/leave/change,256point history,single/empty source, retained error frame, stale response, exclusive selection, destroyed subscriber\n";
}
