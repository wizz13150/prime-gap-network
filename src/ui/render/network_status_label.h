#pragma once
#include "ui/motion_paint.h"
#include <QDateTime>
#include <QEvent>
#include <QHideEvent>
#include <QLabel>
#include <QPainter>
#include <QShowEvent>
#include <QTimer>
#include <algorithm>
#include <cmath>
#include <functional>

namespace pgn::ui {
// The network line of the footer. The activity mark occupies fixed pixels; changing it never changes text metrics,
// the baseline or the footer's size hint.
// With a chain height (Alex, 24 Dec 2026, model 1B, drawn again on the 25th for its real size) the number is a piece of
// the chain: links held together by rings, the last block this node verified in full light, the older ones going away
// into the dark. At its right the next block takes shape: its outline closes as the time since the last block goes by,
// ten minutes for the whole turn, and that time is written in it.
// Announced, it turns blue. Verified, its outline runs around it, the ring catches it, gold crosses it, the chain moves
// by one place and the light goes down the links. Far behind (13A), the numbers roll from one reading to the next.
class NetworkStatusLabel final:public QLabel {
public:
    explicit NetworkStatusLabel(const QString& text,QWidget* parent=nullptr):QLabel(text,parent),clock_(this),age_(this){
        setContentsMargins(18,0,0,0);setAlignment(Qt::AlignLeft|Qt::AlignVCenter);
        clock_.setInterval(40);connect(&clock_,&QTimer::timeout,this,[this]{update(QRect(0,0,18,height()));});
        age_.setInterval(5000);connect(&age_,&QTimer::timeout,this,[this]{if(!move_.moving())update(place(shown()).adjusted(-2,-2,2,2).toAlignedRect());});
    }
    void setBusy(bool busy){if(busy==busy_)return;busy_=busy;turn();update();}

