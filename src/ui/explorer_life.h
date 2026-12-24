#pragma once
// The life of a block (Alex, 23 Dec 2026: "real time, from the back end, as the Mining tab"). Who hands in tickets on the
// left, the block in the middle, who is paid on the right, the chain below.
//   Live: the block being built. Every dot is a ticket of the node, in the colour of its status in tab 02. A dot flies only
//   when the node reports a change: a range handed in, an audit passed, a Gold, a payment. No fact, no movement.
//   Replay: a block already in the chain. Its own tickets, auditors, Gold and payments; the view says it is a replay, and
//   that the order inside one block is not recorded.
// The still picture says everything the movement says. Nothing is drawn again once the last dot has arrived, nor while the
// view is hidden, nor when the system asks for no animation.
#include "ui/audit_status_presentation.h"
#include "ui/gap_flow_motion.h"
#include "ui/gap_rosette.h"
#include "ui/render/chart_bubble.h"
#include <QApplication>
#include <QElapsedTimer>
#include <QHash>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QStyle>
#include <QTextDocument>
#include <QTimer>
#include <QToolTip>
#include <QVector>
#include <QWidget>
#include <cmath>
#include <functional>
#include <limits>

namespace pgn::ui {
struct BlockLife {
    // stage: the legend key of tab 02; passed: audits handed in; auditors: who handed them in; held: who holds one now
    struct Ticket { QString number,owner,stage;int passed{};QStringList auditors,held; };
    struct Payee { QString owner;qint64 coins{},audit{};int golds{},rosettes[3]{};bool waiting{}; };
    int height{};QString hash;bool live{};
    QString finder,ticket;double merit{std::nan("")};
    QVector<Ticket> tickets;QVector<Payee> payees;int inscribed[3]{};
    bool operator==(const BlockLife& o)const{return height==o.height&&hash==o.hash&&live==o.live&&tickets.size()==o.tickets.size()&&payees.size()==o.payees.size()&&finder==o.finder;}
};
// One thing the node said while the view was open.
struct LifeFact { QString text,link,owner;QColor color; };

class BlockLifeView final:public QWidget {
public:
    std::function<QString(const QString&)> name;       // a miner's name, or its address made short
    std::function<QString(qint64)> money,exact;  // as the scene writes it, and to the last digit on hover
    std::function<void(QString)> onLink;               // "m" script, "h" height
    QString mine;                                      // the script this Horizon mines with
    static constexpr int LeastHeight=160;  // below it the owner hides the scene: it never holds the window open
    explicit BlockLifeView(QWidget* parent=nullptr):QWidget(parent){
        setObjectName("pgn-explorer-life");setMouseTracking(true);setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Expanding);
        frame_.setTimerType(Qt::PreciseTimer);frame_.setInterval(FrameMs);connect(&frame_,&QTimer::timeout,this,[this]{++frames_;if(!moving())frame_.stop();update();});
    }
    static bool calm(){return QApplication::style()->styleHint(QStyle::SH_Widget_Animation_Duration)==0;}
    // A block of the chain. play: from its first ticket to its place in the chain; otherwise its still picture.
    void present(BlockLife life,bool play){life_=std::move(life);build();flights_.clear();pulse_.clear();sealed_=-1;end_=0;describe();if(play)replay();else{replaying_=false;frame_.stop();update();}}
    void replay(){
        flights_.clear();pulse_.clear();end_=0;if(life_.live)return;replaying_=!calm();if(calm()){update();return;}
        // One step after the other, as it happened: tickets, audits, Gold, payments, chain. Never two at the same time.
        clock_.start();qint64 at=150;const auto n=life_.tickets.size();const double step=n?std::min(110.,1000./double(n)):0.;
        for(int i=0;i<n;++i)fly(Lane,life_.tickets[i].owner,Block,{},stageColor("audits_passed"),at+qint64(step*i),800,3.2,"ticket");if(n)at+=qint64(step*double(n))+640;
        qint64 audits=0;for(int i=0;i<n;++i)for(int k=0;k<life_.tickets[i].auditors.size();++k){const auto start=at+qint64(step*(i+.5*k));fly(Lane,life_.tickets[i].auditors[k],Block,{},stageColor("audits_committed"),start,750,2.4,"audit");audits=start+640;}at=std::max(at,audits);
        if(!life_.finder.isEmpty()){fly(Lane,life_.finder,Block,{},QColor("#ffd700"),at,850,5.5,"gold");at+=850;}sealed_=at;at+=260;at=pay(at);
        fly(Block,{},Chain,{},QColor("#ffd700"),at,520,4,"chain");run();
    }
    // The block being built, as the node sees it now. What changed since the last look moves; the first look moves nothing.
    // Returns what changed, newest last.
    QVector<LifeFact> observe(BlockLife now){
        QVector<LifeFact> facts;const bool compare=life_.live&&seen_&&life_.height==now.height;
        QHash<QString,BlockLife::Ticket> before;if(life_.live)for(const auto& t:life_.tickets)before.insert(t.number,t);
        const auto was=std::move(life_);life_=std::move(now);const auto flownBefore=count_;life_.live=true;replaying_=false;build();describe();if(!clock_.isValid())clock_.start();const auto t0=clock_.elapsed();
        if(!was.live||!moving()){flights_.clear();pulse_.clear();sealed_=-1;}
        if(compare)for(const auto& t:life_.tickets){const auto old=before.constFind(t.number);const auto link="t"+t.number;const auto ticket="Ticket "+t.number;
            if(old==before.cend()){pulse_[t.number]=t0;facts<<LifeFact{t.stage=="reserved"?ticket+" reserved":t.stage=="assigned"?ticket+": its range is being computed":ticket+" seen for the first time",link,t.owner,stageColor(t.stage)};continue;}
            if(old->stage==t.stage&&old->passed==t.passed)continue;pulse_[t.number]=t0;
            const bool handed=rank(old->stage)<2&&rank(t.stage)>=2;if(handed){fly(Lane,t.owner,Block,{},stageColor("pending_audits"),t0,950,3.6,"ticket");facts<<LifeFact{ticket+": range finished, report handed in",link,t.owner,stageColor("pending_audits")};}
            else if(old->stage=="reserved"&&t.stage=="assigned")facts<<LifeFact{ticket+": its range is being computed",link,t.owner,stageColor(t.stage)};
            // Who did this one: an auditor that had not handed anything in at the last look. Unknown: said without a name, and nothing flies.
            auto who=t.auditors;for(const auto& a:old->auditors)who.removeOne(a);
            for(int k=old->passed;k<t.passed;++k){const auto by=who.value(k-old->passed);if(!by.isEmpty())fly(Lane,by,Block,{},stageColor("audits_committed"),t0,950,3,"audit");
                facts<<LifeFact{QString(k?"%1: second audit done":"%1: first audit done").arg(ticket),link,by,stageColor("audits_committed")};}
            if(t.stage=="audits_passed"&&old->stage!="audits_passed")facts<<LifeFact{ticket+": both audits passed, ready for the block",link,t.owner,stageColor(t.stage)};
            if(t.stage=="audits_assigned"&&old->stage=="pending_audits")facts<<LifeFact{ticket+": taken by an auditor",link,t.held.value(0),stageColor(t.stage)};
            if(t.stage=="audit_failed")facts<<LifeFact{ticket+": an audit does not match",link,t.owner,stageColor(t.stage)};}
        // Several changes in one answer follow each other: the eye reads one movement at a time.
        int moved=int(std::min<std::uint32_t>(count_-flownBefore,flights_.size()));
        // A crowd would be a cloud: an even sample of it flies. The counters and the list below give every one.
        if(moved>MostDots){QVector<Flight> some;const int first=int(flights_.size())-moved;for(int k=0;k<MostDots;++k)some<<flights_[first+k*moved/MostDots];flights_.resize(first);flights_+=some;moved=MostDots;}
        const double apart=moved>1?std::min(170.,2200./moved):0.;for(int k=0;k<moved;++k)flights_[flights_.size()-moved+k].start=t0+qint64(apart*k);
        seen_=true;if(calm()){flights_.clear();pulse_.clear();}run();return facts;
    }
    // The block just arrived: its Gold, its payments, its place in the chain. The live view goes on from there.
    void arrive(const BlockLife& block){
        life_=block;life_.live=false;build();describe();flights_.clear();pulse_.clear();replaying_=false;seen_=false;sealed_=-1;end_=0;if(calm()){update();return;}
        clock_.start();if(!life_.finder.isEmpty())fly(Lane,life_.finder,Block,{},QColor("#ffd700"),0,900,5.5,"gold");sealed_=900;const auto at=pay(1150);fly(Block,{},Chain,{},QColor("#ffd700"),at,520,4,"chain");run();
    }
    void forget(){seen_=false;}                         // the next look compares with nothing
    bool moving()const{return clock_.isValid()&&clock_.elapsed()<end_;}
    bool replaying()const{return replaying_&&moving();}
    int frames()const{return frames_;}
    const BlockLife& life()const{return life_;}
    static QColor stageColor(const QString& stage){return stage=="audits_committed"?auditStatusPresentation("committed").color:ticketStagePresentation(stage).color;}
    static int rank(const QString& stage){static const QStringList order{"reserved","assigned","pending_audits","audits_assigned","audits_committed","audits_passed"};return int(order.indexOf(stage));}
protected:
    void showEvent(QShowEvent* e)override{QWidget::showEvent(e);if(moving())frame_.start();}
    void hideEvent(QHideEvent* e)override{QWidget::hideEvent(e);frame_.stop();}
    void resizeEvent(QResizeEvent* e)override{QWidget::resizeEvent(e);build();}
    void leaveEvent(QEvent*)override{hover({});}
    void mouseMoveEvent(QMouseEvent* e)override{hover(linkAt(e->position()));{const auto tip=tipAt(e->position());setToolTip(Qt::mightBeRichText(tip)?Qt::convertFromPlainText(tip):tip);}}
    void mouseReleaseEvent(QMouseEvent* e)override{const auto link=linkAt(e->position());if(e->button()==Qt::LeftButton&&!link.isEmpty()&&onLink)onLink(link);}
    void paintEvent(QPaintEvent*)override{
        QElapsedTimer cost;cost.start();QPainter p(this);p.setRenderHint(QPainter::Antialiasing);p.setPen(QPen(QColor("#17434d"),1));p.setBrush(QColor("#061b22"));p.drawRoundedRect(QRectF(rect()).adjusted(.5,.5,-.5,-.5),8,8);
        if(!life_.height){p.setFont(ChartTextFont(14));p.setPen(QColor("#9fc4c4"));p.drawText(rect().adjusted(24,24,-24,-24),Qt::AlignCenter|Qt::TextWordWrap,empty_);return;}
        const auto now=clock_.isValid()?clock_.elapsed():std::numeric_limits<qint64>::max()/2;const bool moves=moving();
        // What each side is.
        p.setFont(ChartTextFont(12,true));p.setPen(QColor("#9fc4c4"));p.drawText(QRectF(14,8,left_.width(),18),Qt::AlignLeft|Qt::AlignVCenter,life_.live?"MINERS AT WORK":"TICKETS FROM");
        p.drawText(QRectF(right_.left(),8,right_.width(),18),Qt::AlignRight|Qt::AlignVCenter,life_.live?"PAID BY THIS BLOCK":"COINS TO");
        // The ribbons: as wide as the share they carry.
        double work=0,coins=0;for(const auto& l:lanes_)work+=l.tickets.size()+.5*l.audits;for(const auto& r:payees_)coins+=double(weight(r));
        for(const auto& l:lanes_){const double share=work>0?(double(l.tickets.size())+.5*l.audits)/work:0.;ribbon(p,l.box.right(),l.box.center().y(),block_.left(),portY(l.box.center().y()),share,QColor("#2f7d80"),hover_=="m"+l.owner);
            if(!life_.live&&l.owner==life_.finder)ribbon(p,l.box.right(),l.box.center().y(),block_.left(),portY(l.box.center().y()),0,QColor("#ffd700"),true);}
        for(const auto& r:payees_)ribbon(p,block_.right(),portY(r.box.center().y()),r.box.left(),r.box.center().y(),coins>0?double(weight(r))/coins:0.,life_.live?QColor("#5b6a4a"):QColor("#8d7b1e"),hover_=="m"+r.payee.owner);
        for(const auto& l:lanes_)drawLane(p,l,now,moves);
        for(const auto& r:payees_)drawPayee(p,r,now,moves);
        drawBlock(p,now,moves);drawChain(p,now,moves);
        if(moves)for(const auto& f:flights_){if(now<f.start||now>=f.start+f.ms)continue;const double u=double(now-f.start)/double(f.ms);const auto from=end(f.from,f.fromOwner,true),to=end(f.to,f.toOwner,false);
            const auto at=livingFlowPoint(from,to,u,f.seed,double(now)/1000.,16.),tail=livingFlowPoint(from,to,std::max(0.,u-.06),f.seed,double(now)/1000.,16.);
            auto glow=f.color;glow.setAlpha(60);p.setPen(QPen(glow,f.radius*1.3,Qt::SolidLine,Qt::RoundCap));p.drawLine(tail,at);p.setPen(Qt::NoPen);p.setBrush(glow);p.drawEllipse(at,f.radius*2.1,f.radius*2.1);p.setBrush(f.color);p.drawEllipse(at,f.radius,f.radius);}
        paintNs_=cost.nsecsElapsed();
    }
public:
    void setEmptyText(const QString& text){empty_=text;update();}
    qint64 paintNs()const{return paintNs_;}
private:
    static constexpr int MostDots=24;static constexpr int FrameMs=33;                    // the rhythm of the Mining tab
    enum End{Lane,Payee,Block,Chain};
    struct Flight { End from,to;QString fromOwner,toOwner;QColor color;qint64 start;int ms;double radius,seed;QByteArray what; };
    struct LaneBox { QString owner;QVector<int> tickets;int audits{};QRectF box;int more{}; };
    struct PayeeBox { BlockLife::Payee payee;QRectF box;int more{}; };
    static double weight(const PayeeBox& r){return r.payee.waiting?1.:r.payee.coins>0?double(r.payee.coins):double(r.payee.rosettes[0]*16+r.payee.rosettes[1]*4+r.payee.rosettes[2]);}
    QString nameOf(const QString& owner)const{const auto text=name?name(owner):owner.left(10);return owner==mine&&!mine.isEmpty()?text+QStringLiteral(" · You"):text;}
    void fly(End from,const QString& a,End to,const QString& b,const QColor& color,qint64 start,int ms,double radius,const char* what){
        Flight f{from,to,a,b,color,start,ms,radius,flowSeed(std::uint32_t(++count_*2654435761u)),what};flights_.append(f);if(flights_.size()>600)flights_.removeFirst();}
    qint64 pay(qint64 at){
        // At most a dozen dots a miner, in the colours it received; the sum itself is never split nor invented.
        qint64 last=at;int row=0;for(const auto& r:life_.payees){QVector<QColor> dots;for(int i=0;i<std::min(3,r.golds);++i)dots<<QColor("#ffd700");const MeritTier tiers[]{MeritTier::Silver,MeritTier::Bronze,MeritTier::NearMiss};
            for(int c=0;c<3;++c)for(int i=0;i<std::min(4,r.rosettes[c]);++i)dots<<meritColor(tiers[c]);if(r.audit>0)dots<<stageColor("audits_committed");
            for(int i=0;i<dots.size();++i){const auto start=at+row*70+i*70;fly(Block,{},Payee,r.owner,dots[i],start,760,3.4,"coin");last=std::max(last,start+760);}++row;if(row>40)break;}
        return last;
    }
    void run(){end_=0;for(const auto& f:flights_)end_=std::max(end_,f.start+f.ms);for(const auto t:pulse_)end_=std::max(end_,t+PulseMs);if(sealed_>=0)end_=std::max(end_,sealed_+700);if(moving()&&isVisible())frame_.start();update();}
    // Where everything stands, for this size.
    void build(){
        lanes_.clear();payees_.clear();const double w=width(),h=height();const double side=std::clamp(w*.30,150.,360.),card=std::clamp(w*.24,150.,236.);const double top=28,bottom=h-44;
        left_=QRectF(12,top,side,std::max(20.,bottom-top));right_=QRectF(w-12-side,top,side,left_.height());const double height=std::min(168.,left_.height());block_=QRectF((w-card)/2,top+(left_.height()-height)/2,card,height);
        QHash<QString,int> at;const auto lane=[&](const QString& owner)->LaneBox&{if(!at.contains(owner)){at.insert(owner,int(lanes_.size()));LaneBox l;l.owner=owner;lanes_.append(l);}return lanes_[at[owner]];};
        for(int i=0;i<life_.tickets.size();++i){lane(life_.tickets[i].owner).tickets.append(i);for(const auto& a:life_.tickets[i].auditors+life_.tickets[i].held)if(!a.isEmpty())++lane(a).audits;}
        if(!life_.live&&!life_.finder.isEmpty())lane(life_.finder);
        std::stable_sort(lanes_.begin(),lanes_.end(),[this](const LaneBox& a,const LaneBox& b){const bool x=a.owner==life_.finder&&!life_.live,y=b.owner==life_.finder&&!life_.live;return x!=y?x:a.tickets.size()!=b.tickets.size()?a.tickets.size()>b.tickets.size():a.audits>b.audits;});
        for(const auto& one:life_.payees){PayeeBox b;b.payee=one;payees_.append(b);}
        fold(lanes_,[](LaneBox& into,const LaneBox& l){into.tickets+=l.tickets;into.audits+=l.audits;into.owner.clear();});
        fold(payees_,[](PayeeBox& into,const PayeeBox& r){into.payee.coins+=r.payee.coins;into.payee.audit+=r.payee.audit;into.payee.golds+=r.payee.golds;for(int c=0;c<3;++c)into.payee.rosettes[c]+=r.payee.rosettes[c];into.payee.owner.clear();});
        place(lanes_,left_);place(payees_,right_);update();
    }
    static constexpr double RowHeight=42,RowGap=4;
    // More miners than there is room for: the last box holds all the others, and says how many.
    template<class T,class Join> void fold(QVector<T>& rows,Join join)const{const int room=std::max(1,int((left_.height()+RowGap)/(RowHeight+RowGap)));if(rows.size()<=room)return;T last=rows[room-1];for(int i=room;i<rows.size();++i)join(last,rows[i]);last.more=int(rows.size())-room+1;if(last.more==1)last.more=0;rows.resize(room);rows[room-1]=last;}
    template<class T> static void place(QVector<T>& rows,const QRectF& area){const double total=double(rows.size())*(RowHeight+RowGap)-RowGap;double y=area.top()+std::max(0.,(area.height()-total)/2);for(auto& r:rows){r.box=QRectF(area.left(),y,area.width(),std::min(RowHeight,area.height()));y+=RowHeight+RowGap;}}
    double portY(double y)const{return block_.height()<=36?block_.center().y():std::clamp(y,block_.top()+18,block_.bottom()-18);}
    static void ribbon(QPainter& p,double x1,double y1,double x2,double y2,double share,QColor color,bool strong){
        QPainterPath path(QPointF(x1,y1));const double mid=(x1+x2)/2;path.cubicTo(mid,y1,mid,y2,x2,y2);color.setAlpha(strong?190:105);p.setBrush(Qt::NoBrush);p.setPen(QPen(color,1.4+share*13,Qt::SolidLine,Qt::FlatCap));p.drawPath(path);
    }
    QPointF end(End kind,const QString& owner,bool leaving)const{
        if(kind==Block)return QPointF(leaving?block_.right()-6:block_.left()+10,block_.center().y());if(kind==Chain)return chain_.isEmpty()?block_.center():chain_.first().center();
        if(kind==Lane){for(const auto& l:lanes_)if(l.owner==owner)return QPointF(l.box.right(),l.box.center().y());return lanes_.isEmpty()||!lanes_.last().more?QPointF(left_.right(),left_.center().y()):QPointF(lanes_.last().box.right(),lanes_.last().box.center().y());}
        for(const auto& r:payees_)if(r.payee.owner==owner)return QPointF(r.box.left(),r.box.center().y());return payees_.isEmpty()?QPointF(right_.left(),right_.center().y()):QPointF(payees_.last().box.left(),payees_.last().box.center().y());
    }
    // Before its first dot arrives, what a block pays or holds is only outlined: a figure is shown whole or dim, never partly.
    bool arrived(End to,const QString& owner,const char* what,qint64 now,bool moves)const{if(!moves)return true;bool any=false;for(const auto& f:flights_)if(f.to==to&&f.toOwner==owner&&f.what==what){any=true;if(now>=f.start+f.ms)return true;}return !any;}
    void box(QPainter& p,const QRectF& r,bool lit,const QColor& edge)const{p.setPen(QPen(lit?QColor("#69efc5"):edge,1));p.setBrush(QColor("#0a2830"));p.drawRoundedRect(r.adjusted(.5,.5,-.5,-.5),7,7);}
    void drawLane(QPainter& p,const LaneBox& l,qint64 now,bool moves)const{
        box(p,l.box,!l.owner.isEmpty()&&hover_=="m"+l.owner,QColor("#17434d"));const auto in=l.box.adjusted(10,3,-10,-3);const bool finder=!life_.live&&l.owner==life_.finder&&!l.owner.isEmpty();
        double room=in.width();if(finder){gapRosetteIcon(MeritTier::Gold,false).paint(&p,QRect(int(in.right())-16,int(in.center().y())-9,16,19));room-=22;}
        p.setFont(ChartTextFont(13));p.setPen(QColor(l.more?"#9fc4c4":"#e8fffb"));p.drawText(QRectF(in.left(),in.top(),room,18),Qt::AlignLeft|Qt::AlignVCenter,p.fontMetrics().elidedText(l.more?QString("%1 other miners").arg(l.more):nameOf(l.owner),Qt::ElideMiddle,int(room)));
        if(!life_.live){QStringList said;if(l.tickets.size())said<<QString("%1 ticket%2").arg(l.tickets.size()).arg(l.tickets.size()>1?"s":"");if(l.audits)said<<QString("%1 audit%2").arg(l.audits).arg(l.audits>1?"s":"");if(finder)said.prepend("found the Gold");
            p.setFont(ChartTextFont(12));p.setPen(QColor(finder?"#e6cf5a":"#9fc4c4"));p.drawText(QRectF(in.left(),in.top()+18,room,17),Qt::AlignLeft|Qt::AlignVCenter,p.fontMetrics().elidedText(said.join(" · "),Qt::ElideRight,int(room)));return;}
        if(l.tickets.isEmpty()){p.setFont(ChartTextFont(12));p.setPen(QColor("#9fc4c4"));p.drawText(QRectF(in.left(),in.top()+18,in.width(),17),Qt::AlignLeft|Qt::AlignVCenter,QString(l.audits==1?"%1 audit":"%1 audits").arg(l.audits));return;}
        // One dot per ticket; the ones that do not fit are counted.
        const double size=8,gap=4;const int fits=std::max(1,int((in.width()-34)/(size+gap)));const int n=int(l.tickets.size());const int shown=n<=fits?n:fits;
        for(int i=0;i<shown;++i){const auto& t=life_.tickets[l.tickets[i]];const QRectF dot(in.left()+i*(size+gap),in.top()+22,size,size);const auto color=stageColor(t.stage);const auto pulse=pulse_.constFind(t.number);
            if(moves&&pulse!=pulse_.cend()&&now>=*pulse&&now<*pulse+PulseMs){const double u=double(now-*pulse)/PulseMs;auto ring=color;ring.setAlpha(int(200*(1-u)));p.setPen(QPen(ring,1.6));p.setBrush(Qt::NoBrush);p.drawEllipse(dot.center(),5+u*10,5+u*10);}
            // As in tab 02: hollow while an auditor holds it, filled once there is something to show.
            if(t.stage=="audits_assigned"||t.stage=="reserved"){p.setPen(QPen(color,1.6));p.setBrush(Qt::NoBrush);p.drawEllipse(dot.adjusted(1,1,-1,-1));}else{p.setPen(Qt::NoPen);p.setBrush(color);p.drawEllipse(dot);}}
        if(n>shown){p.setFont(ChartTextFont(12));p.setPen(QColor("#9fc4c4"));p.drawText(QRectF(in.left()+shown*(size+gap),in.top()+17,40,18),Qt::AlignLeft|Qt::AlignVCenter,QString("+%1").arg(n-shown));}
    }
    void drawPayee(QPainter& p,const PayeeBox& r,qint64 now,bool moves)const{
        const bool here=life_.live||arrived(Payee,r.payee.owner,"coin",now,moves);p.save();p.setOpacity(here?1.:.32);box(p,r.box,!r.payee.owner.isEmpty()&&hover_=="m"+r.payee.owner,r.payee.golds?QColor("#5d5215"):QColor("#17434d"));const auto in=r.box.adjusted(10,3,-10,-3);
        p.setFont(ChartTextFont(13));const auto coins=r.payee.coins>0&&money?money(r.payee.coins):QString();const double sum=coins.isEmpty()?0:p.fontMetrics().horizontalAdvance(coins)+10;
        // The sum is whole or not there: a cut sum is a wrong sum. Its exact value is in the table above.
        const bool fits=sum<in.width()*.68;const double room=in.width()-(fits?sum:0);p.setPen(QColor(r.more?"#9fc4c4":"#e8fffb"));
        p.drawText(QRectF(in.left(),in.top(),room,18),Qt::AlignLeft|Qt::AlignVCenter,p.fontMetrics().elidedText(r.payee.waiting&&r.payee.owner.isEmpty()?QString(p.fontMetrics().horizontalAdvance("Who finds the Gold")<=room?"Who finds the Gold":"Its finder"):r.more?QString("%1 other miners").arg(r.more):nameOf(r.payee.owner),Qt::ElideMiddle,int(room)));
        if(fits){p.setPen(QColor(r.payee.golds?"#ffd700":"#e8fffb"));p.drawText(QRectF(in.left(),in.top(),in.width(),18),Qt::AlignRight|Qt::AlignVCenter,coins);}
        double x=in.left();const double y=in.top()+18;p.setFont(ChartTextFont(12));const auto put=[&](const QIcon& icon,const QString& text){if(x>in.right()-20)return;icon.paint(&p,QRect(int(x),int(y),14,17));x+=16;p.setPen(QColor("#9fc4c4"));p.drawText(QRectF(x,y,70,17),Qt::AlignLeft|Qt::AlignVCenter,text);x+=p.fontMetrics().horizontalAdvance(text)+9;};
        if(r.payee.golds)put(gapRosetteIcon(MeritTier::Gold,false),"Gold");const MeritTier tiers[]{MeritTier::Silver,MeritTier::Bronze,MeritTier::NearMiss};for(int c=0;c<3;++c)if(r.payee.rosettes[c])put(gapRosetteIcon(tiers[c],false),QString::number(r.payee.rosettes[c]));
        if(r.payee.audit>0){p.setPen(stageColor("audits_committed"));p.drawText(QRectF(x,y,90,17),Qt::AlignLeft|Qt::AlignVCenter,"audit pay");}
        p.restore();
    }
    void drawBlock(QPainter& p,qint64 now,bool moves)const{
        const bool sealed=!life_.live&&(!moves||sealed_<0||now>=sealed_);const QRectF b=block_;
        if(moves&&sealed_>=0&&now>=sealed_&&now<sealed_+700){const double u=double(now-sealed_)/700.;QColor ring("#ffd700");ring.setAlpha(int(170*(1-u)));p.setPen(QPen(ring,3));p.setBrush(Qt::NoBrush);p.drawRoundedRect(b.adjusted(-u*16,-u*16,u*16,u*16),12+u*8,12+u*8);}
        p.setPen(QPen(QColor(sealed?"#c9a800":"#3fb89a"),1.4,sealed?Qt::SolidLine:Qt::DashLine));p.setBrush(QColor(sealed?"#1b1c0c":"#0a2830"));p.drawRoundedRect(b,10,10);
        const auto in=b.adjusted(12,8,-12,-8);double y=in.top();const auto line=[&](const QString& text,const QColor& ink,int px,bool strong,double tall){p.setFont(ChartTextFont(px,strong));p.setPen(ink);p.drawText(QRectF(in.left(),y,in.width(),tall),Qt::AlignHCenter|Qt::AlignVCenter,p.fontMetrics().elidedText(text,Qt::ElideRight,int(in.width())));y+=tall;};
        line(QString("Block %1").arg(life_.height),QColor("#e8fffb"),15,true,22);
        if(life_.live){int searching=0,handed=0,passed=0,ready=0;for(const auto& t:life_.tickets){const int r=rank(t.stage);searching+=r==0||r==1;if(r<2)continue;const bool done=r==5;  // two reports handed in are not yet two audits passed
                ready+=done;handed+=!done;if(!done)passed+=t.passed;}
            line("being built",QColor("#69efc5"),12,false,18);y+=6;const auto row=[&](const QString& key,const QString& text){if(y+19>in.bottom()+4)return;p.setFont(ChartTextFont(12));p.setPen(Qt::NoPen);p.setBrush(stageColor(key));p.drawEllipse(QRectF(in.left()+2,y+5,8,8));p.setPen(QColor("#e8fffb"));p.drawText(QRectF(in.left()+17,y,in.width()-17,18),Qt::AlignLeft|Qt::AlignVCenter,p.fontMetrics().elidedText(text,Qt::ElideRight,int(in.width()-17)));y+=20;};
            row("assigned",QString("%1 searching").arg(searching));{const auto whole=QString("%1 in audit · %2 of %3 done").arg(handed).arg(passed).arg(handed*2);p.setFont(ChartTextFont(12));row("audits_assigned",handed&&p.fontMetrics().horizontalAdvance(whole)<=in.width()-17?whole:QString("%1 in audit").arg(handed));}row("audits_committed",QString("%1 ready").arg(ready));
            line("waits for its Gold",QColor("#9fc4c4"),12,false,20);return;}
        const double middle=in.top()+22;const bool gold=!life_.finder.isEmpty()&&(!moves||sealed_<0||now>=sealed_-60);
        if(!life_.finder.isEmpty()){const QRect icon(int(in.center().x())-15,int(middle)+2,30,36);p.save();p.setOpacity(gold?1.:.18);gapRosetteIcon(MeritTier::Gold,false).paint(&p,icon);p.restore();y=middle+40;if(std::isfinite(life_.merit))line(gold?QString("merit %1").arg(life_.merit,0,'f',3):QString("no Gold yet"),QColor(gold?"#ffd700":"#6f9296"),13,true,20);}
        const int n=int(life_.tickets.size());int in_=n;if(moves&&replaying_){in_=0;for(const auto& f:flights_)in_+=f.what=="ticket"&&now>=f.start+f.ms;}
        if(y+18<=in.bottom()+4)line(!n?QString("no ticket settled"):in_<n?QString("%1 of %2 tickets").arg(in_).arg(n):QString("%1 ticket%2 settled").arg(n).arg(n>1?"s":""),QColor("#9fc4c4"),12,false,18);
        const int waiting=life_.inscribed[0]+life_.inscribed[1]+life_.inscribed[2];if(waiting&&y+18<=in.bottom()+4)line(QString("%1 rosettes inscribed").arg(waiting),QColor("#9fc4c4"),12,false,18);
    }
    // What waits is on the left of the line, what is in the chain on its right, the newest first: the way mempool.space
    // shows a chain, and the way the list on the left of this page reads from top to bottom.
    void drawChain(QPainter& p,qint64 now,bool moves)const{
        auto& chain=const_cast<BlockLifeView*>(this)->chain_;chain.clear();const double y=height()-34.,tall=26,gap=14,wide=62;const int count=std::clamp(int((width()-60)/(wide+gap)),2,9);const int n=std::min(count,life_.height+1);
        double x=(width()-(n*wide+(n-1)*gap))/2;const bool there=!life_.live&&arrived(Chain,{},"chain",now,moves);p.setFont(ChartTextFont(12));const auto line=[&](double at){p.setPen(QPen(QColor("#9fc4c4"),1.4,Qt::DashLine));p.drawLine(QPointF(at,y-5),QPointF(at,y+tall+5));};
        if(!life_.live)line(x-gap/2);
        for(int i=0;i<n;++i){const int h=life_.height-i;const bool pending=!i&&(life_.live||!there);const QRectF one(x,y,wide,tall);chain.append(one);
            if(i&&!(i==1&&life_.live)){p.setPen(QPen(QColor(i==1&&!there?"#23474b":"#3f8f8a"),2,i==1&&!there?Qt::DotLine:Qt::SolidLine));p.drawLine(QPointF(x-gap+1,y+tall/2),QPointF(x-1,y+tall/2));}
            if(i==1&&life_.live)line(x-gap/2);
            p.setPen(QPen(QColor(hover_==QString("h%1").arg(h)?"#69efc5":pending?"#3fb89a":!i?"#c9a800":"#256573"),1.2,pending?Qt::DashLine:Qt::SolidLine));p.setBrush(QColor(!i&&!pending?"#1b1c0c":"#0a2830"));p.drawRoundedRect(one,6,6);
            p.setPen(QColor(pending?"#69efc5":!i?"#ffd700":"#9fc4c4"));p.drawText(one,Qt::AlignCenter,QString::number(h));x+=wide+gap;}
    }
    QString linkAt(const QPointF& at)const{
        for(const auto& l:lanes_)if(!l.owner.isEmpty()&&!l.more&&l.box.contains(at))return "m"+l.owner;for(const auto& r:payees_)if(!r.payee.owner.isEmpty()&&!r.more&&r.box.contains(at))return "m"+r.payee.owner;
        for(int i=0;i<chain_.size();++i)if(chain_[i].contains(at)){return i?QString("h%1").arg(life_.height-i):QString();}return {};
    }
    QString tipAt(const QPointF& at)const{
        for(const auto& l:lanes_)if(l.box.contains(at)){if(!life_.live)return QString("%1\n%2 tickets of this block, %3 of its audits").arg(l.more?QString("%1 other miners").arg(l.more):nameOf(l.owner)).arg(l.tickets.size()).arg(l.audits);
                QHash<QString,int> by;for(const int i:l.tickets)++by[life_.tickets[i].stage];QStringList lines{l.more?QString("%1 other miners").arg(l.more):nameOf(l.owner)};for(const auto& s:ticketStageLegend())if(by.value(s.key))lines<<QString("%1: %2").arg(s.text).arg(by[s.key]);if(l.audits)lines<<QString("Audits of other tickets, held or handed in: %1").arg(l.audits);return lines.join('\n');}
        for(const auto& r:payees_)if(r.box.contains(at)){if(r.payee.waiting)return r.payee.owner.isEmpty()?QString("The next Gold pays the miner who finds it"):QString("Rosettes the last block inscribed: the next Gold pays them");
                return QString("%1\nreceived %2 from this block").arg(r.more?QString("%1 other miners").arg(r.more):nameOf(r.payee.owner),exact?exact(r.payee.coins):QString());}
        if(block_.contains(at))return life_.live?QString("The next block. It exists once a miner finds a Gold: it then settles the tickets whose two audits passed, and pays the rosettes of the block before it."):QString("Block %1: the tickets it settled come in on the left, the coins it pays leave on the right").arg(life_.height);
        return {};
    }
    void hover(const QString& link){if(link==hover_)return;hover_=link;setCursor(link.isEmpty()?Qt::ArrowCursor:Qt::PointingHandCursor);update();}
    void describe(){setAccessibleName(life_.live?QString("Block %1 being built: %2 tickets in progress").arg(life_.height).arg(life_.tickets.size()):QString("Block %1: %2 tickets settled, %3 miners paid").arg(life_.height).arg(life_.tickets.size()).arg(life_.payees.size()));}
    static constexpr qint64 PulseMs=1100;
    BlockLife life_;QVector<LaneBox> lanes_;QVector<PayeeBox> payees_;QVector<QRectF> chain_;QVector<Flight> flights_;QHash<QString,qint64> pulse_;QRectF left_,right_,block_;
    QTimer frame_;QElapsedTimer clock_;qint64 end_{},sealed_{-1},paintNs_{};int frames_{};std::uint32_t count_{};bool replaying_{},seen_{};QString hover_,empty_;
};
} // namespace pgn::ui
