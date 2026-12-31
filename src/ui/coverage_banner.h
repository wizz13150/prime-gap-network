#pragma once
#include "ui/motion_marks.h"
#include "ui/scientific_coverage_presentation.h"
#include <QFontMetrics>
#include <QHelpEvent>
#include <QLabel>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QToolTip>
#include <QVector>
namespace pgn::ui {
// The band on top of Network work (Alex, 20 Dec 2026): the whole domain, one box per bit length, then the range under
// way, then the ticket counters. Without a verified summary it stays a plain label that says so.
class CoverageBanner final:public QLabel {
    ScientificCoveragePresentation coverage_;
    static QFont text(int pixels,int weight=QFont::Normal){QFont font("Segoe UI");font.setPixelSize(pixels);font.setWeight(QFont::Weight(weight));return font;}
    // The figures of the first tab's dials.
    static QFont figure(int pixels){QFont font("Consolas");font.setStyleHint(QFont::Monospace);font.setPixelSize(pixels);font.setWeight(QFont::Bold);return font;}
    static constexpr const char* Title="#69d9d0";
    static constexpr const char* Quiet="#86aeb1";
    static constexpr const char* Bright="#eefaf6";
    static int wide(const QFont& font,const QString& value){return QFontMetrics(font).horizontalAdvance(value);}
    static int put(QPainter& p,int x,int baseline,const QString& value,const QFont& font,const char* ink){
        p.setFont(font);p.setPen(QColor(ink));p.drawText(x,baseline,value);return x+wide(font,value);
    }
    static QFont heading(){auto font=text(11,QFont::DemiBold);font.setLetterSpacing(QFont::AbsoluteSpacing,.7);return font;}
    static QPainterPath rounded(const QRectF& box,double radius){QPainterPath path;path.addRoundedRect(box,radius,radius);return path;}
    struct Fact{QString name,value;};
    // A quiet word, then its bright figure. side: 0 left, 1 centred, 2 right.
    static void fact(QPainter& p,int x,int width,int side,const Fact& said){
        const auto name=text(11),value=text(12,QFont::DemiBold);const int space=said.name.isEmpty()?0:6;
        const int full=wide(name,said.name)+space+wide(value,said.value);
        const int from=side==0?x:side==1?x+(width-full)/2:x+width-full;
        put(p,put(p,from,FactLine,said.name,name,Quiet)+space,FactLine,said.value,value,Bright);
    }
    // What fits: all three, the two ends, or the last one alone.
    static int factWide(const Fact& f){return wide(text(11),f.name)+6+wide(text(12,QFont::DemiBold),f.value);}
    static bool fits(int width,const Fact& left,const Fact& middle,const Fact& right){return 2*std::max(factWide(left),factWide(right))+factWide(middle)+36<=width;}
    static void facts(QPainter& p,int x,int width,const Fact& left,const Fact& middle,const Fact& right){
        if(fits(width,left,middle,right)){fact(p,x,width,0,left);fact(p,x,width,1,middle);fact(p,x,width,2,right);}
        else if(factWide(left)+factWide(middle)+18<=width){fact(p,x,width,0,left);fact(p,x,width,2,middle);}
        else fact(p,x,width,0,middle);
    }
    static void head(QPainter& p,int x,int width,const QString& title,const QString& note,const QString& percent){
        const int side=wide(figure(17),percent);put(p,x+width-side,HeadLine+1,percent,figure(17),Bright);
        const int end=put(p,x,HeadLine,title,heading(),Title),noted=wide(text(11),note);
        if(end+20+noted+8+side<=x+width)put(p,x+width-side-8-noted,HeadLine,note,text(11),Quiet);
    }
    static constexpr int HeadLine=20,BarTop=28,BarHeight=15,FactLine=58;
public:
    static constexpr int BandHeight=68;
    // Laid over its figure: one click opens the first missing ticket in the table (24 Dec 2026).
    QPushButton* const openFirst=new QPushButton(this);
    QString firstMissing()const{return coverage_.available?coverage_.firstMissing:QString{};}
    // The first missing ticket is confirmed (24A, the missing piece): the tickets around it, one box each, as the node gave
    // them before and now. Their boxes take the place of the bar while its piece falls in and the front glides over all
    // that was done already, up to the next hole.
    struct Piece{qint64 first{};QVector<bool> was,now;};
    static constexpr int PieceMs=3600;
    void tell(const Piece& piece){told_=piece;}
    bool telling()const{return story_&&motion_.moving();}
    explicit CoverageBanner(QWidget* parent=nullptr):QLabel(parent){
        setFixedHeight(BandHeight);setAlignment(Qt::AlignCenter);setText("The progress of the search shows here as soon as the node gives it");
        motion_.onStep=[this]{if(!motion_.moving())update();else if(!pace_.skip(motion_))update(movingPart());};
        setStyleSheet("QLabel#pgn-scientific-coverage{font:13px 'Segoe UI';color:#9fc4c4;background:transparent;border:0;}");
        openFirst->setObjectName("pgn-first-missing-ticket");openFirst->setCursor(Qt::PointingHandCursor);openFirst->setEnabled(false);openFirst->hide();
        openFirst->setStyleSheet("QPushButton{background:transparent;border:1px solid transparent;border-radius:7px;padding:0;min-width:0;min-height:0;} QPushButton:hover:enabled{border-color:#b78c42;background:rgba(243,198,107,18);} QPushButton:pressed{background:rgba(243,198,107,40);} QPushButton:focus{border-color:#69efc5;}");
    }
    void present(const ScientificCoveragePresentation& coverage){
        // Tickets confirmed since the last reading (Alex, 24 Dec 2026, choice 24A): their digits roll and the bar of the
        // window slides to its new end. The first reading, another window or a shorter chain take their place at once.
        const bool sameRange=coverage.rangeStart==coverage_.rangeStart&&coverage_.rangeTickets>=0;
        const bool grew=coverage_.available&&coverage.available&&(coverage.confirmedTickets>coverage_.confirmedTickets||(sameRange&&coverage.rangeTickets>coverage_.rangeTickets));
        const bool same=coverage_.available&&coverage.available&&coverage.confirmedTickets==coverage_.confirmedTickets&&coverage.firstMissing==coverage_.firstMissing&&coverage.rangeStart==coverage_.rangeStart&&coverage.rangeTickets==coverage_.rangeTickets;
        if(!same){motion_.finish();story_=false;}
        if(grew){before_=coverage_;if(!sameRange||coverage.rangeDone<before_.rangeDone)before_.rangeDone=coverage.rangeDone;}
        const auto told=std::exchange(told_,Piece{});
        if(grew&&told.first>0&&told.was.size()==told.now.size()&&!told.now.isEmpty()){
            const auto from=before_.firstMissing.toLongLong(),to=coverage.firstMissing.toLongLong();
            // Only when the boxes say what the counters say: all done up to the next hole, and the hole empty.
            const auto last=told.first+told.now.size();
            story_=to>from&&from>=told.first&&from<last&&!told.was[from-told.first]&&(to>=last||!told.now[to-told.first]);
            for(auto k=from;story_&&k<std::min<qint64>(to,last);++k)story_=told.now[k-told.first];
            if(story_)piece_=told;
        }
        coverage_=coverage;setText(coverage.text);setAccessibleDescription(coverage.text);placeFirst();update();
        if(grew)motion_.play(length(),QEasingCurve::Linear);
    }
    // What each part shows, in plain words and nothing else (Alex, 20 Dec 2026).
    QString explain(int x)const{
        if(!coverage_.available)return coverage_.tooltip;
        const auto at=places();
        if(x<at.range-Gap/2)return "The whole search, one box per number size, from 68 to 95 bits.\nA box fills up as its numbers are searched in a row, with no hole.";
        if(!at.counters||x<at.tickets-Gap/2)return "The quint being searched now: 1e18 numbers, "+QString::number(coverage_.rangeTotal)+" tickets. Each box fills up as the tickets of its part are confirmed.\nThe amber line stands on the first ticket still missing.";
        if(x<at.tickets+at.counters/2)return "Tickets whose range is searched and audited, written in the chain.";
        return "The lowest ticket not confirmed yet.\nTickets are drawn at random, so later ones may already be confirmed.";
    }
protected:
    void resizeEvent(QResizeEvent* event)override{QLabel::resizeEvent(event);placeFirst();}
    bool event(QEvent* event)override{
        if(event->type()!=QEvent::ToolTip)return QLabel::event(event);
        const auto* help=static_cast<QHelpEvent*>(event);QToolTip::showText(help->globalPos(),explain(help->pos().x()),this);return true;
    }
    void paintEvent(QPaintEvent* event)override{
        {
            QPainter p(this);p.setRenderHint(QPainter::Antialiasing);
            const QRectF frame=QRectF(rect()).adjusted(.5,.5,-.5,-.5);QLinearGradient depth(frame.topLeft(),frame.bottomLeft());
            depth.setColorAt(0,QColor("#06262b"));depth.setColorAt(1,QColor("#041a20"));
            p.setPen(QColor("#1f5a5c"));p.setBrush(depth);p.drawRoundedRect(frame,9,9);
            if(coverage_.available){
                const auto [left,range,right,tickets,counters]=places();
                if(event->region().intersects(QRect(0,0,range-Gap/2,height())))drawDomain(p,Margin,left);
                drawRange(p,range,right);
                const auto rule=[&](int x){QLinearGradient line(x,8,x,height()-8);line.setColorAt(0,QColor(44,107,102,0));line.setColorAt(.5,QColor(62,140,134,170));line.setColorAt(1,QColor(44,107,102,0));p.fillRect(QRect(x,8,1,height()-16),line);};
                rule(range-Gap/2);
                if(counters){
                    rule(tickets-Gap/2);
                    const auto cell=[&](int x,const QString& title,const QString& value,const char* ink,const QString& old,double rolled){
                        // A billion tickets fits at full size; beyond, the figure shrinks rather than being cut (Alex, 20 Dec 2026).
                        int size=25;while(size>11&&wide(figure(size),value)>counters/2-14)--size;
                        put(p,x,HeadLine,title,heading(),ink);
                        if(rolled>=1||old==value){put(p,x,52,value,figure(size),Bright);return;}
                        p.setFont(figure(size));const QFontMetricsF metrics(p.font());
                        motion::rollText(p,QRectF(x,52-metrics.ascent(),counters/2,metrics.height()),old,value,rolled,QColor(Bright));};
                    cell(tickets,"CONFIRMED TICKETS",QString::number(coverage_.confirmedTickets),Title,QString::number(before_.confirmedTickets),turned(FillAt));
                    cell(tickets+counters/2,"FIRST MISSING TICKET",coverage_.firstMissing,"#f3c66b",before_.firstMissing,turned(ThereAt));
                }
                return;
            }
        }
        QLabel::paintEvent(event);
    }
private:
    static constexpr int Margin=18,Gap=48,Roll=400,Glide=900;
    ScientificCoveragePresentation before_;motion::Motion motion_{this};motion::Pace pace_;
    // The bar of the window until it stands, and the two counters while their digits roll.
    QRegion movingPart()const{
        const auto at=places();const double ms=motion_.at()*length();
        QRegion part(at.range-6,BarTop-6,at.right+12,story_?height()-BarTop+4:BarHeight+12);
        const auto rolls=[&](int from){return story_?ms>from-40&&ms<from+Roll+80:ms<Roll+80;};
        if(at.counters&&rolls(FillAt))part+=QRect(at.tickets,HeadLine+6,at.counters/2,height()-HeadLine-8);
        if(at.counters&&rolls(ThereAt))part+=QRect(at.tickets+at.counters/2,HeadLine+6,at.counters/2,height()-HeadLine-8);
        return part;
    }
    static constexpr int FillAt=620,LeaveAt=1350,ThereAt=2100; // the piece falls in, the front leaves, the front is there
    Piece told_,piece_;bool story_{};
    int length()const{return story_?PieceMs:Glide;}
    double turned(int from)const{return motion::part(motion_.at()*length(),story_?from:0,(story_?from:0)+Roll);}
    // The boxes of the tickets around the piece, over the place of the bar.
    void drawPiece(QPainter& p,int x,int width,double ms)const{
        const int n=int(piece_.now.size());const auto from=before_.firstMissing.toLongLong()-piece_.first,to=std::min<qint64>(coverage_.firstMissing.toLongLong()-piece_.first,n);
        const double step=double(width+2)/n;const QColor amber("#f3c66b"),mint("#69efc5"),done("#2aa587"),pale("#e6fff6");
        const double front=motion::between(double(from),double(to),motion::eased(motion::standard(),motion::part(ms,LeaveAt,ThereAt+150)));
        for(int i=0;i<n;++i){
            const QRectF box(x+i*step+.5,BarTop+.5,std::max(1.,step-3),BarHeight-1);const auto shape=rounded(box,2.5);
            p.fillPath(shape,QColor("#0a2c33"));
            const bool piece=i==from;
            const double u=!piece_.now[i]?0:piece_.was[i]&&!piece?1:motion::soft(motion::part(ms,FillAt,FillAt+420));
            if(u>0){
                // It lights up where the front goes over it.
                const double over=ms>LeaveAt&&ms<ThereAt+400?std::max(0.,1-std::abs(front-i-.5)/2.2):0,fresh=piece_.was[i]&&!piece?0:1-motion::part(ms,ThereAt,ThereAt+700);
                const QRectF full(box.left(),box.bottom()-box.height()*u,box.width(),box.height()*u);
                const auto ink=motion::between(motion::between(done,mint,fresh),pale,.7*over);
                QLinearGradient light(full.topLeft(),full.bottomLeft());light.setColorAt(0,motion::between(ink,pale,.18));light.setColorAt(1,ink.darker(116));
                p.save();p.setClipPath(shape,Qt::IntersectClip);p.fillRect(full,light);p.restore();
            }
            if(u<1){QPen edge(motion::faded(amber,(piece||i==to?.95:.42)*(1-u)),1);p.setPen(edge);p.setBrush(Qt::NoBrush);p.drawPath(shape);}
            if(piece)motion::drawGlow(p,box.center(),22,mint,.95*motion::bump(ms,FillAt+120,FillAt+1000));
        }
        const double at=x+front*step-1;
        motion::drawGlow(p,{at,BarTop+BarHeight/2.},15,amber,.55+.4*motion::bump(ms,ThereAt-100,ThereAt+700));
        QLinearGradient line(0,BarTop-5,0,BarTop+BarHeight+5);line.setColorAt(0,motion::faded(amber,.2));line.setColorAt(.5,QColor("#ffe2a0"));line.setColorAt(1,motion::faded(amber,.2));
        p.fillRect(QRectF(at-1,BarTop-5,2,BarHeight+10),line);
        facts(p,x,width,{"Ticket",QString::number(piece_.first)},{"First missing",ms<ThereAt+Roll/2?before_.firstMissing:coverage_.firstMissing},{"to",QString::number(piece_.first+n-1)});
    }
    void placeFirst(){
        const auto at=places();const auto number=firstMissing();const bool shown=at.counters&&!number.isEmpty();
        openFirst->setVisible(shown);if(!shown)return;
        openFirst->setGeometry(at.tickets+at.counters/2-8,4,at.counters/2+8,BandHeight-8);
        openFirst->setAccessibleName("Open the first missing ticket, "+number);openFirst->setToolTip(explain(width())+"\nClick to open it.");
    }
    struct Places{int left,range,right,tickets,counters;};
    Places places()const{
        const int counters=width()>=1000?std::clamp(width()/4,300,340):0,room=width()-2*Margin-Gap-(counters?Gap+counters:0),left=int(room*.58),right=room-left,range=Margin+left+Gap;
        return {left,range,right,range+right+Gap,counters};
    }
    void drawDomain(QPainter& p,int x,int width)const{
        const auto& c=coverage_;
        head(p,x,width,"WHOLE DOMAIN",QString::number(c.bits)+" bits searched",c.domainPercent);
        // The numbers stay readable whatever the window (Alex, 20 Dec 2026): when every box cannot hold its number, the
        // box under way and the last one keep the room theirs need, so the scale still reads from the first to the last.
        const int boxes=c.lastBits-c.firstBits+1;const double even=double(width+3)/boxes;
        const auto boxFor=[](int size,int gap){return wide(text(size,QFont::DemiBold),"88")+1+gap;};
        const bool roomy=even>=boxFor(10,4);const int digits=roomy?10:9;const double space=roomy?4:2,need=boxFor(digits,int(space));const bool narrow=even<need;
        const auto kept=[&](int bits){return narrow&&(bits==c.bits||bits==c.lastBits);};
        const int wideBoxes=narrow?(c.bits==c.lastBits?1:2):0;const double step=narrow?(width+3-wideBoxes*(need+4))/(boxes-wideBoxes):even;
        double left=x;
        for(int k=0;k<boxes;++k){
            const int bits=c.firstBits+k;const bool here=bits==c.bits,past=bits<c.bits;const double room=kept(bits)?need+4:step;
            const QRectF box(left+.5,BarTop+.5,room-space,BarHeight-1);left+=room;const auto shape=rounded(box,3.5);
            p.fillPath(shape,QColor(past?"#2aa587":here?"#1b6a63":"#0a2c33"));
            if(here){p.save();p.setClipPath(shape);
                // A strip under the number. The part before the origin is grey: skipped, never counted as searched.
                const double skipped=c.skipped>0?std::max(1.5,box.width()*c.skipped):0,open=box.width()-skipped;
                p.fillRect(QRectF(box.left(),box.bottom()-3.5,skipped,3.5),QColor("#8b999c"));
                p.fillRect(QRectF(box.left()+skipped,box.bottom()-3.5,std::max(2.0,open*c.domainDone),3.5),QColor("#69efc5"));p.restore();}
            p.setPen(QPen(QColor(here?"#69efc5":past?"#46c9a6":"#14434b"),here?1.3:1));p.setBrush(Qt::NoBrush);p.drawPath(shape);
            if(box.width()<wide(text(digits,QFont::DemiBold),"88")+1)continue;
            p.setFont(text(digits,here||past?QFont::DemiBold:QFont::Normal));p.setPen(QColor(past?"#04211f":here?Bright:"#6f9a9e"));p.drawText(box,Qt::AlignCenter,QString::number(bits));
        }
        // Said in full where there is room (Alex, 31 Dec 2026): these numbers are done, in a row.
        const Fact start{"Start",c.searchedFrom},now{"Now",c.searchedTo},full{"Consecutive numbers searched",c.searched};
        facts(p,x,width,start,now,fits(width,start,now,full)?full:Fact{"Numbers searched",c.searched});
    }
    void drawRange(QPainter& p,int x,int width)const{
        const auto& c=coverage_;
        head(p,x,width,"CURRENT WINDOW","",c.rangePercent);
        if(telling()){
            const double ms=motion_.at()*PieceMs,boxes=std::min(motion::part(ms,140,340),1-motion::part(ms,PieceMs-360,PieceMs-180));
            if(boxes>0){p.save();p.setOpacity(boxes);drawPiece(p,x,width,ms);p.restore();return;}
            p.setOpacity(ms<200?1-motion::part(ms,0,140):motion::part(ms,PieceMs-180,PieceMs));
        }
        if(!c.rangeBoxes.isEmpty()){drawBoxes(p,x,width);rangeFacts(p,x,width);p.setOpacity(1);return;}
        const QRectF bar(x+.5,BarTop+.5,width-1,BarHeight-1);const auto shape=rounded(bar,BarHeight/2.0);
        p.fillPath(shape,QColor("#0a2c33"));
        static const auto curve=motion::standard();
        const double shown=motion_.moving()?motion::between(before_.rangeDone,c.rangeDone,motion::eased(curve,motion_.at())):c.rangeDone;
        if(shown>0){
            // As long as the work is; four pixels at least, so that the first tickets are seen.
            const QRectF done(bar.left(),bar.top(),std::max(4.,bar.width()*std::min(1.,shown)),bar.height());
            QLinearGradient light(done.topLeft(),done.topRight());light.setColorAt(0,QColor("#1c7f70"));light.setColorAt(1,QColor("#69efc5"));
            p.save();p.setClipPath(shape,Qt::IntersectClip);p.fillRect(done,light);
            // The light falls on the part just won.
            if(motion_.moving()&&before_.rangeDone<c.rangeDone){
                motion::drawGlow(p,{done.right(),done.center().y()},26,QColor("#d9fff1"),.9*motion::bump(motion_.at(),0,1));}
            p.restore();
        }
        p.setPen(QColor("#1b555c"));p.setBrush(Qt::NoBrush);p.drawPath(shape);
        rangeFacts(p,x,width);p.setOpacity(1);
    }
    void rangeFacts(QPainter& p,int x,int width)const{
        const auto& c=coverage_;
        facts(p,x,width,{"From",c.rangeFrom},{"Tickets",QString("%1 / %2").arg(c.rangeTickets<0?QString("\u2026"):QString::number(c.rangeTickets)).arg(c.rangeTotal)},{"To",c.rangeTo});
    }
    // The window as it is, at every moment (Alex, 25 Dec 2026): one box for each fiftieth of it, filled up to the share of its
    // tickets confirmed, and the amber front on the first missing ticket.
    void drawBoxes(QPainter& p,int x,int width)const{
        const auto& c=coverage_;const int n=int(c.rangeBoxes.size());const double step=double(width+2)/n;
        static const auto curve=motion::standard();const double u=motion_.moving()?motion::eased(curve,motion_.at()):1;
        const bool from=motion_.moving()&&before_.rangeStart==c.rangeStart&&before_.rangeBoxes.size()==n;
        const QColor amber("#f3c66b"),mint("#69efc5"),done("#2aa587"),pale("#e6fff6");
        for(int i=0;i<n;++i){
            const QRectF box(x+i*step+.5,BarTop+.5,std::max(1.,step-2),BarHeight-1);const auto shape=rounded(box,std::min(2.5,box.width()/3));
            p.fillPath(shape,QColor("#0a2c33"));
            const double old=from?before_.rangeBoxes[i]:c.rangeBoxes[i],now=c.rangeBoxes[i],share=motion::between(old,now,u);
            if(share>0){
                // One pixel at least: a single confirmed ticket is seen. Never full while one is missing.
                double high=std::max(1.,box.height()*share);if(now<1)high=std::min(high,box.height()-1.5);
                const QRectF full(box.left(),box.bottom()-high,box.width(),high);
                const auto ink=motion::between(motion::between(done,mint,.55*share),pale,now>old?.7*motion::bump(motion_.at(),0,1):0);
                QLinearGradient light(full.topLeft(),full.bottomLeft());light.setColorAt(0,motion::between(ink,pale,.14));light.setColorAt(1,ink.darker(112));
                p.save();p.setClipPath(shape,Qt::IntersectClip);p.fillRect(full,light);p.restore();
            }
            if(now>old)motion::drawGlow(p,box.center(),16,mint,.8*motion::bump(motion_.at(),0,1));
        }
        if(c.firstHole<0)return;
        const double start=from&&before_.firstHole>=0?before_.firstHole:c.firstHole,at=std::clamp(x+motion::between(start,c.firstHole,u)*width,x+1.,double(x+width-1));
        motion::drawGlow(p,{at,BarTop+BarHeight/2.},13,amber,.5);
        QLinearGradient line(0,BarTop-5,0,BarTop+BarHeight+5);line.setColorAt(0,motion::faded(amber,.35));line.setColorAt(.5,QColor("#ffe2a0"));line.setColorAt(1,motion::faded(amber,.35));
        p.fillRect(QRectF(at-1,BarTop-5,2,BarHeight+10),line);
    }
};
}