    // `height` is "976", or "976 / 977" while a later block is announced; empty when no height is known.
    // `tipTime` is the time written in the last verified block, 0 when it is not known.
    // text() stays the full sentence: the captures, the diagnostics and the screen readers read it.
    void setHead(const QString& height,const QString& state,qint64 tipTime=0)
    {
        const Head next{height.section('/',0,0).trimmed().toLongLong(),height.section('/',1).trimmed().toLongLong(),state};
        setText(height.isEmpty()?QString("GOLD TESTNET · %1").arg(state):QString("GOLD TESTNET · CHAIN HEIGHT %1 · %2").arg(height,state));
        // A block dated later than this computer's clock counts from the moment it was seen.
        if(tipTime!=tipTime_){tipTime_=tipTime;since_=qMin(tipTime,QDateTime::currentSecsSinceEpoch());turn();update();}
        if(next==now_)return;
        const bool first=!now_.verified;
        before_=std::exchange(now_,next);drawnBefore_=drawn_;turn();
        if(onHead)onHead(now_.verified,now_.announced,now_.state==QStringLiteral("UP TO DATE"));
        if(first||!now_.verified){move_.finish();turn();update();return;}
        // The next block is verified: the chain moves on by one link. After several, the numbers roll: a ring holds two
        // blocks that follow each other, nothing else.
        if(now_.verified==before_.verified+1&&now_.verified>=before_.announced)change_=Change::Advance;
        else if(now_.verified!=before_.verified)change_=Change::Roll;
        else change_=Change::State;
        move_.play(length(),QEasingCurve::Linear);
        update();
    }
    std::function<void(qint64 verified,qint64 announced,bool upToDate)> onHead;
    motion::Motion& motion(){return move_;}
    static constexpr int AdvanceMs=2100;
    // The time since the last block, as short as the place allows.
    static QString age(qint64 seconds)
    {
        if(seconds<60)return QStringLiteral("now");
        if(seconds<3600)return QStringLiteral("%1 min").arg(seconds/60);
        return seconds<86400?QStringLiteral("%1 h").arg(seconds/3600):QStringLiteral("%1 d").arg(seconds/86400);
    }

protected:
    void showEvent(QShowEvent* event)override{QLabel::showEvent(event);turn();}
    void hideEvent(QHideEvent* event)override{QLabel::hideEvent(event);clock_.stop();age_.stop();}
    void paintEvent(QPaintEvent* event)override
    {
        QColor color=palette().color(QPalette::WindowText);
        if(now_.verified){
            QPainter p(this);p.setRenderHint(QPainter::Antialiasing);p.setFont(font());
            color=drawHead(p);
        }else QLabel::paintEvent(event);
        QPainter painter(this);painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(QPen(color,1.3));
        painter.translate(9,height()/2.);
        if(!busy_){
            // The light that goes down the chain ends here.
            const auto wave=change_==Change::Advance?motion::soft(motion::part(move_.at(),1500./AdvanceMs,1)):1.;
            motion::drawGlow(painter,{},9,color,.35+.5*motion::bump(wave,0,1));
            painter.setPen(Qt::NoPen);painter.setBrush(color);painter.drawEllipse(QPointF{},2.6,2.6);
            if(wave>0&&wave<1){painter.setPen(QPen(motion::faded(color,.8*(1-wave)),1.3));painter.setBrush(Qt::NoBrush);painter.drawEllipse(QPointF{},2.6+wave*6.2,2.6+wave*6.2);}
            return;
        }
        painter.rotate((QDateTime::currentMSecsSinceEpoch()%1200)*.3);
        for(int i=0;i<2;++i){painter.drawArc(QRectF(-5,-5,10,10),35*16,130*16);painter.setBrush(color);painter.drawPolygon(QPolygonF{{-5.1,-1.3},{-5.2,1.8},{-2.4,.4}});painter.rotate(180);}
    }

private:
    static constexpr qreal Gap=16,Corner=6,Spacing=600; // Gold wants one block every ten minutes.
    enum class Change{State,Roll,Advance};
    struct Head{qint64 verified{},announced{};QString state;bool operator==(const Head&)const=default;};
    // How one link looks. solid: 0 only announced, 1 verified. top: 1 for the last block this node verified.
    struct Link{QString from,to;qreal roll=1,solid=1,top=0,hot=0,edge=1,seen=1,sweep=-1;};

    // Without an answer from the node the height is only the last one it gave: the links stay, their light does not.
    static bool answers(const Head& head){return head.state!=QStringLiteral("CONNECTION UNAVAILABLE")&&head.state!=QStringLiteral("CONNECTING");}
    int length()const{return change_==Change::Advance?AdvanceMs:change_==Change::Roll?480:360;}
    void turn()
    {
        if(busy_&&isVisible()&&!calmMotion())clock_.start();else clock_.stop();
        if(tipTime_&&now_.verified&&answers(now_)&&isVisible()){if(!age_.isActive())age_.start();}else age_.stop();
    }
    static QString prefix(){return QStringLiteral("GOLD TESTNET · CHAIN HEIGHT ");}
    qreal block()const{return qMax(50.,QFontMetricsF(font()).horizontalAdvance(QString::number(qMax(now_.verified,now_.announced)))+20);}
    qreal chainLeft()const{return textRect().left()+QFontMetricsF(font()).horizontalAdvance(prefix())+4;}
    // Verified links on screen: three, or two in a narrow window. The next block stands after them.
    int shown()const
    {
        const auto words=QFontMetricsF(font()).horizontalAdvance(QStringLiteral(" · CONNECTION UNAVAILABLE"));
        return chainLeft()+4*(block()+Gap)+words<=width()?3:2;
    }
    QRectF place(qreal slot)const
    {
        const qreal tall=qMin(24.,height()-2.);
        return{chainLeft()+slot*(block()+Gap),height()/2.-tall/2,block(),tall};
    }
    // Where a plain QLabel writes: inside its margins and its style sheet's padding, half an x further because it is framed.
    QRectF textRect()const{return QRectF(contentsRect()).adjusted(frameWidth()?fontMetrics().horizontalAdvance('x')/2:0,0,0,0);}
    QRect movingArea()const
    {
        const QFontMetricsF metrics(font());
        const auto words=qMax(metrics.horizontalAdvance(now_.state),metrics.horizontalAdvance(before_.state));
        return QRectF(0,0,place(shown()).right()+metrics.horizontalAdvance(QStringLiteral("0 · "))+words+4,height()).toAlignedRect();
    }

