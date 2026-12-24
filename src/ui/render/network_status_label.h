#pragma once
#include "ui/motion_paint.h"
#include <QDateTime>
#include <QEvent>
#include <QHideEvent>
#include <QLabel>
#include <QPainter>
#include <QShowEvent>
#include <QTimer>
#include <functional>

namespace pgn::ui {
// The network line of the footer. The activity mark occupies fixed pixels; changing it never changes text metrics,
// the baseline or the footer's size hint.
// With a chain height (Alex, 24 Dec 2026, model 1B) the number is a piece of the chain: the block before, the last one
// this node verified, and at their right the one that is only announced, dotted and blue. Verified, that one closes,
// turns gold, and the chain moves by one place. The places never change width; the next one stays drawn, empty.
// Far behind (13A), the numbers roll from one reading to the next instead of sliding.
class NetworkStatusLabel final:public QLabel {
public:
    explicit NetworkStatusLabel(const QString& text,QWidget* parent=nullptr):QLabel(text,parent),clock_(this){
        setContentsMargins(18,0,0,0);setAlignment(Qt::AlignLeft|Qt::AlignVCenter);
        clock_.setInterval(40);connect(&clock_,&QTimer::timeout,this,[this]{update(QRect(0,0,18,height()));});
    }
    void setBusy(bool busy){if(busy==busy_)return;busy_=busy;turn();update();}

    // `height` is "976", or "976 / 977" while a later block is announced; empty when no height is known.
    // text() stays the full sentence: the captures, the diagnostics and the screen readers read it.
    void setHead(const QString& height,const QString& state)
    {
        const Head next{height.section('/',0,0).trimmed().toLongLong(),height.section('/',1).trimmed().toLongLong(),state};
        setText(height.isEmpty()?QString("GOLD TESTNET · %1").arg(state):QString("GOLD TESTNET · CHAIN HEIGHT %1 · %2").arg(height,state));
        if(next==now_)return;
        const bool first=!now_.verified;
        before_=std::exchange(now_,next);drawnBefore_=drawn_;
        if(onHead)onHead(now_.verified,now_.announced,now_.state==QStringLiteral("UP TO DATE"));
        if(first||!now_.verified){move_.finish();update();return;}
        // The announced block is the verified one now, or a block came whole between two readings: the chain moves on.
        if(now_.verified>before_.verified&&now_.verified>=before_.announced)change_=Change::Advance;
        else if(now_.verified!=before_.verified)change_=Change::Roll;
        else change_=Change::State;
        move_.play(change_==Change::Advance?AdvanceMs:change_==Change::Roll?420:320,QEasingCurve::Linear);
        update();
    }
    std::function<void(qint64 verified,qint64 announced,bool upToDate)> onHead;
    motion::Motion& motion(){return move_;}

protected:
    void showEvent(QShowEvent* event)override{QLabel::showEvent(event);turn();}
    void hideEvent(QHideEvent* event)override{QLabel::hideEvent(event);clock_.stop();}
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
            painter.setPen(Qt::NoPen);painter.setBrush(color);painter.drawEllipse(QPointF{},2.5,2.5);
            const auto wave=change_==Change::Advance?motion::soft(motion::part(move_.at(),0,900./AdvanceMs)):1.;
            if(wave>0&&wave<1){painter.setPen(QPen(motion::faded(color,.7*(1-wave)),1.3));painter.setBrush(Qt::NoBrush);painter.drawEllipse(QPointF{},2.5+wave*6,2.5+wave*6);}
            return;
        }
        painter.rotate((QDateTime::currentMSecsSinceEpoch()%1200)*.3);
        for(int i=0;i<2;++i){painter.drawArc(QRectF(-5,-5,10,10),35*16,130*16);painter.setBrush(color);painter.drawPolygon(QPolygonF{{-5.1,-1.3},{-5.2,1.8},{-2.4,.4}});painter.rotate(180);}
    }

