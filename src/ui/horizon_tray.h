#pragma once
// Horizon beside the clock (Alex, 21 Dec 2026, task 30): a fourth button on the main window puts the
// window away; the icon by the clock keeps Horizon alive, a live card on hover tells what the miner is doing,
// and a right click opens a short menu. The card follows the window's art direction and only reads values.
#include "app/card_name.h"
#include "ui/horizon_tray_hover.h"
#include "ui/motion_material.h"
#include <QApplication>
#include <QButtonGroup>
#include <QCursor>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonObject>
#include <QLocale>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QScreen>
#include <QSettings>
#include <QSystemTrayIcon>
#include <QTimer>
#include <QToolButton>
#include <QHBoxLayout>
#include <QWidget>
#include <cmath>
#include <QtMath>
#include <functional>
#include <utility>

namespace pgn::ui {

struct TrayCardRow{QString label,value;QColor accent{};};
struct TrayWorker{QString name,ticket;double progress{-1},rate{};int load{-1};};
struct TrayCardState{QString status;QColor statusColor;bool live{};double rate{};
    QList<TrayCardRow> rows;QList<TrayWorker> workers;};

inline QString trayRate(double value){
    if(value<=0)return QStringLiteral("—");
    const char* units[]={" /s"," k/s"," M/s"," G/s"};int unit=0;
    while(value>=1000&&unit<3){value/=1000;++unit;}
    return QLocale(QLocale::English).toString(value,'f',value<10?2:value<100?1:0)+units[unit];
}

// Everything the card shows comes from the sample the flight recorder already reads.
// progress: the fraction the ticket rail of tab 01 shows, so both always say the same; else the frame's positions.
// One worker per graphics card. A sample that already lists "workers" (one ticket per card, lot 144) is read as
// it is; before that the miner's one ticket belongs to the first card.
inline TrayCardState trayCardState(const QJsonObject& sample,double progress=-1){
    TrayCardState s;
    const auto control=sample.value("mining_control").toObject(),ticket=sample.value("ticket").toObject(),
        network=sample.value("network").toObject();
    const bool wanted=control.value("desired_on").toBool();
    const auto phase=ticket.value("phase").toString();
    if(wanted&&!phase.isEmpty()&&phase.compare("Paused",Qt::CaseInsensitive)!=0){s.status="MINING";s.statusColor=QColor("#69efc5");s.live=true;}
    else if(wanted){s.status="STARTING";s.statusColor=QColor("#f0c060");s.live=true;}
    else{s.status="PAUSED";s.statusColor=QColor("#7fa9ad");}
    const auto number=[](const QJsonValue& v){return v.isUndefined()||v.isNull()?QString():"#"+QLocale(QLocale::English).toString(v.toInteger());};
    if(progress<0){const double done=ticket.value("positions").toDouble(-1),total=ticket.value("positions_total").toDouble(0);
        if(done>=0&&total>0)progress=done/total;}
    const double minerRate=ticket.value("average_rate").toDouble(ticket.value("speed_rate").toDouble());
    const auto listed=sample.value("workers").toArray();
    if(!listed.isEmpty()){
        for(const auto& value:listed){const auto w=value.toObject();
            s.workers.append({w.value("name").toString(),number(w.value("ticket_number")),w.value("progress").toDouble(-1),
                w.value("rate").toDouble(),w.value("load").toInt(-1)});}
    }else{
        int index=0;
        for(const auto& value:sample.value("hardware").toObject().value("devices").toArray()){
            const auto d=value.toObject();const auto name=d.value("name").toString();
            TrayWorker w{QString("GPU %1").arg(index)+(name.isEmpty()?QString():" · "+app::shortCardName(name)),{},-1,0,
                d.value("utilization_percent").isDouble()?qBound(0,d.value("utilization_percent").toInt(),100):-1};
            if(index==0){w.ticket=number(ticket.value("ticket_number"));w.progress=progress;w.rate=minerRate;}
            s.workers.append(w);++index;
        }
        if(s.workers.isEmpty()&&!number(ticket.value("ticket_number")).isEmpty())
            s.workers.append({"Miner",number(ticket.value("ticket_number")),progress,minerRate,-1});
    }
    for(auto& w:s.workers){if(w.progress>=0)w.progress=qBound(0.0,w.progress,1.0);s.rate+=w.rate;}
    if(s.rate<=0)s.rate=minerRate;
    int loads=0,sum=0;for(const auto& w:s.workers)if(w.load>=0){sum+=w.load;++loads;}
    const auto height=network.value("height");const auto peers=network.value("peers");
    // Left column: what the miner does (speed, load). Right column: the network (height, peers).
    s.rows.append({"Speed",trayRate(s.rate),QColor("#69efc5")});
    s.rows.append({"Chain height",height.isUndefined()?QStringLiteral("—"):QLocale(QLocale::English).toString(height.toInteger()),{}});
    s.rows.append({loads>1?"Average load":"Load",loads?QString("%1 %").arg(sum/loads):QStringLiteral("—"),{}});
    s.rows.append({"Peers",peers.isUndefined()?QStringLiteral("—"):QString::number(peers.toInt()),{}});
    return s;
}

// The card, version 3 (Alex 21 Dec 2026): the layout of the Windows 11 flyouts and of miner panels such as
// NiceHash QuickMiner. Four tiles, a speed chart with its scale, one line per graphics card with its ticket.
// Model 46A (24 Dec 2026): while the card is open, digits roll and bars glide from one reading to the next; a new block
// lights its tile in gold once, another number of peers in mint. A finished ticket empties its bar to the right.
class HorizonTrayCard final:public QWidget{
public:
    HorizonTrayCard():QWidget(nullptr,Qt::ToolTip|Qt::FramelessWindowHint|Qt::WindowStaysOnTopHint|Qt::WindowDoesNotAcceptFocus){
        setObjectName("pgn-tray-card");setAttribute(Qt::WA_TranslucentBackground);setAttribute(Qt::WA_ShowWithoutActivating);
        setFixedWidth(380);clock_.start();
        pulse_.setInterval(40);connect(&pulse_,&QTimer::timeout,this,[this]{update();});
        values_.onStep=[this]{update(tiles());update(cards());};
        fade_.onStep=[this]{setWindowOpacity(shown_?fade_.at():1.-fade_.at());};
        fade_.onDone=[this]{if(!shown_&&isVisible())hide();};
    }
    // The card comes and goes in a short fade (Alex, 25 Dec 2026: "ça apparaît trop brutalement").
    void appear(){if(std::exchange(shown_,true)&&isVisible())return;setWindowOpacity(0);show();raise();fade_.play(FadeInMs);}
    void leave(){if(!isVisible()||!std::exchange(shown_,false))return;fade_.play(FadeOutMs);}
    void vanish(){shown_=false;hide();}
    bool shown()const{return shown_&&isVisible();}
    motion::Motion& fade(){return fade_;}
    void setMark(const QPixmap& mark){mark_=mark;}
    void addDashboard(QWidget* summary){
        dashboard_=summary;
        dashboard_->setParent(this);
        auto* bar=new QWidget(this);
        bar->setObjectName("pgn-tray-tabs");
        bar->setGeometry(12,6,width()-24,29);
        bar->setStyleSheet("QWidget#pgn-tray-tabs{background:transparent;}"
            "QToolButton{background:#08242b;color:#c9eee7;border:1px solid #256573;border-radius:5px;padding:4px;}"
            "QToolButton:checked,QToolButton:hover{background:#0d4948;color:#ffffff;}");
        auto* layout=new QHBoxLayout(bar);
        layout->setContentsMargins(0,0,0,0);
        layout->setSpacing(6);
        auto* tabs=new QButtonGroup(this);
        for(const auto& title:{QStringLiteral("Mining"),QStringLiteral("Dashboard")}){
            auto* button=new QToolButton(bar);
            button->setText(title);
            button->setCheckable(true);
            button->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Preferred);
            tabs->addButton(button,title=="Dashboard"?1:0);
            layout->addWidget(button);
        }
        dashboardSelected_=QSettings().value("home/tray_dashboard",false).toBool();
        tabs->button(dashboardSelected_?1:0)->setChecked(true);
        connect(tabs,&QButtonGroup::idClicked,this,[this](int id){
            if(dashboardSelected_==(id==1))return;
            dashboardSelected_=id==1;
            QSettings().setValue("home/tray_dashboard",dashboardSelected_);
            if(dashboardSelected_){values_.finish();block_.finish();peers_.finish();}
            layoutCard();
            updatePulse();
            if(onDashboardVisibility)onDashboardVisibility(dashboardVisible());
            if(onCardSize)onCardSize();
            update();
        });
        layoutCard();
    }
    bool dashboardVisible()const{return dashboardSelected_&&isVisible();}
    std::function<void(bool)> onDashboardVisibility;
    std::function<void()> onCardSize;
    void setState(const TrayCardState& state){
        const auto drawn=bars();
        const auto before=std::exchange(state_,state);history_.append(state.rate);while(history_.size()>60)history_.removeFirst();
        const bool known=std::exchange(known_,true);
        bool moved=false;before_.clear();from_.clear();turned_.clear();
        for(int i=0;i<state.rows.size();++i){
            const bool same=known&&i<before.rows.size()&&before.rows[i].label==state.rows[i].label&&before.rows[i].value!=QStringLiteral("—");
            before_.append(same?before.rows[i].value:state.rows[i].value);moved|=before_.last()!=state.rows[i].value;}
        bool turned=false;
        for(int i=0;i<state.workers.size();++i){
            const auto& now=state.workers[i];const bool same=known&&i<before.workers.size()&&before.workers[i].name==now.name&&before.workers[i].progress>=0&&now.progress>=0;
            from_.append(same?drawn.value(i,now.progress):now.progress);turned_.append(same&&!now.ticket.isEmpty()&&!before.workers[i].ticket.isEmpty()&&before.workers[i].ticket!=now.ticket);
            turned|=turned_.last();moved|=from_.last()!=now.progress;}
        layoutCard();
        if(dashboardSelected_)return;
        update();
        const auto changed=[&](int row){return row<state.rows.size()&&before_[row]!=state.rows[row].value;};
        if(changed(1))block_.play(LightMs,QEasingCurve::Linear);
        if(changed(3))peers_.play(LightMs,QEasingCurve::Linear);
        length_=turned?640:RollMs;
        if(moved||turned)values_.play(length_,QEasingCurve::Linear);else values_.finish();
    }
    const TrayCardState& state()const{return state_;}
    const QList<double>& history()const{return history_;}
    motion::Motion& valuesMotion(){return values_;}
    motion::Motion& blockLight(){return block_;}
    motion::Motion& peersLight(){return peers_;}
    // Where the end of each bar is drawn at this instant.
    QList<double> bars()const{
        QList<double> out;const double ms=values_.at()*length_;
        for(int i=0;i<state_.workers.size();++i){const double to=state_.workers[i].progress;
            out.append(!values_.moving()||i>=from_.size()?to:turned_[i]?to*motion::soft((ms-320)/320):motion::between(from_[i],to,motion::soft(ms/320)));}
        return out;}
protected:
    void showEvent(QShowEvent* event)override{
        QWidget::showEvent(event);updatePulse();if(onDashboardVisibility)onDashboardVisibility(dashboardVisible());
    }
    void hideEvent(QHideEvent* event)override{
        pulse_.stop();QWidget::hideEvent(event);if(onDashboardVisibility)onDashboardVisibility(false);
    }
    static constexpr int Top=52,Tiles=116,Chart=118,WorkerHead=26,WorkerRow=46;
    static int heightFor(const TrayCardState& s){return Top+Tiles+Chart+WorkerHead+int(std::max<qsizetype>(1,s.workers.size()))*WorkerRow+10;}
    static QString axis(double value){
        if(value<=0)return QStringLiteral("0");
        const char* units[]={"","k","M","G"};int unit=0;while(value>=1000&&unit<3){value/=1000;++unit;}
        return QLocale(QLocale::English).toString(value,'f',value<10?1:0)+units[unit];
    }
    void paintEvent(QPaintEvent*)override{
        QPainter p(this);p.setRenderHint(QPainter::Antialiasing);p.setRenderHint(QPainter::SmoothPixmapTransform);
        const QRectF frame=QRectF(rect()).adjusted(1,1,-1,-1);
        QPainterPath path;path.addRoundedRect(frame,10,10);
        QLinearGradient back(frame.topLeft(),frame.bottomLeft());back.setColorAt(0,QColor("#0b2a31"));back.setColorAt(1,QColor("#061a1f"));
        p.fillPath(path,back);p.setPen(QPen(QColor("#256573"),1));p.drawPath(path);
        if(dashboardSelected_)return;
        p.translate(0,tabHeight());
        const bool calm=calmMotion();
        const double t=calm?0:clock_.elapsed()/1000.0;
        if(state_.live&&!calm){const double x=frame.left()+std::fmod(t*140,frame.width()+80)-40;
            QLinearGradient band(x-50,0,x+50,0);band.setColorAt(0,QColor(105,239,197,0));band.setColorAt(.5,QColor(105,239,197,200));band.setColorAt(1,QColor(105,239,197,0));
            p.setPen(QPen(QBrush(band),2));p.drawLine(QPointF(frame.left()+12,frame.top()+1),QPointF(frame.right()-12,frame.top()+1));}
        const QColor dim("#7fa9ad"),text("#e8fffb"),line("#17434d");
        const QFont caption("Segoe UI",7,QFont::Bold),body("Segoe UI",9),strong("Segoe UI",9,QFont::DemiBold);
        // Header: mark, name, state.
        if(!mark_.isNull())p.drawPixmap(QRectF(16,14,24,24),mark_,mark_.rect());
        p.setPen(text);p.setFont(QFont("Segoe UI",11,QFont::DemiBold));
        p.drawText(QRectF(mark_.isNull()?16:48,12,170,28),Qt::AlignVCenter|Qt::AlignLeft,"PGN Horizon");
        p.setFont(caption);const int pillWidth=QFontMetrics(caption).horizontalAdvance(state_.status)+30;
        const QRectF pill(width()-16-pillWidth,16,pillWidth,20);
        QColor fill=state_.statusColor;fill.setAlpha(40);p.setPen(QPen(state_.statusColor,1));p.setBrush(fill);p.drawRoundedRect(pill,10,10);
        QColor dot=state_.statusColor;if(state_.live&&!calm)dot.setAlphaF(.45+.55*(0.5+0.5*std::sin(t*4)));
        p.setPen(Qt::NoPen);p.setBrush(dot);p.drawEllipse(QPointF(pill.left()+11,pill.center().y()),4,4);
        p.setPen(state_.statusColor);p.drawText(pill.adjusted(20,0,-8,0),Qt::AlignCenter,state_.status);
        p.setPen(line);p.drawLine(QPointF(16,50),QPointF(width()-16,50));
        // Tiles: miner on the left, network on the right.
        int y=Top+8;const double w=(width()-32-8)/2.0;
        for(int i=0;i<state_.rows.size();++i){
            const auto& row=state_.rows[i];const QRectF tile(16+(i%2)*(w+8),y+(i/2)*54,w,46);
            const auto& light=i==1?block_:peers_;const double lit=(i==1||i==3)&&light.moving()?1-motion::soft(light.at()):0;
            p.setPen(QPen(motion::between(line,QColor(i==1?"#ffd700":"#69efc5"),lit),1));
            p.setBrush(motion::between(QColor(13,58,66,120),QColor(i==1?"#3b2c0b":"#0f3f3c"),lit));p.drawRoundedRect(tile,8,8);
            if(lit>0)material::gleam(p,tile,8,QColor(i==1?"#ffcf5a":"#69efc5"),motion::part(light.at(),0,.7),.42);
            p.setFont(caption);p.setPen(dim);p.drawText(tile.adjusted(10,5,-8,-24),Qt::AlignLeft|Qt::AlignVCenter,row.label.toUpper());
            p.setFont(QFont("Segoe UI",12,QFont::DemiBold));const auto ink=row.accent.isValid()?row.accent:text;p.setPen(ink);
            if(values_.moving()&&i<before_.size()&&before_[i]!=row.value)motion::rollText(p,tile.adjusted(10,18,-8,-4),before_[i],row.value,values_.at()*length_/RollMs,ink);
            else p.drawText(tile.adjusted(10,18,-8,-4),Qt::AlignLeft|Qt::AlignVCenter,row.value);
        }
        y=Top+Tiles;
        // Speed over the last minute, with its scale: values on the left, seconds below.
        p.setFont(caption);p.setPen(dim);p.drawText(QRectF(16,y,250,14),Qt::AlignLeft|Qt::AlignVCenter,"SPEED · LAST 60 SECONDS");
        double top=0;for(double v:history_)top=std::max(top,v);
        double scale=top>0?std::pow(10,std::floor(std::log10(top))):1;  // a round top: 1, 2 or 5 times a power of ten
        for(double m:{1.0,2.0,5.0,10.0})if(top<=m*scale){scale*=m;break;}
        const QRectF chart(52,y+20,width()-68,70);
        p.setFont(QFont("Segoe UI",7));
        for(int i=0;i<=2;++i){const double yy=chart.bottom()-chart.height()*i/2.0;
            p.setPen(QPen(line,1,i?Qt::DashLine:Qt::SolidLine));p.drawLine(QPointF(chart.left(),yy),QPointF(chart.right(),yy));
            p.setPen(dim);p.drawText(QRectF(10,yy-7,38,14),Qt::AlignRight|Qt::AlignVCenter,top>0?axis(scale*i/2.0)+"/s":QString(i?"":"0"));}
        for(int i=0;i<=2;++i){const double xx=chart.left()+chart.width()*i/2.0;
            p.setPen(dim);p.drawText(QRectF(xx-30,chart.bottom()+4,60,12),Qt::AlignCenter,i==2?QStringLiteral("now"):QString("−%1 s").arg(60-30*i));}
        if(history_.size()>1&&top>0){
            QPainterPath curve;const double step=chart.width()/59.0;const double x0=chart.right()-step*(history_.size()-1);
            for(int i=0;i<history_.size();++i){const QPointF pt(x0+i*step,chart.bottom()-chart.height()*history_[i]/scale);if(i)curve.lineTo(pt);else curve.moveTo(pt);}
            QPainterPath area=curve;area.lineTo(chart.right(),chart.bottom());area.lineTo(x0,chart.bottom());area.closeSubpath();
            QLinearGradient under(chart.topLeft(),chart.bottomLeft());under.setColorAt(0,QColor(105,239,197,70));under.setColorAt(1,QColor(105,239,197,0));
            p.fillPath(area,under);p.setPen(QPen(QColor("#69efc5"),1.6));p.setBrush(Qt::NoBrush);p.drawPath(curve);
            p.setPen(Qt::NoPen);QColor end("#c8fff0");end.setAlphaF(.6+.4*std::sin(t*5));p.setBrush(end);p.drawEllipse(curve.currentPosition(),3,3);
        }else{p.setFont(body);p.setPen(QColor("#5f8a8e"));p.drawText(chart,Qt::AlignCenter,"Fills while Horizon runs");}
        y+=Chart;
        // One line per graphics card: its name, its ticket, its progress, its speed and its load.
        p.setPen(line);p.drawLine(QPointF(16,y-6),QPointF(width()-16,y-6));
        p.setFont(caption);p.setPen(dim);
        p.drawText(QRectF(16,y,200,16),Qt::AlignLeft|Qt::AlignVCenter,QString("GRAPHICS CARDS · %1").arg(state_.workers.size()));
        y+=WorkerHead;
        if(state_.workers.isEmpty()){p.setFont(body);p.setPen(QColor("#5f8a8e"));p.drawText(QRectF(16,y,width()-32,WorkerRow-10),Qt::AlignLeft|Qt::AlignVCenter,"No graphics card mining");}
        const auto ends=bars();
        for(int index=0;index<state_.workers.size();++index){const auto& worker=state_.workers[index];
            p.setFont(strong);p.setPen(text);
            p.drawText(QRectF(16,y,130,16),Qt::AlignLeft|Qt::AlignVCenter,QFontMetrics(strong).elidedText(worker.name,Qt::ElideRight,130));
            p.setFont(body);p.setPen(dim);
            QStringList facts{worker.ticket.isEmpty()?QStringLiteral("No ticket"):"Ticket "+worker.ticket};
            if(worker.rate>0)facts<<trayRate(worker.rate);
            if(worker.load>=0)facts<<QString("load %1 %").arg(worker.load);
            p.drawText(QRectF(width()-246,y,230,16),Qt::AlignRight|Qt::AlignVCenter,facts.join("  ·  "));
            const QRectF track(16,y+22,width()-108,6);p.setPen(Qt::NoPen);p.setBrush(QColor("#0d3a42"));p.drawRoundedRect(track,3,3);
            if(worker.progress>=0){QRectF used=track;used.setWidth(track.width()*ends[index]);
                if(values_.moving()&&turned_.value(index)&&values_.at()*length_<320){  // the ticket that ended
                    const double left=track.width()*from_[index]*motion::soft(values_.at()*length_/320);
                    used=track;used.setLeft(track.left()+left);used.setWidth(track.width()*from_[index]-left);}
                QLinearGradient g(used.topLeft(),used.topRight());g.setColorAt(0,QColor("#2bb3a0"));g.setColorAt(1,QColor("#69efc5"));
                p.setBrush(g);if(used.width()>0)p.drawRoundedRect(used,3,3);}
            p.setFont(strong);p.setPen(worker.progress>=0?text:dim);
            p.drawText(QRectF(width()-88,y+16,72,18),Qt::AlignRight|Qt::AlignVCenter,
                worker.progress<0?QStringLiteral("—"):QLocale(QLocale::English).toString(worker.progress*100,'f',1)+" %");
            y+=WorkerRow;
        }
    }
private:
    static constexpr int RollMs=380,LightMs=1100,FadeInMs=160,FadeOutMs=120;
    int tabHeight()const{return dashboard_?38:0;}
    void layoutCard(){
        if(dashboard_){
            dashboard_->setVisible(dashboardSelected_);
            const int height=dashboard_->sizeHint().height();
            dashboard_->setGeometry(12,tabHeight()+5,width()-24,height);
            if(dashboardSelected_){setFixedHeight(tabHeight()+height+17);return;}
        }
        setFixedHeight(tabHeight()+heightFor(state_));
    }
    void updatePulse(){
        if(isVisible()&&!dashboardSelected_&&!calmMotion())pulse_.start();
        else pulse_.stop();
    }
    QRect tiles()const{return {8,tabHeight()+Top,width()-16,Tiles};}
    QRect cards()const{return {8,tabHeight()+Top+Tiles+Chart+WorkerHead-4,width()-16,height()};}
    TrayCardState state_;QList<double> history_;QPixmap mark_;QElapsedTimer clock_;QTimer pulse_;
    bool known_{},shown_{};int length_{RollMs};QStringList before_;QList<double> from_;QList<bool> turned_;
    QWidget* dashboard_{};bool dashboardSelected_{};
    motion::Motion values_{this},block_{this,[this]{return tiles();}},peers_{this,[this]{return tiles();}},fade_{this};
};