    // The part of a link's outline that is closed. It starts where the ring holds it and runs both ways to the far side.
    static void drawTurn(QPainter& p,const QRectF& box,qreal part,const QColor& color,qreal width)
    {
        if(part<=0)return;
        const qreal d=2*Corner,middle=box.center().y();
        for(const int side:{-1,1}){
            QPainterPath path(QPointF(box.left(),middle));
            const auto y=side<0?box.top():box.bottom();
            path.arcTo(QRectF(box.left(),side<0?y:y-d,d,d),180,side<0?-90:90);
            path.arcTo(QRectF(box.right()-d,side<0?y:y-d,d,d),side<0?90:270,side<0?-90:90);
            path.lineTo(box.right(),middle);
            const qreal all=path.length()/width;
            QPen pen(color,width,Qt::CustomDashLine,Qt::FlatCap);
            pen.setDashPattern({qMax(.001,part*all),2*all+1});
            p.setPen(pen);p.setBrush(Qt::NoBrush);p.drawPath(path);
        }
    }
    void drawLink(QPainter& p,qreal slot,const Link& one)const
    {
        using namespace motion;
        static const QColor mint("#69efc5"),blue("#8dccff"),gold("#ffd700"),older("#2c6f78"),quiet("#8fb9bb"),white("#f2fffb");
        if(one.seen<=0||(one.from.isEmpty()&&one.to.isEmpty()))return; // no block before block 0
        const auto box=place(slot);const QPointF middle=box.center();
        p.save();
        // The footer's own ground first: a link that goes into the dark still hides the ring behind it.
        if(one.solid>0){p.setPen(Qt::NoPen);p.setBrush(faded(QColor("#071820"),qMin(1.,one.solid*one.seen*4)));p.drawRoundedRect(box,Corner,Corner);}
        p.setOpacity(p.opacity()*one.seen);
        // From mint to gold through pale light, not through lime.
        const auto golden=[&](const QColor& from,qreal u){const QColor pale("#f4f3c4");return between(between(from,pale,u),between(pale,gold,u),u);};
        const auto rim=golden(between(older,mint,one.top),one.hot);
        // The light the last block gives around it.
        const qreal light=one.solid*(.30*one.top+.55*one.hot);
        if(light>0){
            p.save();p.translate(middle);p.scale(1,.62);
            drawGlow(p,{},box.width()*.8,golden(mint,one.hot),light);
            p.restore();
        }
        // Dark glass: lit from above, a hairline of light under the upper edge.
        if(one.solid>0){
            QLinearGradient glass(box.topLeft(),box.bottomLeft());
            glass.setColorAt(0,between(QColor("#0f323a"),between(QColor("#17605c"),QColor("#5a4d10"),one.hot),qMax(one.top,one.hot)));
            glass.setColorAt(.52,between(QColor("#0a242c"),between(QColor("#0d3d41"),QColor("#332d0c"),one.hot),qMax(one.top,one.hot)));
            glass.setColorAt(1,QColor("#061a21"));
            p.save();p.setOpacity(p.opacity()*one.solid);p.setPen(Qt::NoPen);p.setBrush(glass);p.drawRoundedRect(box,Corner,Corner);
            p.setPen(QPen(faded(white,.10+.16*one.top),1));p.drawLine(QPointF(box.left()+Corner,box.top()+1.6),QPointF(box.right()-Corner,box.top()+1.6));
            p.restore();
        }else{p.setPen(Qt::NoPen);p.setBrush(faded(blue,.07));p.drawRoundedRect(box,Corner,Corner);}
        if(one.sweep>=0&&one.sweep<=1){
            QPainterPath inside;inside.addRoundedRect(box,Corner,Corner);
            const qreal at=between(box.left()-18,box.right()+18,one.sweep);
            QLinearGradient band(at-16,0,at+16,8);
            band.setColorAt(0,faded(gold,0));band.setColorAt(.5,faded(QColor("#fff3b0"),.75));band.setColorAt(1,faded(gold,0));
            p.save();p.setClipPath(inside,Qt::IntersectClip);p.fillRect(box,band);p.restore();
        }
        if(one.edge<1){QPen pen(faded(blue,.55*(1-one.edge)),1.2);p.setPen(pen);p.setBrush(Qt::NoBrush);p.drawRoundedRect(box,Corner,Corner);}
        drawTurn(p,box,one.edge,between(blue,rim,one.solid),1.3+.5*one.top+.5*one.hot);
        const auto ink=between(between(blue,between(quiet,white,one.top),one.solid),QColor("#ffe45c"),one.hot*.9);
        QFont strong=font();if(one.top>.5)strong.setBold(true);
        p.setFont(strong);const auto wide=QFontMetricsF(strong).horizontalAdvance(one.to);
        rollText(p,{middle.x()-wide/2,box.top(),wide,box.height()},one.from,one.to,one.roll,ink);
        p.restore();
    }
    // The ring between the link at `slot`-1 and the one at `slot`: it goes behind the first and over the second.
    // closed: 0 not there yet, 1 closed; a little more while it snaps.
    void drawRing(QPainter& p,qreal slot,qreal closed,qreal lit,const QColor& flash,qreal seen)const
    {
        using namespace motion;
        if(closed<=0||seen<=0)return;
        const auto right=place(slot);
        const QPointF middle(right.left()-Gap/2+(1-qMin(closed,1.))*8,right.center().y());
        const QRectF ring(middle.x()-Gap/2-5,middle.y()-4.5*closed,Gap+10,9*closed);
        const auto metal=between(between(QColor("#3a7f82"),QColor("#69efc5"),lit),flash,flash.alphaF()>0?lit:0);
        p.save();p.setOpacity(p.opacity()*seen*qMin(1.,closed));p.setBrush(Qt::NoBrush);
        p.setPen(QPen(QColor("#04141a"),4.4));p.drawRoundedRect(ring,4.5*closed,4.5*closed);
        QLinearGradient steel(ring.topLeft(),ring.bottomLeft());steel.setColorAt(0,between(metal,QColor("#ffffff"),.35));steel.setColorAt(.5,metal);steel.setColorAt(1,metal.darker(165));
        p.setPen(QPen(QBrush(steel),2));p.drawRoundedRect(ring,4.5*closed,4.5*closed);
        p.restore();
    }
    // The next block takes shape: the time since the last one, and its share of ten minutes on the outline.
    void drawNext(QPainter& p,qreal slot,qreal seen,qreal awake=1)const
    {
        using namespace motion;
        if(seen<=0)return;
        const auto box=place(slot);const QColor mint("#69efc5");
        const auto since=tipTime_?qMax<qint64>(0,QDateTime::currentSecsSinceEpoch()-since_):-1;
        p.save();p.setOpacity(p.opacity()*seen);
        QLinearGradient hollow(box.topLeft(),box.bottomLeft());hollow.setColorAt(0,QColor(3,14,19,170));hollow.setColorAt(1,QColor(12,42,49,120));
        p.setPen(QPen(QColor(44,111,120,120),1));p.setBrush(hollow);p.drawRoundedRect(box,Corner,Corner);
        if(since>=0&&awake>0){
            p.setOpacity(p.opacity()*awake);
            const qreal part=qMin(1.,since/Spacing);
            drawTurn(p,box,part,faded(mint,.62),1.3);
            QFont small=font();small.setPixelSize(qMax(9,QFontInfo(font()).pixelSize()-1));
            p.setFont(small);p.setPen(QColor("#8fb9bb"));p.drawText(box,Qt::AlignCenter,age(since));
        }
        p.restore();
    }

