#pragma once
// Two miners side by side: the figures the store keeps of each, and their Golds adding up over time.
#include "ui/render/chart_bubble.h"
#include "ui/compute_lease_presentation.h"
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QVector>
#include <QWidget>
#include <algorithm>
#include <cmath>

namespace pgn::ui {
class MinerDuel final:public QWidget {
public:
    struct Side { QString name;QVector<qint64> golds; };              // the time of each of its Golds, oldest first
    struct Line { QString label,text[2];double size[2]{};bool lowWins{}; };
    explicit MinerDuel(QWidget* parent=nullptr):QWidget(parent){setObjectName("pgn-explorer-duel");setMinimumHeight(190);setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Expanding);setMouseTracking(true);}
    void present(Side a,Side b,QVector<Line> lines){sides_[0]=std::move(a);sides_[1]=std::move(b);lines_=std::move(lines);QStringList said;for(const auto& l:lines_)said<<QString("%1: %2 and %3").arg(l.label,l.text[0],l.text[1]);setAccessibleName(QString("%1 against %2. %3").arg(sides_[0].name,sides_[1].name,said.join(". ")));update();}
    void setEmptyText(const QString& text){empty_=text;lines_.clear();update();}
    // The longest bar, out of the room a side has: it leaves enough for the longest figure, so an amount is never cut.
    double longestBar(double room)const{double figure=0;const QFontMetrics bold(ChartTextFont(13,true));for(const auto& l:lines_)for(const auto& text:l.text)figure=std::max(figure,double(bold.horizontalAdvance(text)));return std::clamp(room-figure-4,0.,room*.62);}
    static QColor ink(int side){return QColor(side?"#ba9aee":"#69efc5");}
protected:
    void mouseMoveEvent(QMouseEvent* e)override{at_=e->position().x();update();}
    void leaveEvent(QEvent*)override{at_=-1;update();}
    void paintEvent(QPaintEvent*)override{
        QPainter p(this);p.setRenderHint(QPainter::Antialiasing);p.setPen(QPen(QColor("#17434d"),1));p.setBrush(QColor("#061b22"));p.drawRoundedRect(QRectF(rect()).adjusted(.5,.5,-.5,-.5),8,8);p.setBrush(Qt::NoBrush);
        if(lines_.isEmpty()){p.setFont(ChartTextFont(14));p.setPen(QColor("#9fc4c4"));p.drawText(rect().adjusted(24,24,-24,-24),Qt::AlignCenter|Qt::TextWordWrap,empty_);return;}
        const bool wide=width()>=760;const double board=wide?std::min(620.,width()*.5):width();const double row=std::min(30.,(height()-38.)/lines_.size()),mid=board/2,label=118,most=mid-label/2-16;
        const double reach=longestBar(most);
        for(int i=0;i<lines_.size();++i){const auto& l=lines_[i];const double y=8+row*i;const double top=std::max(l.size[0],l.size[1]);p.setFont(ChartTextFont(12));p.setPen(QColor("#9fc4c4"));p.drawText(QRectF(mid-label/2,y,label,row),Qt::AlignCenter,l.label);
            for(int s=0;s<2;++s){const double share=top>0?l.size[s]/top:0.,long_=share*reach;const bool wins=l.size[0]!=l.size[1]&&l.size[s]>0&&(l.lowWins?l.size[s]<l.size[1-s]||l.size[1-s]<=0:l.size[s]>l.size[1-s]);auto bar=ink(s);bar.setAlpha(wins?150:60);const double x=s?mid+label/2:mid-label/2-long_;
                p.setPen(Qt::NoPen);p.setBrush(bar);p.drawRoundedRect(QRectF(x,y+row*.22,long_,row*.56),3,3);p.setBrush(Qt::NoBrush);p.setFont(ChartTextFont(13,wins));p.setPen(QColor(wins?"#e8fffb":"#9fc4c4"));
                if(s)p.drawText(QRectF(mid+label/2+long_+8,y,most-long_,row),Qt::AlignLeft|Qt::AlignVCenter,l.text[s]);else p.drawText(QRectF(8,y,mid-label/2-long_-16,row),Qt::AlignRight|Qt::AlignVCenter,l.text[s]);}}
        p.setFont(ChartTextFont(12));p.setPen(QColor("#9fc4c4"));p.drawText(QRectF(8,height()-26,board-16,18),Qt::AlignCenter,"Bright bar and white figure: ahead on that line");
        if(wide)curves(p,QRectF(board+52,30,width()-board-72,height()-58));
    }
private:
    void curves(QPainter& p,const QRectF& area)const{
        qint64 from=0,to=0;int top=0;for(const auto& s:sides_)if(!s.golds.isEmpty()){from=from?std::min(from,s.golds.first()):s.golds.first();to=std::max(to,s.golds.last());top=std::max(top,int(s.golds.size()));}
        p.setFont(ChartTextFont(12));p.setPen(QColor("#9fc4c4"));p.drawText(QRectF(area.left(),6,area.width(),18),Qt::AlignLeft|Qt::AlignVCenter,"Golds added up over time");if(!top||to<=from)return;
        const auto x=[&](qint64 t){return area.left()+double(t-from)/double(to-from)*area.width();};const auto y=[&](double n){return area.bottom()-n/top*area.height();};
        for(const double share:{0.,.5,1.}){p.setPen(QPen(QColor("#0d323a"),1));p.drawLine(QPointF(area.left(),y(top*share)),QPointF(area.right(),y(top*share)));p.setPen(QColor("#9fc4c4"));p.drawText(QRectF(area.left()-48,y(top*share)-9,42,18),Qt::AlignRight|Qt::AlignVCenter,QString::number(qRound(top*share)));}
        for(int s=0;s<2;++s){const auto& g=sides_[s].golds;if(g.isEmpty())continue;QPainterPath path(QPointF(x(from),y(0)));for(int i=0;i<g.size();++i){path.lineTo(x(g[i]),y(i));path.lineTo(x(g[i]),y(i+1));}path.lineTo(x(to),y(double(g.size())));p.setPen(QPen(ink(s),2));p.drawPath(path);}
        const auto zone=leaseLocalZone();const auto day=[&](qint64 t){return QDateTime::fromSecsSinceEpoch(t,zone).toString("yyyy-MM-dd HH:mm");};p.setPen(QColor("#9fc4c4"));p.drawText(QRectF(area.left(),area.bottom()+6,area.width(),16),Qt::AlignLeft,day(from));p.drawText(QRectF(area.left(),area.bottom()+6,area.width(),16),Qt::AlignRight,day(to));
        if(at_>=area.left()&&at_<=area.right()){const auto t=from+qint64((at_-area.left())/area.width()*double(to-from));p.setPen(QPen(QColor("#256573"),1));p.drawLine(QPointF(at_,area.top()),QPointF(at_,area.bottom()));double line=area.top()+2;p.setPen(QColor("#e8fffb"));const bool left=at_>area.center().x();const QRectF text(left?at_-170:at_+8,line,162,18);const auto align=left?Qt::AlignRight:Qt::AlignLeft;p.drawText(text,align,day(t));
            for(int s=0;s<2;++s){const auto& g=sides_[s].golds;const int n=int(std::upper_bound(g.begin(),g.end(),t)-g.begin());p.setPen(ink(s));p.drawText(text.translated(0,18*(s+1)),align,QString("%1: %2").arg(p.fontMetrics().elidedText(sides_[s].name,Qt::ElideMiddle,110)).arg(n));}}
    }
    Side sides_[2];QVector<Line> lines_;QString empty_;double at_{-1};
};
} // namespace pgn::ui