private:
    static constexpr int AdvanceMs=1350;
    static constexpr qreal Gap=14;
    enum class Change{State,Roll,Advance};
    struct Head{qint64 verified{},announced{};QString state;bool operator==(const Head&)const=default;};

    void turn(){if(busy_&&isVisible()&&!calmMotion())clock_.start();else clock_.stop();}
    static QString prefix(){return QStringLiteral("GOLD TESTNET · CHAIN HEIGHT ");}
    qreal block()const{return qMax(40.,QFontMetricsF(font()).horizontalAdvance(QString::number(qMax(now_.verified,now_.announced)))+14);}
    qreal chainLeft()const{return textRect().left()+QFontMetricsF(font()).horizontalAdvance(prefix())+2;}
    // Where a plain QLabel writes: inside its margins and its style sheet's padding, half an x further because it is framed.
    QRectF textRect()const{return QRectF(contentsRect()).adjusted(frameWidth()?fontMetrics().horizontalAdvance('x')/2:0,0,0,0);}
    QRect movingArea()const
    {
        const QFontMetricsF metrics(font());
        const auto words=qMax(metrics.horizontalAdvance(now_.state),metrics.horizontalAdvance(before_.state));
        return QRectF(0,0,chainLeft()+3*block()+2*Gap+metrics.horizontalAdvance(QStringLiteral("0 · "))+words+4,height()).toAlignedRect();
    }

    QColor drawHead(QPainter& p)
    {
        using namespace motion;
        static const QColor mint("#69efc5"),blue("#8dccff"),gold("#ffd700"),older("#256573"),quiet("#6f9296"),
            back("#071820"),full("#0a2830"),chain("#3f8f8a");
        const bool moving=move_.moving();
        const qreal at=move_.at(),ms=at*(change_==Change::Advance?AdvanceMs:change_==Change::Roll?420:320);
        const auto own=palette().color(QPalette::WindowText),color=moving?between(drawnBefore_,own,part(ms,0,300)):own;
        const auto text=textRect();
        constexpr auto flags=Qt::AlignLeft|Qt::AlignVCenter;
        p.setPen(color);p.drawText(text,flags,prefix());

        const qreal wide=block(),step=wide+Gap,left=chainLeft(),middle=height()/2.,tall=qMin(20.,height()-2.);
        const auto place=[&](qreal slot){return QRectF(left+slot*step,middle-tall/2,wide,tall);};
        const auto link=[&](qreal slot,qreal joined,qreal seen){
            const QLineF line(left+slot*step-Gap+1,middle,left+slot*step-1,middle);
            if(joined<1){QPen pen(faded(blue,.6*seen*(1-joined)),1,Qt::CustomDashLine,Qt::FlatCap);pen.setDashPattern({2,2});p.setPen(pen);p.drawLine(line);}
            if(joined>0){p.setPen(QPen(faded(chain,joined),2,Qt::SolidLine,Qt::FlatCap));p.drawLine(line);}
        };
        // solid: 0 only announced, 1 verified. top: 1 for the last block this node verified.
        const auto draw=[&](qreal slot,const QString& from,const QString& to,qreal roll,qreal solid,qreal top,qreal hot,qreal seen){
            if(seen<=0)return;
            const auto box=place(slot);
            p.setOpacity(seen);
            if(solid<1){QPen pen(faded(blue,.8*(1-solid)),1.2,Qt::CustomDashLine,Qt::FlatCap);pen.setDashPattern({2.5,2.5});p.setPen(pen);p.setBrush(Qt::NoBrush);p.drawRoundedRect(box,5,5);}
            if(solid>0){p.setPen(QPen(faded(between(between(older,mint,top),gold,hot),solid),1.2));p.setBrush(between(back,full,solid));p.drawRoundedRect(box,5,5);}
            const auto ink=between(between(blue,between(quiet,mint,top),solid),gold,hot);
            const QFontMetricsF metrics(p.font());
            const QRectF number(box.center().x()-metrics.horizontalAdvance(to)/2,box.top(),metrics.horizontalAdvance(to),box.height());
            rollText(p,number,from,to,roll,ink);
            p.setOpacity(1);
        };
        // The place of the next block, empty until one is announced: a quiet dotted outline, no number.
        const auto next=[&](qreal slot,qreal seen){
            if(seen<=0)return;
            QPen pen(faded(older,.75*seen),1.1,Qt::CustomDashLine,Qt::FlatCap);pen.setDashPattern({2.5,3.5});
            p.setPen(pen);p.setBrush(Qt::NoBrush);p.drawRoundedRect(place(slot),5,5);
        };
        const auto name=[](qint64 height){return height>=0?QString::number(height):QString();};
        const bool ahead=now_.announced>now_.verified,wasAhead=before_.announced>before_.verified;
        p.save();
        p.setClipRect(QRectF(left-4,0,3*step-Gap+8,height()),Qt::IntersectClip);
        if(moving&&change_==Change::Advance){
            const qreal solid=soft(part(ms,0,260)),s=eased(standard(),part(ms,300,860)),shine=ms<250?soft(ms/250):1-part(ms,250,AdvanceMs);
            const qreal seen=wasAhead?1.:soft(part(ms,0,180));
            draw(-s,{},name(before_.verified-1),1,1,0,0,1-s);
            if(s<1)link(1-s,1,1);
            draw(1-s,name(before_.verified),name(now_.verified-1),part(ms,300,860),1,1-s,0,1);
            link(2-s,soft(part(ms,0,300)),seen);
            draw(2-s,name(wasAhead?before_.announced:now_.verified),name(now_.verified),part(ms,0,260),solid,1,shine,seen);
            const qreal comes=soft(part(ms,600,860));
            if(ahead){link(3-s,0,comes);draw(3-s,{},name(now_.announced),1,0,0,0,comes);}
            else next(3-s,comes);
        }else{
            const qreal roll=moving&&change_==Change::Roll?at:1.;
            draw(0,name(before_.verified-1),name(now_.verified-1),roll,1,0,0,1);
            link(1,1,1);
            draw(1,name(before_.verified),name(now_.verified),roll,1,1,0,1);
            if(ahead){
                const qreal seen=moving&&!wasAhead?eased(enter(),part(ms,0,320)):1.;
                link(2,0,seen);
                next(2,1-seen);
                draw(2,name(wasAhead?before_.announced:now_.announced),name(now_.announced),moving?at:1.,0,0,0,seen);
            }else next(2,1);
        }
        p.restore();
        const QFontMetricsF metrics(p.font());
        const QRectF rest(left+3*step-Gap+metrics.horizontalAdvance('0'),text.top(),text.right(),text.height());
        p.setPen(color);p.drawText(rest,flags,QStringLiteral(" · "));
        swapText(p,rest.translated(metrics.horizontalAdvance(QStringLiteral(" · ")),0),flags,before_.state,now_.state,moving?part(ms,change_==Change::Advance?100:0,change_==Change::Advance?420:260):1.,drawnBefore_,own);
        return drawn_=color;
    }

    QTimer clock_;bool busy_{};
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