    QColor drawHead(QPainter& p)
    {
        using namespace motion;
        const QColor none(0,0,0,0),gold("#ffd700");
        const bool moving=move_.moving();
        const qreal at=move_.at(),ms=at*length();
        const auto own=palette().color(QPalette::WindowText),color=moving&&drawnBefore_.isValid()?between(drawnBefore_,own,part(ms,0,300)):own;
        const auto text=textRect();
        constexpr auto flags=Qt::AlignLeft|Qt::AlignVCenter;
        p.setPen(color);p.drawText(text,flags,prefix());

        const int count=shown();
        const auto name=[](qint64 height){return height>=0?QString::number(height):QString();};
        const bool ahead=now_.announced>now_.verified,wasAhead=before_.announced>before_.verified;
        const auto far=[count](qreal slot){return std::clamp(1-.30*(count-1-slot),0.,1.);}; // older blocks go into the dark
        p.save();
        p.setClipRect(QRectF(place(0).left()-8,0,place(count).right()-place(0).left()+22,height()),Qt::IntersectClip);
        if(moving&&change_==Change::Advance){
            const qreal come=eased(enter(),part(ms,120,360)),turn=eased(standard(),part(ms,160,620));
            const qreal snap=part(ms,520,800),ring=snap<=0?0.:snap>=1?1.:1+std::pow(2.,-9*snap)*std::sin((snap*9-.75)*2.0944)*1.1;
            const qreal hot=ms<620?soft(part(ms,240,620)):1-soft(part(ms,1000,1900));
            const qreal s=eased(bezier({.45,0},{.12,1}),part(ms,860,1420));
            const auto top=now_.verified,last=before_.verified;
            // The light leaves the new block and goes down the links, one after the other.
            const auto lit=[&](qreal slot){return .9*bump(ms,1240+(count-slot)*130.,1240+(count-slot)*130.+330);};
            for(int i=0;i<count;++i){
                const qreal slot=i-s,edge=i?1.:1-s;
                if(i&&top-count+i>0)drawRing(p,slot,1,lit(slot),none,far(slot)*std::clamp(slot*1.6,0.,1.));
                // One block: the same numbers move by one place. Several: they roll to the new ones on their way.
                drawLink(p,slot,{name(last-count+1+i),name(top-count+i),part(ms,860,1420),1,i==count-1?1-soft(part(ms,700,1300)):0,0,1,far(slot)*edge});
            }
            drawRing(p,count-s,ring,ms<1300?hot:lit(count-s),gold,1);
            drawGlow(p,{place(count-s).left()-Gap/2,height()/2.},15,gold,.9*bump(ms,560,900));
            const qreal seen=wasAhead?1.:come;
            Link born{name(wasAhead?before_.announced:top),name(top),part(ms,0,300),soft(part(ms,300,640)),soft(part(ms,300,700)),hot,turn,seen,part(ms,640,1120)};
            if(born.sweep<=0||born.sweep>=1)born.sweep=-1;
            if(!wasAhead)drawNext(p,count-s,1-part(ms,0,140));
            drawLink(p,count-s,born);
            const qreal comes=soft(part(ms,1180,1560));
            if(ahead)drawLink(p,count+1-s,{{},name(now_.announced),1,0,0,0,0,comes});else drawNext(p,count+1-s,comes);
        }else{
            const qreal roll=moving&&change_==Change::Roll?at:1.;
            const qreal is=answers(now_),was=answers(before_),awake=moving?between(was,is,at):is;
            for(int i=0;i<count;++i){
                const int back=count-1-i;
                if(i&&now_.verified>back)drawRing(p,i,1,0,none,far(i));
                drawLink(p,i,{name(before_.verified-back),name(now_.verified-back),roll,1,back?0.:awake,0,1,far(i)});
            }
            if(ahead){
                const qreal seen=moving&&!wasAhead?eased(enter(),part(ms,120,360)):1.;
                drawNext(p,count,moving&&!wasAhead?1-part(ms,0,140):0.,awake);
                drawLink(p,count,{name(wasAhead?before_.announced:now_.announced),name(now_.announced),moving?at:1.,0,0,0,0,seen});
            }else drawNext(p,count,moving&&wasAhead?at:1.,awake);
        }
        p.restore();p.setFont(font());
        const QFontMetricsF metrics(p.font());
        const QRectF rest(place(count).right()+metrics.horizontalAdvance('0'),text.top(),text.right(),text.height());
        p.setPen(color);p.drawText(rest,flags,QStringLiteral(" · "));
        swapText(p,rest.translated(metrics.horizontalAdvance(QStringLiteral(" · ")),0),flags,before_.state,now_.state,moving?part(ms,change_==Change::Advance?100:0,change_==Change::Advance?420:260):1.,drawnBefore_,color);
        return drawn_=color;
    }