inline QString HorizonTrayMenuStyle(){
    return "QMenu{background:#061b22;border:1px solid #256573;border-radius:8px;padding:6px;color:#e8fffb;font:13px 'Segoe UI';}"
           "QMenu::item{padding:7px 22px 7px 14px;border-radius:6px;}"
           "QMenu::item:selected{background:#0d4948;color:#ffffff;}"
           "QMenu::separator{height:1px;background:#17434d;margin:5px 8px;}";
}

// The hide button's own drawing: a small window with an arrow going down onto the bar by the clock.
// One short line, as on the three buttons of Windows beside it (Alex, 22 Dec 2026: "small letters, a lot of text").
inline QString hideTip(){return "Hide beside the clock";}

inline QIcon hideIcon(){
    QIcon icon;
    for(const auto& [mode,colour]:{std::pair{QIcon::Normal,QColor("#9fd6cf")},std::pair{QIcon::Active,QColor("#ffffff")}}){
        QPixmap pm(40,40);pm.fill(Qt::transparent);QPainter p(&pm);p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(colour,2.6,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(QRectF(6,4,28,20),4,4);p.drawLine(QPointF(6,10),QPointF(34,10));       // the window and its title bar
        p.drawLine(QPointF(20,14),QPointF(20,30));p.drawLine(QPointF(14,24),QPointF(20,30));p.drawLine(QPointF(26,24),QPointF(20,30));  // down
        QPen bar(QColor("#69efc5"),3.2,Qt::SolidLine,Qt::RoundCap);p.setPen(bar);p.drawLine(QPointF(8,35),QPointF(32,35));  // the taskbar
        p.end();icon.addPixmap(pm,mode);
    }
    return icon;
}

class HorizonTray final:public QObject{
public:
    using Sample=std::function<QJsonObject()>;
    HorizonTray(QWidget* window,Sample sample,QObject* parent=nullptr):QObject(parent),window_(window),sample_(std::move(sample)){
        // A pointer that only crosses the icon opens nothing: it must rest there, as on every other icon of Windows.
        dwell_.setSingleShot(true);dwell_.setInterval(DwellMs);QObject::connect(&dwell_,&QTimer::timeout,this,[this]{if(stillThere())showCard(spot_);});
        card_.onCardSize=[this]{
            if(!card_.isVisible())return;
            const auto* screen=QGuiApplication::screenAt(card_.geometry().center());
            if(!screen||!screen->availableGeometry().contains(card_.geometry())||
                !card_.geometry().contains(QCursor::pos()))placeCard(spot_);
        };
        button_=new QToolButton;button_->setObjectName("pgn-hide-to-tray");button_->setAutoRaise(true);button_->setFixedSize(34,30);
        button_->setIcon(hideIcon());button_->setIconSize(QSize(22,22));button_->setCursor(Qt::PointingHandCursor);
        button_->setAccessibleName("Hide beside the clock");button_->setFocusPolicy(Qt::StrongFocus);
        button_->setToolTip(hideTip());
        button_->setStyleSheet("QToolButton#pgn-hide-to-tray{border:1px solid #1d4f59;border-radius:7px;background:#08242b;}"
                               "QToolButton#pgn-hide-to-tray:hover{background:#0d4948;border-color:#69efc5;}"
                               "QToolButton#pgn-hide-to-tray:pressed{background:#0b3b3b;}"
                               "QToolTip{background:#061b22;color:#e8fffb;border:1px solid #256573;padding:5px 9px;font:14px 'Segoe UI';}");
        QObject::connect(button_,&QToolButton::clicked,this,[this]{hideToTray();});
        if(!QSystemTrayIcon::isSystemTrayAvailable()){button_->setEnabled(false);button_->setToolTip("No notification area on this desktop");return;}
        icon_=new QSystemTrayIcon(window->windowIcon().isNull()?QApplication::windowIcon():window->windowIcon(),this);
        icon_->setObjectName("pgn-tray-icon");card_.setMark(icon_->icon().pixmap(48,48));
        menu_=new QMenu;menu_->setObjectName("pgn-tray-menu");menu_->setStyleSheet(HorizonTrayMenuStyle());
        menu_->addAction("Open Horizon",this,[this]{restore();});
        menu_->addSeparator();
        menu_->addAction("Quit Horizon",this,[this]{restore();if(window_)window_->close();});
        QObject::connect(menu_,&QMenu::aboutToShow,this,[this]{dwell_.stop();card_.vanish();});
        icon_->setContextMenu(menu_);
        QObject::connect(icon_,&QSystemTrayIcon::activated,this,[this](QSystemTrayIcon::ActivationReason reason){
            if(reason==QSystemTrayIcon::Trigger||reason==QSystemTrayIcon::DoubleClick)restore();});
        icon_->show();
        // Windows reports the pointer on the icon itself: that alone opens the card. Elsewhere the icon's place is watched.
        listen();
        hover_.setInterval(150);QObject::connect(&hover_,&QTimer::timeout,this,[this]{watchPointer();});hover_.start();
        refresh_.setInterval(1000);QObject::connect(&refresh_,&QTimer::timeout,this,[this]{listen();card_.setState(trayCardState(sample_?sample_():QJsonObject{},railProgress()));});
        refresh_.start();
    }
    ~HorizonTray()override{if(icon_)stopTrayHover();delete menu_;}
    QToolButton* hideButton()const{return button_;}
    QSystemTrayIcon* icon()const{return icon_;}
    QMenu* menu()const{return menu_;}
    HorizonTrayCard* card(){return &card_;}
    void hideToTray(){
        // Explorer may have stopped since the button was created. Keep the window reachable.
        if(!icon_||!window_||!QSystemTrayIcon::isSystemTrayAvailable())return;
        icon_->show();window_->hide();
    }
    void restore(){if(!window_)return;window_->showNormal();window_->raise();window_->activateWindow();}
    void showCard(const QRect& anchor){
        spot_=anchor;
        card_.setState(trayCardState(sample_?sample_():QJsonObject{},railProgress()));
        placeCard(anchor);
        card_.appear();
    }
    void placeCard(const QRect& anchor){
        const auto* screen=QGuiApplication::screenAt(anchor.center());
        const QRect area=screen?screen->availableGeometry():QRect(0,0,1920,1080);
        QPoint at(anchor.center().x()-card_.width()/2,anchor.top()-card_.height()-8);
        if(at.y()<area.top())at.setY(anchor.bottom()+8);
        at.setX(qBound(area.left()+8,at.x(),area.right()-card_.width()-8));
        at.setY(qBound(area.top()+8,at.y(),area.bottom()-card_.height()-8));
        card_.move(at);
    }
    // The pointer is on the icon: once it has rested there, the card opens and stays while the pointer does.
    void pointerOnIcon(){
        if(menu_&&menu_->isVisible())return;
        const QPoint pointer=QCursor::pos();
        spot_=icon_?icon_->geometry():QRect();
        if(!spot_.contains(pointer))spot_=QRect(pointer-QPoint(20,20),QSize(40,40));  // among the hidden icons
        away_=0;if(card_.shown())return;
        if(card_.isVisible())card_.appear();else if(!dwell_.isActive())dwell_.start();
    }
    void watchPointer(){
        if(menu_&&menu_->isVisible()){dwell_.stop();card_.vanish();return;}
        const QPoint pointer=QCursor::pos();
#ifndef Q_OS_WIN
        const QRect anchor=icon_&&icon_->isVisible()?icon_->geometry():QRect();
        if(!anchor.isEmpty()&&anchor.adjusted(-2,-2,2,2).contains(pointer)){pointerOnIcon();return;}
#endif
        if(dwell_.isActive()&&!stillThere())dwell_.stop();
        if(!card_.shown())return;
        if(spot_.adjusted(-2,-2,2,2).contains(pointer)||card_.geometry().contains(pointer)){away_=0;return;}
        if(++away_>=3)card_.leave();
    }
    static constexpr int DwellMs=500;
private:
    bool stillThere()const{return spot_.adjusted(-2,-2,2,2).contains(QCursor::pos())&&(!icon_||trayPointerStillOnIcon());}
    void listen(){listenToTrayHover([this]{QMetaObject::invokeMethod(this,[this]{if(trayPointerStillOnIcon())pointerOnIcon();},Qt::QueuedConnection);});}
    double railProgress()const{
        const auto* rail=window_?window_->findChild<QWidget*>("pgn-ticket-progress-rail"):nullptr;
        bool ok=false;const double value=rail?rail->property("pgn_ticket_progress_fraction").toDouble(&ok):-1;
        return ok?value:-1;
    }
    QPointer<QWidget> window_;Sample sample_;QToolButton* button_{};QSystemTrayIcon* icon_{};QMenu* menu_{};
    HorizonTrayCard card_;QTimer hover_,refresh_,dwell_;QRect spot_;int away_{};
};

}
