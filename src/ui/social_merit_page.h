#pragma once
// The merit records of the chain: who holds the best merit of all time, of this week and of today, how the record
// climbed, and every record one by one. One page for the channel and for its three threads. Every number comes from the
// blocks read by this computer; a movement starts only from a record that a new block has just brought.
#include "social/social_merit_records.h"
#include "social/social_miner_profile.h"
#include "ui/date_text.h"
#include "ui/motion_marks.h"
#include "ui/motion_material.h"
#include "ui/social_face_cache.h"
#include "ui/social_miner_profile_panel.h"
#include "ui/social_presentation.h"
#include <QAbstractScrollArea>
#include <QHelpEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QScrollBar>
#include <QTimer>
#include <QToolTip>
#include <functional>

namespace pgn::ui {
namespace merit {
using Names=QHash<QString,QPair<QString,QString>>;  // owner script -> (leaderboard id, name)

struct Who { QString id,name,key; };
inline Who whoIs(const QString& owner,const Names& names){
    const auto named=names.value(owner);
    const auto id=named.first.isEmpty()?owner:named.first;
    const auto shown=SocialDisplayName(id,named.second);
    const int cut=shown.lastIndexOf(QString::fromUtf8(" · "));
    return cut>0?Who{id,shown.left(cut),shown.mid(cut+3)}:Who{id,shown,{}};
}
inline QString two(double merit){return QString::number(qRound64(merit*100)/100.,'f',2);}
// By how much a record beat the one before; a difference under one hundredth is told whole.
inline QString over(double merit,double before){const double more=merit-before;return more==0?QStringLiteral("tie"):more<0?QString::fromUtf8("\u2212")+two(-more):"+"+(more<.005?QString::number(more,'f',5):two(more));}
inline QString number(qint64 value){return social::profileNumber(QString::number(value));}
inline QColor ink(double merit){return meritInk(quint64(qRound64(merit*100)),merit>=40);}
inline QString lasted(qint64 seconds){
    if(seconds<60)return QStringLiteral("a few seconds");
    if(seconds<3600)return QString("%1 min").arg(seconds/60);
    if(seconds<86400)return QString("%1 h %2 min").arg(seconds/3600).arg(seconds%3600/60);
    return QString("%1 d %2 h").arg(seconds/86400).arg(seconds%86400/3600);
}
inline QString place(const social::ChainGold& gold){
    const auto block="Block "+number(gold.height);
    return gold.ticket.isEmpty()?block:block+QString::fromUtf8(" · Ticket ")+gold.ticket;
}
inline QFont face(int pixels,QFont::Weight weight=QFont::Normal){QFont f("Segoe UI");f.setPixelSize(pixels);f.setWeight(weight);return f;}
inline QFont caps(int pixels=11){auto f=face(pixels,QFont::DemiBold);f.setLetterSpacing(QFont::AbsoluteSpacing,.6);return f;}
// A line of text cut to its room; what it used is returned.
inline int line(QPainter& p,const QRect& box,const QString& words,const QFont& font,const QColor& color,int align=Qt::AlignLeft|Qt::AlignVCenter){
    p.setFont(font);p.setPen(color);
    const QFontMetrics metrics(font);
    const auto shown=metrics.elidedText(words,Qt::ElideRight,qMax(0,box.width()));
    p.drawText(box,align,shown);
    return metrics.horizontalAdvance(shown);
}
inline void miner(QPainter& p,const QRect& disc,const Who& who,const QString& owner){
    SocialDrawFaceOrInitials(p,disc,owner,who.name);   // the colour and picture of the members list beside it
}
inline void ground(QPainter& p,const QRectF& r,qreal corner,const QColor& fill,const QColor& rim){
    p.setPen(QPen(rim,1));p.setBrush(fill);p.drawRoundedRect(r.adjusted(.5,.5,-.5,-.5),corner,corner);
}
// The gap itself: two primes, and the empty stretch between them.
inline void gap(QPainter& p,const QRectF& box,qint64 size,qreal open,const QColor& color){
    if(open<=0||size<=0)return;
    const qreal y=box.top()+22,left=box.left()+6,right=motion::between(left,box.right()-6,open);
    QLinearGradient run(left,0,box.right(),0);
    run.setColorAt(0,color);run.setColorAt(.5,motion::faded(color,.45));run.setColorAt(1,color);
    p.setPen(QPen(run,2));p.drawLine(QPointF(left+5,y),QPointF(qMax(left+5,right-5),y));
    p.setPen(QPen(motion::faded(color,.55),1));
    const qreal all=box.right()-6-left;
    for(int i=1;i<20;++i)if(const qreal tick=std::floor(left+all*i/20)+.5;tick<right-6)p.drawLine(QPointF(tick,y-3),QPointF(tick,y+3));
    for(const qreal x:{left,right}){
        p.setPen(Qt::NoPen);p.setBrush(motion::faded(color,.18));p.drawEllipse(QPointF(x,y),7,7);
        p.setPen(QPen(color,1.6));p.setBrush(SocialDark::color(SocialDark::Deep));p.drawEllipse(QPointF(x,y),4,4);
    }
    const auto told=motion::part(open,.55,1);
    const QRect above(qRound(box.left()),qRound(box.top()),qRound(box.width()),16),under(above.left(),above.top()+30,above.width(),16);
    const auto soft=SocialDark::color(SocialDark::TextSoft),muted=SocialDark::color(SocialDark::TextMuted);
    p.setFont(face(13,QFont::DemiBold));p.setPen(motion::faded(soft,told));
    p.drawText(above,Qt::AlignCenter,"Gap "+number(size));
    p.setFont(face(11));p.setPen(motion::faded(muted,told));
    p.drawText(under,Qt::AlignLeft|Qt::AlignVCenter,"p");
    p.drawText(under,Qt::AlignRight|Qt::AlignVCenter,"p + "+number(size));
}

// The holder of one period.
class Holder final:public QWidget {
public:
    std::function<void()> open;
    std::function<void(const QString&)> block;
    Holder(int index,std::function<void()> thread,QWidget* parent):QWidget(parent),arrival_(this),index_(index),open_(new QPushButton("Open thread",this)){
        setMouseTracking(true);
        setFocusPolicy(Qt::NoFocus);
        open_->setObjectName("pgn-social-merit-open-"+QString::number(index));
        open_->setCursor(Qt::PointingHandCursor);
        open_->setStyleSheet(SocialDark::qss("QPushButton{min-height:0;background:transparent;border:1px solid @BorderStrong;border-radius:7px;color:@Accent;font:600 12px 'Segoe UI';padding:0 10px;}"
            "QPushButton:hover{background:@Selected;border-color:@AccentDim;} QPushButton:focus{border-color:@Accent;} QPushButton:pressed{background:@Raised;}"));
        connect(open_,&QPushButton::clicked,this,[thread=std::move(thread)]{thread();});
        SocialFaces::shared().watch(this);
    }
    void setWide(bool wide){wide_=wide;open_->setVisible(!wide);}
    void setPeriod(const social::MeritPeriod& period,const Names& names,bool read,qint64 now){
        const bool brought=read&&read_&&period_.start==period.start&&period.holder&&
            (!period_.holder||(period.holder->height>period_.holder->height&&period.holder->merit>period_.holder->merit));
        if(brought)before_=period_.holder?two(period_.holder->merit):QString{};
        period_=period;names_=names;read_=read;now_=now;
        const int records=int(period_.steps.size());
        open_->setText(records?QString("%1 record%2").arg(records).arg(records==1?"":"s")+QString::fromUtf8("  ›"):QString::fromUtf8("Open thread  ›"));
        QStringList told{label()};
        if(const auto& gold=period_.holder)told<<"merit "+two(gold->merit)<<"gap "+number(gold->gap)<<whoIs(gold->owner,names_).name<<place(*gold)<<localDateText(gold->time);
        else told<<nobody();
        setAccessibleName(told.join(", "));
        open_->setAccessibleName("Open the records of "+social::meritPeriodLabel(period_.window));
        if(brought)arrival_.play(3200,QEasingCurve::Linear);
        update();
    }
    void tick(qint64 now){now_=now;if(!arrival_.moving())update();}
    motion::Motion& arrival(){return arrival_;}
protected:
    void resizeEvent(QResizeEvent*)override{open_->setGeometry(16,height()-40,width()-32,26);}
    bool low()const{return !wide_&&height()<250;}   // a short window keeps the holder and leaves the drawing of the gap to the thread
    void leaveEvent(QEvent*)override{over_=false;unsetCursor();update();}
    void mouseMoveEvent(QMouseEvent* event)override{
        const bool over=period_.holder&&place_.contains(event->pos());
        if(over==over_)return;
        over_=over;setCursor(over?Qt::PointingHandCursor:Qt::ArrowCursor);update();
    }
    void mouseReleaseEvent(QMouseEvent* event)override{
        if(event->button()!=Qt::LeftButton||!rect().contains(event->pos()))return;
        if(period_.holder&&place_.contains(event->pos())){if(block)block(period_.holder->block);}
        else if(!wide_)open_->click();
    }
    void paintEvent(QPaintEvent*)override{
        namespace D=SocialDark;
        QPainter p(this);p.setRenderHint(QPainter::Antialiasing);
        const auto* gold=period_.holder?&*period_.holder:nullptr;
        const qreal at=arrival_.at();
        const QColor color=gold?ink(gold->merit):D::color(D::BorderStrong);
        const QRectF card(rect());
        QPainterPath shape;shape.addRoundedRect(card.adjusted(.5,.5,-.5,-.5),11,11);
        p.fillPath(shape,QColor("#062129"));
        if(gold){
            QRadialGradient light(card.left()+card.width()*.22,card.top()+70,qMax(card.width()*.75,220.));
            light.setColorAt(0,motion::faded(color,.2));light.setColorAt(1,motion::faded(color,0));
            p.fillPath(shape,light);
        }
        p.setPen(QPen(gold?motion::faded(color,.45):D::color(D::Border),1));p.setBrush(Qt::NoBrush);p.drawPath(shape);
        const int left=16,right=width()-16;
        const QRect head(left,12,right-left,18);
        QString held;
        if(gold)held="held "+lasted(qMax<qint64>(0,now_-gold->time));
        p.setFont(face(12));
        const int heldWide=held.isEmpty()?0:QFontMetrics(face(12)).horizontalAdvance(held);
        line(p,head.adjusted(0,0,-heldWide-10,0),label(),caps(),gold?color:D::color(D::TextMuted));
        if(!held.isEmpty())line(p,head,held,face(12),D::color(D::TextSoft),Qt::AlignRight|Qt::AlignVCenter);
        if(!gold){nobodyYet(p);return;}
        const auto who=whoIs(gold->owner,names_);
        const qreal opened=motion::soft(motion::part(at,.24,.52)),rolled=motion::part(at,.03,.2),told=motion::soft(motion::part(at,.1,.26));
        const QString value=two(gold->merit);
        const auto& last=period_.steps.isEmpty()?social::MeritStep{}:period_.steps.last();
        const bool beat=last.gold.block==gold->block&&last.before>=0;
        const QPointF medal(left+17,68);
        const auto big=[&](int px,int x,int y,int high){
            p.setFont(face(px,QFont::DemiBold));
            const int wide=p.fontMetrics().horizontalAdvance(value);
            motion::rollText(p,QRectF(x,y,wide+4,high),before_.isEmpty()?value:before_,value,at<1?rolled:1,color);
            return wide;
        };
        const auto margin=[&](int x,int y,int room){
            if(beat){
                line(p,QRect(x,y,room,18),over(gold->merit,last.before),face(14,QFont::DemiBold),D::color(D::Accent));
                line(p,QRect(x,y+18,room,16),"over "+two(last.before),face(12),D::color(D::TextMuted));
            }else line(p,QRect(x,y+9,room,18),"first record",face(12),D::color(D::TextMuted));
        };
        const auto person=[&](QRect box){
            p.setOpacity(told);
            const QRect disc(box.left(),box.top(),34,34);
            miner(p,disc,who,gold->owner);
            const int x=disc.right()+11,room=box.right()-x;
            const int used=line(p,QRect(x,box.top()-1,room,19),who.name,face(15,QFont::DemiBold),D::color(D::Text));
            if(!who.key.isEmpty()&&room-used>96)line(p,QRect(x+used+8,box.top(),room-used-8,19),who.key,face(11),D::color(D::TextMuted));
            place_=QRect(x,box.top()+18,room,17);
            auto font=face(12);font.setUnderline(over_);
            line(p,place_,place(*gold),font,D::color(over_?D::Accent:D::TextMuted));
            p.setOpacity(1);
        };
        const auto medalNow=[&](qreal high){
            if(at<1)motion::drawGlow(p,medal,58,D::color(D::Gold),motion::bump(at,.2,.75)*.9);
            motion::rosette(p,MeritTier::Gold,medal,high,opened);
            if(at<1)material::sparks(p,medal,46,D::color(D::Gold),motion::part(at,.44,.72));
        };
        const QString since=localDateText(gold->time);
        if(wide_){
            medalNow(46);
            const int x=left+48,wide=big(42,x,42,52);
            margin(x+wide+14,50,96);
            const int personWide=qBound(190,width()*31/100,300),measureLeft=x+wide+120;
            const QRect box(right-personWide,46,personWide,36);
            person(box);
            line(p,QRect(box.left()+44,box.top()+36,box.width()-44,17),since,face(12),motion::faded(D::color(D::TextMuted),told));
            if(box.left()-measureLeft>130)gap(p,QRectF(measureLeft,46,box.left()-measureLeft-26,48),gold->gap,motion::soft(motion::part(at,.02,.3)),D::color(D::Gold));
        }else{
            medalNow(42);
            const int x=left+44,wide=big(width()<230?32:40,x,42,50);
            const int room=right-x-wide-12,personTop=low()?106:168;
            if(room>=QFontMetrics(face(12)).horizontalAdvance("over 88.88"))margin(x+wide+12,49,room);
            else if(beat){const int used=line(p,QRect(x,87,right-x,16),over(gold->merit,last.before),face(12,QFont::DemiBold),D::color(D::Accent));
                line(p,QRect(x+used+6,87,right-x-used-6,16),"over "+two(last.before),face(12),D::color(D::TextMuted));}
            if(!low())gap(p,QRectF(left,108,right-left,48),gold->gap,motion::soft(motion::part(at,.02,.3)),D::color(D::Gold));
            person(QRect(left,personTop,right-left,36));
            line(p,QRect(left+44,personTop+36,right-left-44,17),since,face(12),motion::faded(D::color(D::TextMuted),told));
        }
        if(at<1){
            material::gleam(p,card,11,color,motion::part(at,.4,.78),.34);
            motion::drawEdge(p,card.adjusted(1,1,-1,-1),10,0,motion::soft(motion::part(at,0,.34)),motion::faded(D::color(D::Gold),1-motion::part(at,.72,1)),2);
        }
    }
private:
    QString label()const{return social::meritPeriodLabel(period_.window).toUpper();}
    QString nobody()const{return !read_?"Blocks not read yet":period_.window==social::Window::Day?"No Gold yet today":period_.window==social::Window::Week?"No Gold yet this week":"No Gold yet";}
    void nobodyYet(QPainter& p){
        namespace D=SocialDark;
        place_={};
        p.setOpacity(.35);motion::rosette(p,MeritTier::Gold,QPointF(33,68),42);p.setOpacity(1);
        line(p,QRect(64,48,width()-80,22),nobody(),face(16,QFont::DemiBold),D::color(D::TextSoft));
        line(p,QRect(64,70,width()-80,18),read_?"The first Gold opens it":"A full node reads them",face(12),D::color(D::TextMuted));
        if(!period_.previous||wide_||low())return;
        const auto& gold=*period_.previous;const auto who=whoIs(gold.owner,names_);
        line(p,QRect(16,120,width()-32,16),period_.window==social::Window::Day?"YESTERDAY":"LAST WEEK",caps(10),D::color(D::TextMuted));
        miner(p,QRect(16,144,34,34),who,gold.owner);
        line(p,QRect(60,143,width()-76,19),who.name,face(15,QFont::DemiBold),D::color(D::Text));
        const int used=line(p,QRect(60,162,width()-76,17),two(gold.merit),face(13,QFont::DemiBold),ink(gold.merit));
        line(p,QRect(60+used+9,162,width()-76-used-9,17),"gap "+number(gold.gap),face(12),D::color(D::TextMuted));
    }
    motion::Motion arrival_;
    int index_;
    QPushButton* open_;
    social::MeritPeriod period_;
    Names names_;
    QString before_;
    QRect place_;
    qint64 now_{};
    bool read_{},wide_{},over_{};
};

// How the record climbed: one step for each record, and the other Golds of a short period under it.
class Climb final:public QWidget {
public:
    std::function<void(const QString&)> block;
    explicit Climb(QWidget* parent):QWidget(parent),grow_(this){
        setObjectName("pgn-social-merit-climb");
        setMouseTracking(true);setFocusPolicy(Qt::StrongFocus);
        setAccessibleName("How the merit record climbed. Left and right arrows read the records.");
    }
    void setPeriod(const social::MeritPeriod& period,const Names& names,qint64 now,bool sameView){
        const bool more=sameView&&period.start==period_.start&&!period_.steps.isEmpty()&&!period.steps.isEmpty()&&
            period.steps.last().gold.height>period_.steps.last().gold.height;
        if(!sameView||at_>=period.steps.size())at_=-1;
        period_=period;names_=names;now_=now;
        if(more)grow_.play(1100,motion::standard());
        update();
    }
    motion::Motion& grow(){return grow_;}
protected:
    QRectF plot()const{return QRectF(44,48,width()-62,height()-76);}
    void leaveEvent(QEvent*)override{choose(-1);}
    void focusOutEvent(QFocusEvent*)override{choose(-1);}
    void mouseMoveEvent(QMouseEvent* event)override{choose(nearest(event->pos()));}
    void mouseReleaseEvent(QMouseEvent* event)override{if(event->button()==Qt::LeftButton&&at_>=0&&block)block(period_.steps[at_].gold.block);}
    void keyPressEvent(QKeyEvent* event)override{
        const int last=int(period_.steps.size())-1;
        if(last<0)return QWidget::keyPressEvent(event);
        if(event->key()==Qt::Key_Left)choose(at_<0?last:qMax(0,at_-1));
        else if(event->key()==Qt::Key_Right)choose(at_<0?last:qMin(last,at_+1));
        else if(event->key()==Qt::Key_Return&&at_>=0){if(block)block(period_.steps[at_].gold.block);}
        else QWidget::keyPressEvent(event);
    }
    void paintEvent(QPaintEvent*)override{
        namespace D=SocialDark;
        QPainter p(this);p.setRenderHint(QPainter::Antialiasing);
        ground(p,rect(),11,QColor("#041920"),D::color(D::Border));
        const auto& steps=period_.steps;
        line(p,QRect(14,11,width()-28,20),"How the record climbed",face(14,QFont::DemiBold),D::color(D::Text));
        const auto area=plot();
        if(steps.isEmpty()){
            line(p,area.toRect(),"The first Gold of this period starts the line.",face(13),D::color(D::TextMuted),Qt::AlignCenter);
            return;
        }
        const int shown=at_>=0?at_:int(steps.size())-1;
        const auto& told=steps[shown].gold;
        {auto mono=face(12,QFont::DemiBold);
         const auto figures="gap "+number(told.gap)+QString::fromUtf8(" · ")+two(told.merit);
         const auto words=localDateText(told.time)+QString::fromUtf8(" · ")+figures;
         const int room=width()-28-QFontMetrics(face(14,QFont::DemiBold)).horizontalAdvance("How the record climbed")-14;
         line(p,QRect(width()-14-room,11,room,20),QFontMetrics(mono).horizontalAdvance(words)<=room?words:figures,mono,D::color(D::TextSoft),Qt::AlignRight|Qt::AlignVCenter);}
        const auto [low,high]=range();
        const auto y=[&,low=low,high=high](double merit){return area.bottom()-area.height()*(merit-low)/(high-low);};
        // Ground lines, one merit apart, or wider when the room is short.
        const int apart=qMax(1,int(std::ceil((high-low)*24/qMax(1.,area.height()))));
        for(int merit=int(std::ceil(low));merit<=high+.001;merit+=apart){
            const qreal line_=std::floor(y(merit))+.5;
            p.setPen(QPen(motion::faded(D::color(D::Border),.8),1));p.drawLine(QPointF(area.left(),line_),QPointF(area.right(),line_));
            line(p,QRect(0,int(line_)-8,36,16),QString::number(merit),face(11),D::color(D::TextMuted),Qt::AlignRight|Qt::AlignVCenter);
        }
        // Where the period begins and where it stands now.
        const auto [from,to]=span();
        const auto day=[&](qint64 t){const auto when=localDateText(t);return period_.window==social::Window::Day?when.mid(11):when.mid(5,5);};
        const QRect under(int(area.left()),int(area.bottom())+7,int(area.width()),16);
        line(p,under,day(from),face(11),D::color(D::TextMuted));
        line(p,under,"now",face(11),D::color(D::TextMuted),Qt::AlignRight|Qt::AlignVCenter);
        if(area.width()>240)line(p,under,day(from+(to-from)/2),face(11),D::color(D::TextMuted),Qt::AlignCenter);
        // The Golds that beat nothing, as dust under the line.
        p.setPen(Qt::NoPen);
        for(const auto& gold:period_.others){p.setBrush(motion::faded(D::color(D::Gold),.34));p.drawEllipse(QPointF(x(gold.time),y(gold.merit)),1.8,1.8);}
        const qreal grown=grow_.at();
        QPainterPath stairs;
        qreal head=area.right();
        for(int i=0;i<steps.size();++i){
            const QPointF to(x(steps[i].gold.time),y(steps[i].gold.merit));
            if(!i){stairs.moveTo(to);continue;}
            const qreal before=stairs.currentPosition().y();
            stairs.lineTo(to.x(),before);
            stairs.lineTo(to.x(),i+1==steps.size()?motion::between(before,to.y(),motion::part(grown,0,.6)):to.y());
        }
        if(grown<1)head=motion::between(stairs.currentPosition().x(),area.right(),motion::part(grown,.6,1));
        stairs.lineTo(head,stairs.currentPosition().y());
        auto filled=stairs;filled.lineTo(head,area.bottom());filled.lineTo(x(steps.first().gold.time),area.bottom());filled.closeSubpath();
        QLinearGradient body(0,area.top(),0,area.bottom());
        body.setColorAt(0,motion::faded(D::color(D::Accent),.3));body.setColorAt(1,motion::faded(D::color(D::Accent),.02));
        p.fillPath(filled,body);
        p.setBrush(Qt::NoBrush);p.setPen(QPen(D::color(D::Accent),2,Qt::SolidLine,Qt::FlatCap,Qt::RoundJoin));p.drawPath(stairs);
        if(at_>=0){
            const qreal mark=std::floor(x(told.time))+.5;
            p.setPen(QPen(motion::faded(D::color(D::TextSoft),.65),1,Qt::DashLine));p.drawLine(QPointF(mark,area.top()),QPointF(mark,area.bottom()));
        }
        for(int i=0;i<steps.size();++i){
            const bool last=i+1==steps.size();
            const qreal in=last?motion::part(grown,.45,.7):1;
            const QPointF spot(x(steps[i].gold.time),y(steps[i].gold.merit));
            const auto color=ink(steps[i].gold.merit);
            if(i==shown)motion::drawGlow(p,spot,16,color,.6*in);
            p.setPen(QPen(motion::faded(color,in),1.8));p.setBrush(QColor("#041920"));p.drawEllipse(spot,(i==shown?5.:3.6)*in,(i==shown?5.:3.6)*in);
            if(last&&grown<1)material::ripple(p,spot,5,26,color,motion::part(grown,.5,1));
        }
    }
private:
    std::pair<double,double> range()const{
        double low=period_.steps.first().gold.merit,high=period_.steps.last().gold.merit;
        for(const auto& gold:period_.others)low=qMin(low,gold.merit);
        return {std::floor(low*2-.3)/2,std::ceil(high*2+.3)/2};
    }
    std::pair<qint64,qint64> span()const{
        const auto from=period_.start>0?period_.start:period_.steps.first().gold.time;
        return {from,qMax(now_,qMax(from+3600,period_.steps.last().gold.time))};
    }
    qreal x(qint64 time)const{const auto [from,to]=span();const auto area=plot();return area.left()+area.width()*std::clamp(double(time-from)/double(to-from),0.,1.);}
    int nearest(QPoint point)const{
        int found=-1;qreal away=1e9;
        for(int i=0;i<period_.steps.size();++i)if(const qreal d=std::abs(x(period_.steps[i].gold.time)-point.x());d<=away){away=d;found=i;}
        return found;
    }
    void choose(int at){if(at==at_)return;at_=at;setCursor(at>=0?Qt::PointingHandCursor:Qt::ArrowCursor);update();
        if(at>=0)setAccessibleDescription(two(period_.steps[at].gold.merit)+", gap "+number(period_.steps[at].gold.gap)+", "+whoIs(period_.steps[at].gold.owner,names_).name+", "+localDateText(period_.steps[at].gold.time));}
    motion::Motion grow_;
    social::MeritPeriod period_;
    Names names_;
    qint64 now_{};
    int at_{-1};
};

// Every record of a period, newest first: one card each. Under the records of a short period, its Golds that came
// closest to the record.
class Ladder final:public QAbstractScrollArea {
public:
    static constexpr int Head=40,Card=60,Gap=6,Break=34,Closest=12;
    struct Entry { social::ChainGold gold;double before{-1};qint64 ended{-1};bool record{true}; };
    std::function<void(const QString&)> block;
    explicit Ladder(QWidget* parent):QAbstractScrollArea(parent),push_(viewport()){
        setObjectName("pgn-social-merit-history");
        setFrameShape(QFrame::NoFrame);setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setStyleSheet("QAbstractScrollArea{background:transparent;border:0;}");
        viewport()->setAutoFillBackground(false);viewport()->setMouseTracking(true);
        setFocusPolicy(Qt::StrongFocus);
        SocialFaces::shared().watch(viewport());
    }
    void setPeriod(const social::MeritPeriod& period,const Names& names,qint64 now,bool sameView,const QString& query,bool read){
        const bool more=sameView&&query==query_&&period.start==period_.start&&!period.steps.isEmpty()&&
            (period_.steps.isEmpty()||period.steps.last().gold.height>period_.steps.last().gold.height)&&read_;
        period_=period;names_=names;now_=now;query_=query;read_=read;
        rows_.clear();
        const auto add=[&](Entry entry){
            const auto& gold=entry.gold;const auto who=whoIs(gold.owner,names_);
            if(!query.isEmpty()&&!QStringList{who.name,who.key,two(gold.merit),QString::number(gold.gap),place(gold),localDateText(gold.time)}.join(' ').contains(query,Qt::CaseInsensitive))return;
            rows_.append(std::move(entry));
        };
        for(int i=int(period_.steps.size())-1;i>=0;--i)
            add({period_.steps[i].gold,period_.steps[i].before,i+1<period_.steps.size()?period_.steps[i+1].gold.time:-1});
        records_=int(rows_.size());
        auto closest=period_.others;
        std::stable_sort(closest.begin(),closest.end(),[](const auto& a,const auto& b){return a.merit>b.merit;});
        for(int i=0;i<qMin(Closest,int(closest.size()));++i)add({closest[i],period_.holder->merit,-1,false});
        if(at_>=rows_.size())at_=-1;
        if(!sameView){at_=-1;verticalScrollBar()->setValue(0);}
        measure();
        QStringList told;
        for(const auto& row:rows_){const auto& gold=row.gold;told<<(row.record?QString{}:QString("close to the record, "))+two(gold.merit)+", gap "+number(gold.gap)+", "+whoIs(gold.owner,names_).name+", "+place(gold)+", "+localDateText(gold.time);}
        setAccessibleName(QString("Records, newest first: %1").arg(records_));setAccessibleDescription(told.join("; "));
        if(more)push_.play(1900,QEasingCurve::Linear);
        viewport()->update();
    }
        motion::Motion& push(){return push_;}
protected:
    void measure(){
        const int whole=Head+int(rows_.size())*(Card+Gap)-Gap+(rows_.size()>records_?Break:0)+12;
        meritWide_=0;for(const auto& row:rows_)meritWide_=qMax(meritWide_,QFontMetrics(face(20,QFont::DemiBold)).horizontalAdvance(two(row.gold.merit))+7+QFontMetrics(face(12)).horizontalAdvance("gap "+number(row.gold.gap))+4);
        meritWide_=qMax(meritWide_,QFontMetrics(face(12,QFont::DemiBold)).horizontalAdvance("+0.00003")+4);
        verticalScrollBar()->setRange(0,qMax(0,whole-viewport()->height()));
        verticalScrollBar()->setPageStep(viewport()->height());verticalScrollBar()->setSingleStep((Card+Gap)/2);
    }
    void resizeEvent(QResizeEvent*)override{measure();}
    void scrollContentsBy(int,int)override{viewport()->update();}
    QRect card(int row)const{return {12,Head+row*(Card+Gap)+(row>=records_?Break:0)-verticalScrollBar()->value(),viewport()->width()-24,Card};}
    int under(QPoint point)const{
        if(point.y()<Head)return -1;
        for(int row=0;row<rows_.size();++row)if(card(row).contains(point))return row;
        return -1;
    }
    void choose(int row){if(row==at_)return;at_=row;viewport()->setCursor(row>=0?Qt::PointingHandCursor:Qt::ArrowCursor);viewport()->update();}
    bool viewportEvent(QEvent* event)override{
        if(event->type()==QEvent::Leave)choose(-1);
        if(event->type()==QEvent::ToolTip){
            auto* help=static_cast<QHelpEvent*>(event);const int row=under(help->pos());
            if(row>=0)QToolTip::showText(help->globalPos(),"Open this block",viewport());else QToolTip::hideText();
            return true;
        }
        return QAbstractScrollArea::viewportEvent(event);
    }
    void mouseMoveEvent(QMouseEvent* event)override{choose(under(event->pos()));}
    void mouseReleaseEvent(QMouseEvent* event)override{
        const int row=under(event->pos());
        if(event->button()==Qt::LeftButton&&row>=0&&block)block(rows_[row].gold.block);
    }
    void keyPressEvent(QKeyEvent* event)override{
        const int last=int(rows_.size())-1;
        if(last>=0&&(event->key()==Qt::Key_Down||event->key()==Qt::Key_Up)){
            choose(event->key()==Qt::Key_Down?qMin(last,at_+1):qMax(0,at_-1));
            const auto box=card(at_);
            if(box.top()<Head)verticalScrollBar()->setValue(verticalScrollBar()->value()+box.top()-Head);
            else if(box.bottom()>viewport()->height()-12)verticalScrollBar()->setValue(verticalScrollBar()->value()+box.bottom()-viewport()->height()+12);
        }else if(event->key()==Qt::Key_Return&&at_>=0){if(block)block(rows_[at_].gold.block);}
        else QAbstractScrollArea::keyPressEvent(event);
    }
    void paintEvent(QPaintEvent*)override{
        namespace D=SocialDark;
        QPainter p(viewport());p.setRenderHints(QPainter::Antialiasing|QPainter::SmoothPixmapTransform);
        const QRect all=viewport()->rect();
        ground(p,all,11,QColor("#041920"),D::color(D::Border));
        const auto count=records_?QString::number(records_)+QString::fromUtf8(" \u00b7 newest first"):QString{};
        line(p,QRect(14,11,all.width()-28,20),"Record history",face(14,QFont::DemiBold),D::color(D::Text));
        line(p,QRect(14,11,all.width()-28,20),count,face(12),D::color(D::TextMuted),Qt::AlignRight|Qt::AlignVCenter);
        if(rows_.isEmpty()){
            line(p,all.adjusted(14,Head,-14,-14),query_.isEmpty()?"No record in this period yet.":"No record matches.",face(13),D::color(D::TextMuted),Qt::AlignCenter);
            return;
        }
        QPainterPath inside;inside.addRoundedRect(QRectF(all).adjusted(1,1,-1,-1),10,10);
        p.setClipPath(inside);p.setClipRect(all.adjusted(0,Head-2,0,-1),Qt::IntersectClip);
        const qreal at=push_.at(),slide=motion::part(at,0,.32),place_=motion::eased(motion::standard(),slide);
        if(rows_.size()>records_){
            const int y=card(records_).top()-24;
            line(p,QRect(14,y,all.width()-28,18),"CLOSEST TO THE RECORD",caps(10),D::color(D::TextMuted));
        }
        for(int row=0;row<rows_.size();++row){
            QRect box=card(row);
            if(at<1)box.translate(0,row?-qRound((Card+Gap)*(1-place_)):0);
            if(box.bottom()<Head||box.top()>all.bottom())continue;
            if(!row&&at<1)p.setOpacity(motion::soft(motion::part(at,.12,.32)));
            paintCard(p,box,rows_[row],row==at_);
            if(!row&&at<1)motion::sweep(p,box,D::color(D::Gold),motion::part(at,.2,1));
            p.setOpacity(1);
        }
    }
    void paintCard(QPainter& p,const QRect& box,const Entry& entry,bool under){
        namespace D=SocialDark;
        const auto& gold=entry.gold;const auto color=ink(gold.merit);const auto who=whoIs(gold.owner,names_);
        const bool holds=entry.record&&entry.ended<0;
        QPainterPath shape;shape.addRoundedRect(QRectF(box).adjusted(.5,.5,-.5,-.5),8,8);
        p.fillPath(shape,under?D::color(D::Raised):QColor("#08262e"));
        QLinearGradient tint(box.topLeft(),box.topRight());tint.setColorAt(0,motion::faded(color,holds?.24:entry.record?.13:.05));tint.setColorAt(.45,motion::faded(color,0));
        p.fillPath(shape,tint);
        p.setBrush(Qt::NoBrush);p.setPen(QPen(holds?motion::faded(color,.6):under?D::color(D::BorderStrong):D::color(D::Border),1));p.drawPath(shape);
        const int middle=box.center().y()+1;
        motion::rosette(p,MeritTier::Gold,QPointF(box.left()+23,middle),27);
        // The merit with its gap, and by how much it beat the one before.
        const int meritLeft=box.left()+43,meritWide=meritWide_;
        const int merit=line(p,QRect(meritLeft,box.top()+9,meritWide,24),two(gold.merit),face(20,QFont::DemiBold),color);
        line(p,QRect(meritLeft+merit+7,box.top()+14,meritWide-merit-7,18),"gap "+number(gold.gap),face(12),D::color(D::TextSoft));
        line(p,QRect(meritLeft,box.top()+34,meritWide,16),entry.before>=0?over(gold.merit,entry.before):QString("first"),face(12,entry.record&&entry.before>=0?QFont::DemiBold:QFont::Normal),D::color(entry.record&&entry.before>=0?D::Accent:D::TextMuted));
        // Since when, and how long it stood.
        int right=box.right()-13;
        const auto when=localDateText(gold.time);
        const auto stood=!entry.record?lasted(qMax<qint64>(0,now_-gold.time))+" ago":holds?QStringLiteral("holds the record"):"stood "+lasted(qMax<qint64>(0,entry.ended-gold.time));
        const int side=qMax(QFontMetrics(face(12)).horizontalAdvance(when),QFontMetrics(face(12,QFont::DemiBold)).horizontalAdvance(stood))+2;
        const int name=meritLeft+meritWide+8;
        if(right-side-name>150){
            line(p,QRect(right-side,box.top()+11,side,18),when,face(12),D::color(D::TextSoft),Qt::AlignRight|Qt::AlignVCenter);
            line(p,QRect(right-side,box.top()+33,side,17),stood,face(12,holds?QFont::DemiBold:QFont::Normal),D::color(holds?D::Accent:D::TextMuted),Qt::AlignRight|Qt::AlignVCenter);
            right-=side+12;
        }
        const QRect disc(name,middle-15,30,30);
        miner(p,disc,who,gold.owner);
        const int x=disc.right()+10,room=right-x;
        const int used=line(p,QRect(x,box.top()+10,room,20),who.name,face(14,QFont::DemiBold),D::color(D::Text));
        if(!who.key.isEmpty()&&room-used>100)line(p,QRect(x+used+8,box.top()+11,room-used-8,19),who.key,face(11),D::color(D::TextMuted));
        line(p,QRect(x,box.top()+33,room,17),place(gold),face(12),D::color(D::TextMuted));
    }
private:
    motion::Motion push_;
    social::MeritPeriod period_;
    Names names_;
    QVector<Entry> rows_;
    QString query_;
    qint64 now_{};
    int at_{-1},records_{},meritWide_{};
    bool read_{};
};

// Three ways to look at the same page under the holders.
class Choice final:public QPushButton {
public:
    Choice(const QString& words,QWidget* parent):QPushButton(words,parent){
        setCheckable(true);setAutoExclusive(true);setCursor(Qt::PointingHandCursor);setFixedHeight(26);
        setStyleSheet(SocialDark::qss("QPushButton{min-height:0;background:#08242d;border:1px solid @BorderStrong;border-radius:13px;color:@TextSoft;font:600 12px 'Segoe UI';padding:0 13px;}"
            "QPushButton:hover{background:@Raised;} QPushButton:checked{background:#124742;border-color:@Accent;color:@Text;} QPushButton:focus{border-color:@Accent;}"));
    }
};
} // namespace merit

class SocialMeritPage final:public QWidget {
public:
    static constexpr int Tall=276,Low=212,Wide=112,Between=12;
    std::function<void(const QString&)> openBlock;
    explicit SocialMeritPage(std::function<void(int)> open,QWidget* parent=nullptr):QWidget(parent),overview_(new QWidget(this)),thread_(new merit::Holder(3,[]{},this)),
        climb_(new merit::Climb(this)),ladder_(new merit::Ladder(this)){
        setObjectName("pgn-social-merit-page");
        overview_->setObjectName("pgn-social-merit-overview");
        thread_->setObjectName("pgn-social-merit-holder");
        const auto show=[this](const QString& block){if(openBlock)openBlock(block);};
        for(int i=0;i<3;++i){
            holders_[i]=new merit::Holder(i,[open,i]{open(i);},overview_);
            holders_[i]->block=show;
            choices_[i]=new merit::Choice(social::meritPeriodLabel(social::MeritWindows[i]),overview_);
            choices_[i]->setObjectName("pgn-social-merit-show-"+QString::number(i));
            connect(choices_[i],&QPushButton::clicked,this,[this,i]{chosen_=i;fill(false);});
        }
        choices_[0]->setChecked(true);
        thread_->setWide(true);thread_->block=show;thread_->hide();
        climb_->block=show;ladder_->block=show;
        setMinimumHeight(300);
        clock_.setInterval(20000);
        connect(&clock_,&QTimer::timeout,this,[this]{
            if(!isVisible())return;
            const auto now=QDateTime::currentSecsSinceEpoch();
            for(auto* holder:holders_)holder->tick(now);
            thread_->tick(now);
        });
        clock_.start();
    }
    // thread: -1 the channel, or one of the three periods.
    void setRecords(const std::array<social::MeritPeriod,3>& periods,bool read,const merit::Names& names,int thread,const QString& query){
        const bool same=thread==thread_at_;
        const auto now=QDateTime::currentSecsSinceEpoch();
        thread_at_=thread;periods_=periods;names_=names;read_=read;query_=query;now_=now;
        overview_->setVisible(thread<0);thread_->setVisible(thread>=0);
        for(int i=0;i<3;++i)holders_[i]->setPeriod(periods_[i],names_,read_,now);
        if(thread>=0){
            if(!same)thread_->setPeriod({},names_,false,now);   // another thread is another reading: nothing has just happened
            thread_->setPeriod(periods_[thread],names_,read_,now);
        }
        place();
        fill(same);
    }
    void search(const QString& query){if(query==query_)return;query_=query;fill(true);}
    QString interval(int thread)const{
        const auto& period=periods_[thread];
        if(!period.end)return {};
        return localDateText(period.start)+QString::fromUtf8(" – ")+localDateText(*period.end)+QString::fromUtf8("  ·  starts again in ")+merit::lasted(qMax<qint64>(0,*period.end-QDateTime::currentSecsSinceEpoch()));
    }
    // A test looks at one instant of what a record sets in motion.
    void hold(int ms){for(auto* holder:holders_)holder->arrival().hold(ms);thread_->arrival().hold(ms);climb_->grow().hold(ms);ladder_->push().hold(ms);}
    bool moving()const{return ladder_->push().moving()||thread_->arrival().moving()||holders_[0]->arrival().moving()||holders_[1]->arrival().moving()||holders_[2]->arrival().moving();}
protected:
    void resizeEvent(QResizeEvent*)override{place();}
private:
    void fill(bool same){
        const int period=thread_at_>=0?thread_at_:chosen_;
        climb_->setPeriod(periods_[period],names_,now_,same);
        ladder_->setPeriod(periods_[period],names_,now_,same,query_,read_);
    }
    void place(){
        const int w=width();
        int top=0;
        if(thread_at_<0){
            const int each=(w-2*Between)/3,tall=height()<560?Low:Tall;
            for(int i=0;i<3;++i)holders_[i]->setGeometry(i*(each+Between),0,i==2?w-2*(each+Between):each,tall);
            overview_->setGeometry(0,0,w,tall+Between+26);
            for(int i=0,x=0;i<3;++i){const int wide=choices_[i]->sizeHint().width();choices_[i]->setGeometry(x,tall+Between,wide,26);x+=wide+8;}
            top=tall+Between+26+10;
        }else{thread_->setGeometry(0,0,w,Wide);top=Wide+Between;}
        const int left=height()-top;
        const bool beside=w>=720,both=beside||left>=330;
        climb_->setVisible(both&&read_);ladder_->setVisible(read_);
        if(beside){
            const int graph=(w-Between)*39/100;
            climb_->setGeometry(0,top,graph,left);ladder_->setGeometry(graph+Between,top,w-graph-Between,left);
        }else if(both){
            const int graph=qBound(150,left*38/100,230);
            climb_->setGeometry(0,top,w,graph);ladder_->setGeometry(0,top+graph+Between,w,left-graph-Between);
        }else ladder_->setGeometry(0,top,w,left);
    }
    QWidget* overview_;
    std::array<merit::Holder*,3> holders_{};
    std::array<merit::Choice*,3> choices_{};
    merit::Holder* thread_;
    merit::Climb* climb_;
    merit::Ladder* ladder_;
    QTimer clock_;
    std::array<social::MeritPeriod,3> periods_;
    merit::Names names_;
    QString query_;
    qint64 now_{};
    int thread_at_{-1},chosen_{};
    bool read_{};
};
} // namespace pgn::ui
