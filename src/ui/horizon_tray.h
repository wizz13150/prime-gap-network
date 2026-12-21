#pragma once
// Horizon beside the clock (Alex, 21 Dec 2026, task 30): a fourth button at the right of the top bar puts the
// window away; the icon by the clock keeps Horizon alive, a live card on hover tells what the miner is doing,
// and a right click opens a short menu. The card follows the window's art direction and only reads values.
#include <QApplication>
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
#include <QSystemTrayIcon>
#include <QTimer>
#include <QToolButton>
#include <QWidget>
#include <cmath>
#include <QtMath>
#include <functional>

namespace pgn::ui {

struct TrayCardRow{QString label,value;QColor accent{};};
struct TrayCardState{QString status;QColor statusColor;bool live{};QString ticket,phase;double rate{};
    QList<TrayCardRow> rows;double progress{-1};QString message;};

inline QString trayRate(double value){
    if(value<=0)return QStringLiteral("—");
    const char* units[]={"/s","k/s","M/s","G/s"};int unit=0;
    while(value>=1000&&unit<3){value/=1000;++unit;}
    return QLocale(QLocale::English).toString(value,'f',value<10?2:value<100?1:0)+units[unit];
}

// Everything the card shows comes from the sample the flight recorder already reads.
// progress: the fraction the ticket rail of tab 01 shows, so both always say the same; else the frame's positions.
inline TrayCardState trayCardState(const QJsonObject& sample,double progress=-1){
    TrayCardState s;
    const auto control=sample.value("mining_control").toObject(),ticket=sample.value("ticket").toObject(),
        network=sample.value("network").toObject(),live=sample.value("live").toObject();
    const bool wanted=control.value("desired_on").toBool();
    s.phase=ticket.value("phase").toString();
    if(wanted&&!s.phase.isEmpty()&&s.phase.compare("Paused",Qt::CaseInsensitive)!=0){s.status="MINING";s.statusColor=QColor("#69efc5");s.live=true;}
    else if(wanted){s.status="STARTING";s.statusColor=QColor("#f0c060");s.live=true;}
    else{s.status="PAUSED";s.statusColor=QColor("#7fa9ad");}
    const auto number=ticket.value("ticket_number");
    s.ticket=number.isUndefined()||number.isNull()?QString():"#"+QLocale(QLocale::English).toString(number.toInteger());
    s.rate=ticket.value("average_rate").toDouble(ticket.value("speed_rate").toDouble());
    s.rows.append({"Speed",trayRate(s.rate),QColor("#69efc5")});
    const auto height=network.value("height");
    s.rows.append({"Chain height",height.isUndefined()?QStringLiteral("—"):QLocale(QLocale::English).toString(height.toInteger()),{}});
    const auto peers=network.value("peers");
    s.rows.append({"Peers",peers.isUndefined()?QStringLiteral("—"):QString::number(peers.toInt()),{}});
    int card=0;for(const auto& value:sample.value("hardware").toObject().value("devices").toArray())
        s.rows.append({QString("GPU %1 load").arg(card++),QString("%1 %").arg(qBound(0,value.toObject().value("utilization_percent").toInt(),100)),{}});
    if(progress<0){const double done=ticket.value("positions").toDouble(-1),total=ticket.value("positions_total").toDouble(0);
        if(done>=0&&total>0)progress=done/total;}
    s.progress=progress<0?-1:qBound(0.0,progress,1.0);
    s.message=live.value("miner_message").toString();
    return s;
}

// The card, version 2 (Alex 21 Dec 2026: « je ressens pas l'application »): the PGN mark, the ticket in large
// with a progress ring like a gauge, stat tiles, a live speed curve over the last minute, the miner's message.
class HorizonTrayCard final:public QWidget{
public:
    HorizonTrayCard():QWidget(nullptr,Qt::ToolTip|Qt::FramelessWindowHint|Qt::WindowStaysOnTopHint|Qt::WindowDoesNotAcceptFocus){
        setObjectName("pgn-tray-card");setAttribute(Qt::WA_TranslucentBackground);setAttribute(Qt::WA_ShowWithoutActivating);
        setFixedWidth(360);clock_.start();
        auto* pulse=new QTimer(this);pulse->setInterval(40);connect(pulse,&QTimer::timeout,this,[this]{if(isVisible())update();});pulse->start();
    }
    void setMark(const QPixmap& mark){mark_=mark;}
    void setState(const TrayCardState& state){
        state_=state;history_.append(state.rate);while(history_.size()>60)history_.removeFirst();
        setFixedHeight(heightFor(state));update();
    }
    const TrayCardState& state()const{return state_;}
    const QList<double>& history()const{return history_;}
protected:
    static int tilesHeight(const TrayCardState& s){return int((s.rows.size()+1)/2)*54;}
    static int heightFor(const TrayCardState& s){return 52+96+tilesHeight(s)+70+(s.message.isEmpty()?0:30)+10;}
    void paintEvent(QPaintEvent*)override{
        QPainter p(this);p.setRenderHint(QPainter::Antialiasing);p.setRenderHint(QPainter::SmoothPixmapTransform);
        const QRectF frame=QRectF(rect()).adjusted(1,1,-1,-1);
        QPainterPath path;path.addRoundedRect(frame,12,12);
        QLinearGradient back(frame.topLeft(),frame.bottomLeft());back.setColorAt(0,QColor("#0b2c33"));back.setColorAt(1,QColor("#051519"));
        p.fillPath(path,back);
        // A soft glow behind the ring, in the miner's colour.
        QRadialGradient glow(QPointF(width()-72,112),110);QColor halo=state_.statusColor;halo.setAlpha(state_.live?46:18);
        glow.setColorAt(0,halo);glow.setColorAt(1,QColor(0,0,0,0));p.fillPath(path,glow);
        p.setPen(QPen(QColor("#256573"),1));p.drawPath(path);
        const double t=clock_.elapsed()/1000.0;
        if(state_.live){const double x=frame.left()+std::fmod(t*140,frame.width()+80)-40;
            QLinearGradient band(x-50,0,x+50,0);band.setColorAt(0,QColor(105,239,197,0));band.setColorAt(.5,QColor(105,239,197,200));band.setColorAt(1,QColor(105,239,197,0));
            p.setPen(QPen(QBrush(band),2));p.drawLine(QPointF(frame.left()+12,frame.top()+1),QPointF(frame.right()-12,frame.top()+1));}
        // Header: mark, name, state pill.
        if(!mark_.isNull())p.drawPixmap(QRectF(16,14,24,24),mark_,mark_.rect());
        p.setPen(QColor("#e8fffb"));p.setFont(QFont("Segoe UI",11,QFont::DemiBold));
        p.drawText(QRectF(mark_.isNull()?16:48,12,170,28),Qt::AlignVCenter|Qt::AlignLeft,"PGN Horizon");
        QFont small("Segoe UI",8,QFont::Bold);p.setFont(small);
        const int pillWidth=QFontMetrics(small).horizontalAdvance(state_.status)+30;
        const QRectF pill(width()-16-pillWidth,16,pillWidth,20);
        QColor fill=state_.statusColor;fill.setAlpha(40);p.setPen(QPen(state_.statusColor,1));p.setBrush(fill);p.drawRoundedRect(pill,10,10);
        QColor dot=state_.statusColor;if(state_.live)dot.setAlphaF(.45+.55*(0.5+0.5*std::sin(t*4)));
        p.setPen(Qt::NoPen);p.setBrush(dot);p.drawEllipse(QPointF(pill.left()+11,pill.center().y()),4,4);
        p.setPen(state_.statusColor);p.drawText(pill.adjusted(20,0,-8,0),Qt::AlignCenter,state_.status);
        p.setPen(QColor("#17434d"));p.drawLine(QPointF(16,50),QPointF(width()-16,50));
        // Hero: the ticket in large, its phase, and the progress ring.
        p.setFont(QFont("Segoe UI",8,QFont::Bold));p.setPen(QColor("#7fa9ad"));p.drawText(QRectF(18,62,180,16),Qt::AlignLeft|Qt::AlignVCenter,"CURRENT TICKET");
        p.setFont(QFont("Segoe UI",24,QFont::DemiBold));p.setPen(QColor("#ffffff"));
        p.drawText(QRectF(16,78,220,40),Qt::AlignLeft|Qt::AlignVCenter,state_.ticket.isEmpty()?QStringLiteral("—"):state_.ticket);
        p.setFont(QFont("Segoe UI",9));p.setPen(QColor("#9fd6cf"));
        p.drawText(QRectF(18,118,220,20),Qt::AlignLeft|Qt::AlignVCenter,state_.phase.isEmpty()?QStringLiteral("Waiting for a ticket"):state_.phase);
        const QRectF ring(width()-118,58,84,84);
        p.setPen(QPen(QColor("#0d3a42"),8,Qt::SolidLine,Qt::RoundCap));p.setBrush(Qt::NoBrush);p.drawEllipse(ring);
        if(state_.progress>=0){
            QConicalGradient sweep(ring.center(),90);sweep.setColorAt(0,QColor("#69efc5"));sweep.setColorAt(1,QColor("#2bb3a0"));
            p.setPen(QPen(QBrush(sweep),8,Qt::SolidLine,Qt::RoundCap));p.drawArc(ring,90*16,-int(state_.progress*360*16));
            if(state_.live){const double a=(90-state_.progress*360)*M_PI/180;  // the head of the arc breathes
                const QPointF head(ring.center().x()+42*std::cos(a),ring.center().y()-42*std::sin(a));
                QColor h("#c8fff0");h.setAlphaF(.5+.5*std::sin(t*5));p.setPen(Qt::NoPen);p.setBrush(h);p.drawEllipse(head,5,5);}
        }
        p.setPen(QColor("#ffffff"));p.setFont(QFont("Segoe UI",13,QFont::DemiBold));
        p.drawText(ring.adjusted(0,-8,0,-8),Qt::AlignCenter,state_.progress<0?QStringLiteral("—"):QLocale(QLocale::English).toString(state_.progress*100,'f',state_.progress<0.1?1:0)+"%");
        p.setFont(QFont("Segoe UI",7,QFont::Bold));p.setPen(QColor("#7fa9ad"));p.drawText(ring.adjusted(0,22,0,22),Qt::AlignCenter,"PROGRESS");
        // Tiles, two by row, homogeneous with the cards of tab 01.
        int y=148;
        for(int i=0;i<state_.rows.size();++i){
            const auto& row=state_.rows[i];const double w=(width()-32-8)/2.0;
            const QRectF tile(16+(i%2)*(w+8),y+(i/2)*54,w,46);
            p.setPen(QPen(QColor("#17434d"),1));p.setBrush(QColor(13,58,66,120));p.drawRoundedRect(tile,8,8);
            p.setFont(QFont("Segoe UI",7,QFont::Bold));p.setPen(QColor("#7fa9ad"));p.drawText(tile.adjusted(10,5,-8,-24),Qt::AlignLeft|Qt::AlignVCenter,row.label.toUpper());
            p.setFont(QFont("Segoe UI",12,QFont::DemiBold));p.setPen(row.accent.isValid()?row.accent:QColor("#e8fffb"));
            p.drawText(tile.adjusted(10,18,-8,-4),Qt::AlignLeft|Qt::AlignVCenter,row.value);
        }
        y+=tilesHeight(state_);
        // Speed over the last minute: a live curve under a light fill.
        p.setFont(QFont("Segoe UI",7,QFont::Bold));p.setPen(QColor("#7fa9ad"));p.drawText(QRectF(18,y,200,14),Qt::AlignLeft|Qt::AlignVCenter,"SPEED · LAST MINUTE");
        const QRectF chart(16,y+18,width()-32,44);
        p.setPen(QPen(QColor("#17434d"),1,Qt::DashLine));p.drawLine(chart.bottomLeft(),chart.bottomRight());
        double top=0;for(double v:history_)top=std::max(top,v);
        if(history_.size()>1&&top>0){
            QPainterPath line,area;const double step=chart.width()/59.0;const double x0=chart.right()-step*(history_.size()-1);
            for(int i=0;i<history_.size();++i){const QPointF pt(x0+i*step,chart.bottom()-chart.height()*0.9*history_[i]/top);if(i)line.lineTo(pt);else line.moveTo(pt);}
            area=line;area.lineTo(chart.right(),chart.bottom());area.lineTo(x0,chart.bottom());area.closeSubpath();
            QLinearGradient under(chart.topLeft(),chart.bottomLeft());under.setColorAt(0,QColor(105,239,197,80));under.setColorAt(1,QColor(105,239,197,0));
            p.fillPath(area,under);p.setPen(QPen(QColor("#69efc5"),1.8));p.setBrush(Qt::NoBrush);p.drawPath(line);
            p.setPen(Qt::NoPen);QColor end("#c8fff0");end.setAlphaF(.6+.4*std::sin(t*5));p.setBrush(end);p.drawEllipse(line.currentPosition(),3.5,3.5);
        }else{p.setFont(QFont("Segoe UI",8));p.setPen(QColor("#5f8a8e"));p.drawText(chart,Qt::AlignCenter,"The curve fills while Horizon runs");}
        y+=70;
        if(!state_.message.isEmpty()){
            p.setPen(QColor("#17434d"));p.drawLine(QPointF(16,y),QPointF(width()-16,y));
            p.setFont(QFont("Segoe UI",8));p.setPen(QColor("#9fd6cf"));
            p.drawText(QRectF(16,y+6,width()-32,20),Qt::AlignVCenter|Qt::AlignLeft,QFontMetrics(p.font()).elidedText(state_.message,Qt::ElideRight,width()-32));
        }
    }
private:
    TrayCardState state_;QList<double> history_;QPixmap mark_;QElapsedTimer clock_;
};

inline QString HorizonTrayMenuStyle(){
    return "QMenu{background:#061b22;border:1px solid #256573;border-radius:8px;padding:6px;color:#e8fffb;font:13px 'Segoe UI';}"
           "QMenu::item{padding:7px 22px 7px 14px;border-radius:6px;}"
           "QMenu::item:selected{background:#0d4948;color:#ffffff;}"
           "QMenu::separator{height:1px;background:#17434d;margin:5px 8px;}";
}

class HorizonTray final:public QObject{
public:
    using Sample=std::function<QJsonObject()>;
    HorizonTray(QWidget* window,Sample sample,QObject* parent=nullptr):QObject(parent),window_(window),sample_(std::move(sample)){
        button_=new QToolButton;button_->setObjectName("pgn-hide-to-tray");button_->setAutoRaise(true);
        button_->setToolTip("Hide Horizon beside the clock — it keeps running");button_->setFixedSize(30,28);
        button_->setText(QString::fromUtf8("\xE2\xA4\x93"));  // ⤓ : down to the bar
        button_->setStyleSheet("QToolButton#pgn-hide-to-tray{color:#9fd6cf;font:16px 'Segoe UI Symbol';border:1px solid transparent;border-radius:6px;}"
                               "QToolButton#pgn-hide-to-tray:hover{background:#0d4948;border-color:#256573;color:#ffffff;}");
        QObject::connect(button_,&QToolButton::clicked,this,[this]{hideToTray();});
        if(!QSystemTrayIcon::isSystemTrayAvailable()){button_->setEnabled(false);button_->setToolTip("No notification area on this desktop");return;}
        icon_=new QSystemTrayIcon(window->windowIcon().isNull()?QApplication::windowIcon():window->windowIcon(),this);
        icon_->setObjectName("pgn-tray-icon");card_.setMark(icon_->icon().pixmap(48,48));
        menu_=new QMenu;menu_->setObjectName("pgn-tray-menu");menu_->setStyleSheet(HorizonTrayMenuStyle());
        menu_->addAction("Open Horizon",this,[this]{restore();});
        hideAction_=menu_->addAction("Hide beside the clock",this,[this]{hideToTray();});
        menu_->addSeparator();
        menu_->addAction("Quit Horizon",this,[this]{restore();if(window_)window_->close();});
        QObject::connect(menu_,&QMenu::aboutToShow,this,[this]{card_.hide();hideAction_->setEnabled(window_&&window_->isVisible());});
        icon_->setContextMenu(menu_);
        QObject::connect(icon_,&QSystemTrayIcon::activated,this,[this](QSystemTrayIcon::ActivationReason reason){
            if(reason==QSystemTrayIcon::Trigger||reason==QSystemTrayIcon::DoubleClick)restore();});
        icon_->show();
        // Windows gives no hover signal for this icon: the pointer is watched, lightly, while the icon is shown.
        hover_.setInterval(150);QObject::connect(&hover_,&QTimer::timeout,this,[this]{watchPointer();});hover_.start();
        refresh_.setInterval(1000);QObject::connect(&refresh_,&QTimer::timeout,this,[this]{card_.setState(trayCardState(sample_?sample_():QJsonObject{},railProgress()));});
        refresh_.start();
    }
    ~HorizonTray()override{delete menu_;}
    QToolButton* hideButton()const{return button_;}
    QSystemTrayIcon* icon()const{return icon_;}
    HorizonTrayCard* card(){return &card_;}
    void hideToTray(){if(icon_&&window_){icon_->show();window_->hide();}}
    void restore(){if(!window_)return;window_->showNormal();window_->raise();window_->activateWindow();}
    void showCard(const QRect& anchor){
        card_.setState(trayCardState(sample_?sample_():QJsonObject{},railProgress()));
        const auto* screen=QGuiApplication::screenAt(anchor.center());
        const QRect area=screen?screen->availableGeometry():QRect(0,0,1920,1080);
        QPoint at(anchor.center().x()-card_.width()/2,anchor.top()-card_.height()-8);
        if(at.y()<area.top())at.setY(anchor.bottom()+8);
        at.setX(qBound(area.left()+8,at.x(),area.right()-card_.width()-8));
        at.setY(qBound(area.top()+8,at.y(),area.bottom()-card_.height()-8));
        card_.move(at);card_.show();card_.raise();
    }
private:
    double railProgress()const{
        const auto* rail=window_?window_->findChild<QWidget*>("pgn-ticket-progress-rail"):nullptr;
        bool ok=false;const double value=rail?rail->property("pgn_ticket_progress_fraction").toDouble(&ok):-1;
        return ok?value:-1;
    }
    void watchPointer(){
        if(!icon_||!icon_->isVisible()||menu_->isVisible()){if(card_.isVisible())card_.hide();return;}
        const QRect anchor=icon_->geometry();if(anchor.isEmpty())return;
        const QPoint pointer=QCursor::pos();
        if(anchor.adjusted(-2,-2,2,2).contains(pointer)){away_=0;if(!card_.isVisible())showCard(anchor);return;}
        if(card_.isVisible()&&!card_.geometry().contains(pointer)&&++away_>=3)card_.hide();
    }
    QPointer<QWidget> window_;Sample sample_;QToolButton* button_{};QSystemTrayIcon* icon_{};QMenu* menu_{};QAction* hideAction_{};
    HorizonTrayCard card_;QTimer hover_,refresh_;int away_{};
};

}
