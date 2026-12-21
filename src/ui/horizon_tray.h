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
#include <functional>

namespace pgn::ui {

struct TrayCardRow{QString label,value;QColor accent{};};
struct TrayCardState{QString status;QColor statusColor;bool live{};QList<TrayCardRow> rows;double progress{-1};QString message;};

inline QString trayRate(double value){
    if(value<=0)return QStringLiteral("—");
    const char* units[]={"/s","k/s","M/s","G/s"};int unit=0;
    while(value>=1000&&unit<3){value/=1000;++unit;}
    return QLocale(QLocale::English).toString(value,'f',value<10?2:value<100?1:0)+units[unit];
}

// Everything the card shows comes from the sample the flight recorder already reads every few seconds.
// progress: the fraction the ticket rail of tab 01 shows, so both always say the same; else the frame's positions.
inline TrayCardState trayCardState(const QJsonObject& sample,double progress=-1){
    TrayCardState s;
    const auto control=sample.value("mining_control").toObject(),ticket=sample.value("ticket").toObject(),
        network=sample.value("network").toObject(),live=sample.value("live").toObject();
    const bool wanted=control.value("desired_on").toBool();
    const auto phase=ticket.value("phase").toString();
    if(wanted&&!phase.isEmpty()&&phase.compare("Paused",Qt::CaseInsensitive)!=0){s.status="MINING";s.statusColor=QColor("#69efc5");s.live=true;}
    else if(wanted){s.status="STARTING";s.statusColor=QColor("#f0c060");s.live=true;}
    else{s.status="PAUSED";s.statusColor=QColor("#7fa9ad");}
    const auto number=ticket.value("ticket_number");
    s.rows.append({"Ticket",number.isUndefined()||number.isNull()?QStringLiteral("—"):"#"+QLocale(QLocale::English).toString(number.toInteger()),{}});
    s.rows.append({"Phase",phase.isEmpty()?QStringLiteral("—"):phase,{}});
    const double rate=ticket.value("average_rate").toDouble(ticket.value("speed_rate").toDouble());
    s.rows.append({"Speed",trayRate(rate),QColor("#69efc5")});
    const auto height=network.value("height");
    s.rows.append({"Chain height",height.isUndefined()?QStringLiteral("—"):QLocale(QLocale::English).toString(height.toInteger()),{}});
    const auto peers=network.value("peers");
    s.rows.append({"Peers",peers.isUndefined()?QStringLiteral("—"):QString::number(peers.toInt()),{}});
    const auto state=network.value("status").toString();
    if(!state.isEmpty())s.rows.append({"Network",state,{}});
    if(progress<0){const double done=ticket.value("positions").toDouble(-1),total=ticket.value("positions_total").toDouble(0);
        if(done>=0&&total>0)progress=done/total;}
    s.progress=progress<0?-1:qBound(0.0,progress,1.0);
    int card=0;for(const auto& value:sample.value("hardware").toObject().value("devices").toArray())
        s.rows.append({QString("GPU %1 load").arg(card++),QString("%1 %").arg(qBound(0,value.toObject().value("utilization_percent").toInt(),100)),{}});
    s.message=live.value("miner_message").toString();
    return s;
}

class HorizonTrayCard final:public QWidget{
public:
    HorizonTrayCard():QWidget(nullptr,Qt::ToolTip|Qt::FramelessWindowHint|Qt::WindowStaysOnTopHint|Qt::WindowDoesNotAcceptFocus){
        setObjectName("pgn-tray-card");setAttribute(Qt::WA_TranslucentBackground);setAttribute(Qt::WA_ShowWithoutActivating);
        setFixedWidth(340);clock_.start();
        auto* pulse=new QTimer(this);pulse->setInterval(40);connect(pulse,&QTimer::timeout,this,[this]{if(isVisible())update();});pulse->start();
    }
    void setState(const TrayCardState& state){state_=state;setFixedHeight(heightFor(state));update();}
    const TrayCardState& state()const{return state_;}
protected:
    static int heightFor(const TrayCardState& s){return 62+int(s.rows.size())*22+(s.progress<0?0:36)+(s.message.isEmpty()?0:26)+12;}
    void paintEvent(QPaintEvent*)override{
        QPainter p(this);p.setRenderHint(QPainter::Antialiasing);
        const QRectF frame=QRectF(rect()).adjusted(1,1,-1,-1);
        QPainterPath path;path.addRoundedRect(frame,10,10);
        QLinearGradient back(frame.topLeft(),frame.bottomLeft());back.setColorAt(0,QColor("#0a2830"));back.setColorAt(1,QColor("#061b22"));
        p.fillPath(path,back);p.setPen(QPen(QColor("#256573"),1));p.drawPath(path);
        const double t=clock_.elapsed()/1000.0;
        // A light band runs along the top edge while the miner works.
        if(state_.live){const double x=frame.left()+std::fmod(t*120,frame.width()+80)-40;
            QLinearGradient band(x-40,0,x+40,0);band.setColorAt(0,QColor(105,239,197,0));band.setColorAt(.5,QColor(105,239,197,170));band.setColorAt(1,QColor(105,239,197,0));
            p.setPen(QPen(QBrush(band),2));p.drawLine(QPointF(frame.left()+10,frame.top()+1),QPointF(frame.right()-10,frame.top()+1));}
        p.setPen(QColor("#e8fffb"));p.setFont(QFont("Segoe UI",11,QFont::DemiBold));
        p.drawText(QRectF(16,12,180,24),Qt::AlignVCenter|Qt::AlignLeft,"PGN Horizon");
        // Status pill with a breathing dot.
        QFont small("Segoe UI",8,QFont::Bold);p.setFont(small);
        const int pillWidth=QFontMetrics(small).horizontalAdvance(state_.status)+30;
        const QRectF pill(width()-16-pillWidth,14,pillWidth,20);
        QColor fill=state_.statusColor;fill.setAlpha(40);p.setPen(QPen(state_.statusColor,1));p.setBrush(fill);p.drawRoundedRect(pill,10,10);
        QColor dot=state_.statusColor;if(state_.live)dot.setAlphaF(.45+.55*(0.5+0.5*std::sin(t*4)));
        p.setPen(Qt::NoPen);p.setBrush(dot);p.drawEllipse(QPointF(pill.left()+11,pill.center().y()),4,4);
        p.setPen(state_.statusColor);p.drawText(pill.adjusted(20,0,-8,0),Qt::AlignCenter,state_.status);
        p.setPen(QColor("#17434d"));p.drawLine(QPointF(16,46),QPointF(width()-16,46));
        int y=54;const QFont label("Segoe UI",9),value("Segoe UI",9,QFont::DemiBold);
        for(const auto& row:state_.rows){
            p.setFont(label);p.setPen(QColor("#7fa9ad"));p.drawText(QRectF(16,y,120,20),Qt::AlignVCenter|Qt::AlignLeft,row.label);
            p.setFont(value);p.setPen(row.accent.isValid()?row.accent:QColor("#e8fffb"));
            p.drawText(QRectF(130,y,width()-146,20),Qt::AlignVCenter|Qt::AlignRight,QFontMetrics(value).elidedText(row.value,Qt::ElideRight,width()-146));
            y+=22;
        }
        if(state_.progress>=0){
            // Ticket progress, the same fraction as the ticket rail of tab 01.
            y+=6;p.setFont(label);p.setPen(QColor("#7fa9ad"));p.drawText(QRectF(16,y,110,14),Qt::AlignVCenter|Qt::AlignLeft,"Ticket progress");
            p.setFont(value);p.setPen(QColor("#e8fffb"));
            p.drawText(QRectF(width()-90,y,74,14),Qt::AlignVCenter|Qt::AlignRight,QLocale(QLocale::English).toString(state_.progress*100,'f',1)+" %");
            const QRectF track(16,y+19,width()-32,8);p.setPen(Qt::NoPen);p.setBrush(QColor("#0d3a42"));p.drawRoundedRect(track,4,4);
            QRectF used=track;used.setWidth(track.width()*state_.progress);
            QLinearGradient g(used.topLeft(),used.topRight());g.setColorAt(0,QColor("#2bb3a0"));g.setColorAt(1,QColor("#69efc5"));
            p.setBrush(g);if(used.width()>0)p.drawRoundedRect(used,4,4);
            if(state_.live&&used.width()>12){const double x=used.left()+std::fmod(t*90,used.width()+30)-15;
                QLinearGradient shine(x-15,0,x+15,0);shine.setColorAt(0,QColor(255,255,255,0));shine.setColorAt(.5,QColor(255,255,255,110));shine.setColorAt(1,QColor(255,255,255,0));
                p.setBrush(shine);p.save();p.setClipRect(used);p.drawRoundedRect(used,4,4);p.restore();}
            y+=36;
        }
        if(!state_.message.isEmpty()){
            p.setFont(QFont("Segoe UI",8));p.setPen(QColor("#9fd6cf"));
            p.drawText(QRectF(16,y+4,width()-32,18),Qt::AlignVCenter|Qt::AlignLeft,QFontMetrics(p.font()).elidedText(state_.message,Qt::ElideRight,width()-32));
        }
    }
private:
    TrayCardState state_;QElapsedTimer clock_;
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
        icon_->setObjectName("pgn-tray-icon");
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
        refresh_.setInterval(1000);QObject::connect(&refresh_,&QTimer::timeout,this,[this]{if(card_.isVisible())card_.setState(trayCardState(sample_?sample_():QJsonObject{},railProgress()));});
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