    QTimer clock_,age_;bool busy_{};qint64 tipTime_{},since_{};
    Head now_,before_;QColor drawn_,drawnBefore_;Change change_{Change::State};
    motion::Motion move_{this,[this]{return movingArea();}};
};

// The share of the chain this node has verified, as a thin line on the top edge of the footer (model 13A). It is there
// only while the node is at least two blocks behind; the line closes and goes away once it has caught up.
class ChainCatchUpLine final:public QWidget {
public:
    ChainCatchUpLine(QWidget* footer,NetworkStatusLabel* label):QWidget(footer)
    {
        setObjectName("pgn-chain-catch-up");
        setAttribute(Qt::WA_TransparentForMouseEvents);setAttribute(Qt::WA_NoSystemBackground);
        footer->installEventFilter(this);place();hide();
        move_.onDone=[this]{if(ending_){ending_=false;hide();}};
        label->onHead=[this](qint64 verified,qint64 announced,bool upToDate){show(verified,announced,upToDate);};
    }
    qreal share()const{return to_;}
    motion::Motion& motion(){return move_;}

protected:
    bool eventFilter(QObject*,QEvent* event)override{if(event->type()==QEvent::Resize)place();return false;}
    void paintEvent(QPaintEvent*)override
    {
        using namespace motion;
        static const QColor mint("#69efc5"),blue("#8dccff");
        const qreal ms=move_.at()*(ending_?EndMs:StepMs);
        const auto color=ending_?faded(between(blue,mint,part(ms,StepMs,770)),1-part(ms,900,EndMs)):blue;
        const qreal end=width()*between(from_,to_,eased(standard(),part(ms,0,StepMs)));
        QPainter p(this);p.setRenderHint(QPainter::Antialiasing);
        p.fillRect(QRectF(0,0,end,2.5),color);
        if(!ending_)drawGlow(p,{end,1.2},10,blue,.8);
    }

private:
    static constexpr int StepMs=420,EndMs=1200;
    void place(){if(auto* footer=parentWidget())setGeometry(0,0,footer->width(),5);}
    void show(qint64 verified,qint64 announced,bool upToDate)
    {
        if(announced>=verified+(isHidden()||ending_?2:1)&&verified>0){
            const qreal share=qreal(verified)/qreal(announced);
            const bool first=isHidden()||ending_;
            from_=first?share:to_;to_=share;ending_=false;
            setVisible(true);raise();
            if(first)move_.finish();else move_.play(StepMs,QEasingCurve::Linear);
            update();
        }else if(upToDate&&!isHidden()){
            if(ending_)return;
            from_=to_;to_=1;ending_=true;move_.play(EndMs,QEasingCurve::Linear);
        }else if(!upToDate){ending_=false;move_.finish();hide();}  // no reading of the network's height: no share to show
    }
    qreal from_{},to_{};bool ending_{};
    motion::Motion move_{this};
};
}
