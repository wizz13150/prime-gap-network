#pragma once
// The history of the chain, one point per Gold block (Alex, 23 Dec 2026). A column of pixels keeps its lowest and its
// highest value (SeriesColumns), so a chain of any length is drawn in the same time and no peak is lost.
#include "ui/compute_lease_presentation.h"
#include "ui/motion_paint.h"
#include "ui/render/series_columns.h"
#include <QDateTime>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPixmap>
#include <QPainter>
#include <QPainterPath>
#include <QVector>
#include <QWidget>
#include <cmath>
#include <functional>
#include <limits>

namespace pgn::ui {
class ExplorerChart final:public QWidget {
public:
    enum class Shape{Dots,Line,Bars};
    struct Point { qint64 time{};double value{std::nan("")},floor{std::nan("")};int height{};QString who; };
    struct Series { QString name,floorName,note;Shape shape{Shape::Line};bool fromZero{true};std::function<QString(double)> text;QVector<Point> points; };
    std::function<void(int)> onBlock;
    explicit ExplorerChart(QWidget* parent=nullptr):QWidget(parent){setObjectName("pgn-explorer-chart");setMouseTracking(true);setFocusPolicy(Qt::StrongFocus);setMinimumHeight(220);setCursor(Qt::PointingHandCursor);}
    // A block was added at the end of what is shown: the time moves on, the new piece comes in at the right edge and its
    // point opens. Another chart, another period, or the pointer on it: the new picture at once.
    static constexpr int SlideMs=600,NewsMs=1400;
    bool moving()const{return news_.moving();}
    void hold(int ms){news_.hold(ms);}
    void present(Series series){news_.finish();const auto& had=series_.points;const auto& has=series.points;double slide=-1;
        if(had.size()>1&&has.size()>1&&had.last().height<has.last().height&&had.last().height>=has.first().height&&has.last().height-had.last().height<=3&&series.name==series_.name&&series.shape==series_.shape&&!underMouse()&&motion::Motion::possible(this))
            slide=double(has.last().time-had.last().time)/double(std::max<qint64>(1,has.last().time-has.first().time))*plot().width();
        const double low=low_,high=high_;fill(std::move(series));if(slide<0)return;slide_=low==low_&&high==high_&&slide<plot().width()/2?slide:0;still_=grab();news_.play(NewsMs,QEasingCurve::Linear);}
    void setEmptyText(const QString& text){empty_=text;update();}
    const Series& series()const{return series_;}
    static double niceStep(double rough){const double power=std::pow(10,std::floor(std::log10(rough)));for(const double n:{1.,2.,2.5,5.})if(rough<=n*power*1.0001)return n*power;return 10*power;}
protected:
    void fill(Series series){series_=std::move(series);at_=-1;double low=std::numeric_limits<double>::infinity(),high=-low;
        for(const auto& p:series_.points)for(const double v:{p.value,p.floor})if(std::isfinite(v)){low=std::min(low,v);high=std::max(high,v);}
        if(low>high){low=0;high=1;}if(series_.fromZero)low=0;if(high-low<1e-9)high=low+1;step_=niceStep((high-low)/5);low_=std::floor(low/step_)*step_;high_=std::ceil((high+(high-low)*.03)/step_)*step_;
        setToolTip(series_.note);setAccessibleName(QString("%1, %2 blocks").arg(series_.name).arg(series_.points.size()));update();}
    void mouseMoveEvent(QMouseEvent* e)override{news_.finish();point(nearest(e->position().x()));}
    void leaveEvent(QEvent*)override{point(-1);}
    void mouseReleaseEvent(QMouseEvent* e)override{if(e->button()==Qt::LeftButton&&rect().contains(e->position().toPoint()))open();}
    void keyPressEvent(QKeyEvent* e)override{
        const int last=int(series_.points.size())-1;if(last<0){QWidget::keyPressEvent(e);return;}const int now=at_<0?last:at_;
        switch(e->key()){case Qt::Key_Left:point(std::max(0,now-1));return;case Qt::Key_Right:point(std::min(last,now+1));return;case Qt::Key_Home:point(0);return;case Qt::Key_End:point(last);return;
        case Qt::Key_Return:case Qt::Key_Enter:open();return;default:QWidget::keyPressEvent(e);}
    }
    void paintEvent(QPaintEvent*)override{
        if(news_.moving()&&!still_.isNull()){paintNews();return;}
        QPainter p(this);p.setRenderHint(QPainter::Antialiasing);p.setPen(QPen(QColor(hasFocus()?"#256573":"#17434d"),1));p.setBrush(QColor("#061b22"));p.drawRoundedRect(QRectF(rect()).adjusted(.5,.5,-.5,-.5),8,8);p.setBrush(Qt::NoBrush);
        QFont f(font());f.setPixelSize(12);p.setFont(f);const auto& points=series_.points;
        if(points.size()<2){f.setPixelSize(14);p.setFont(f);p.setPen(QColor("#9fc4c4"));p.drawText(rect().adjusted(24,24,-24,-24),Qt::AlignCenter|Qt::TextWordWrap,empty_);return;}
        // What is drawn, in its own colour, and how it is worked out when the name alone does not say it.
        {double x=plot().left();const QColor ink(series_.shape==Shape::Dots?"#ffd700":"#69efc5");const auto say=[&](const QString& text,const QColor& mark){if(text.isEmpty())return;if(mark.isValid()){p.setPen(Qt::NoPen);p.setBrush(mark);p.drawRoundedRect(QRectF(x,16,10,4),2,2);p.setBrush(Qt::NoBrush);x+=16;}
             p.setPen(QColor(mark.isValid()?"#e8fffb":"#9fc4c4"));const double room=plot().right()-x;p.drawText(QRectF(x,9,room,18),Qt::AlignLeft|Qt::AlignVCenter,p.fontMetrics().elidedText(text,Qt::ElideRight,int(room)));x+=p.fontMetrics().horizontalAdvance(text)+22;};
         say(series_.name,ink);say(series_.floorName,QColor("#e8fffb"));say(series_.note,{});}
        const auto area=plot();const int pixels=std::max(1,int(area.width()));const double from=double(points.first().time),to=double(points.last().time);
        const auto y=[&](double v){return area.bottom()-(v-low_)/(high_-low_)*area.height();};
        for(double v=low_;v<=high_+step_*.01;v+=step_){p.setPen(QPen(QColor("#0d323a"),1));p.drawLine(QPointF(area.left(),y(v)),QPointF(area.right(),y(v)));p.setPen(QColor("#9fc4c4"));p.drawText(QRectF(0,y(v)-9,area.left()-8,18),Qt::AlignRight|Qt::AlignVCenter,series_.text(v));}
        const double span=to-from;const char* format=span<2*86400?"HH:mm":span<60*86400.?"MM-dd HH:mm":"yyyy-MM-dd";const int marks=std::max(2,pixels/150);const auto zone=leaseLocalZone();
        for(int i=0;i<=marks;++i){const double x=area.left()+area.width()*i/marks;p.setPen(QColor("#9fc4c4"));const QRectF box(i==0?area.left():i==marks?area.right()-120:x-60,area.bottom()+8,120,16);
            p.drawText(box,(i==0?Qt::AlignLeft:i==marks?Qt::AlignRight:Qt::AlignHCenter)|Qt::AlignVCenter,QDateTime::fromSecsSinceEpoch(qint64(from+span*i/marks),zone).toString(format));}
        const auto time=[&](std::size_t i){return double(points[qsizetype(i)].time);};const std::size_t count=std::size_t(points.size());
        const QColor ink(series_.shape==Shape::Dots?"#ffd700":"#69efc5");p.setClipRect(area.adjusted(-5,-5,5,5));
        const auto columns=SeriesColumns(count,time,[&](std::size_t i){return points[qsizetype(i)].value;},from,to,pixels);
        if(series_.shape==Shape::Dots){p.setPen(Qt::NoPen);p.setBrush(QColor(255,215,0,205));
            // Every Gold while there is room for them; past that, the lowest and the highest of each column.
            if(points.size()<=6000){for(const auto& one:points)if(std::isfinite(one.value))p.drawEllipse(QPointF(area.left()+(one.time-from)/span*area.width(),y(one.value)),2.4,2.4);}
            else for(const auto& c:columns)for(const double v:{c.low,c.high})p.drawEllipse(QPointF(area.left()+c.column+.5,y(v)),1.8,1.8);
            p.setBrush(Qt::NoBrush);
        }else if(series_.shape==Shape::Bars){const double wide=std::clamp(area.width()/double(count)-1.,1.,6.);p.setPen(Qt::NoPen);p.setBrush(ink);for(const auto& c:columns)p.drawRect(QRectF(area.left()+c.column-wide/2,y(c.high),wide,area.bottom()-y(c.high)));p.setBrush(Qt::NoBrush);
        }else{QPainterPath path;bool begun=false;for(const auto& c:columns){const double x=area.left()+c.column+.5;if(!begun||c.gapBefore)path.moveTo(x,y(c.first));else path.lineTo(x,y(c.first));begun=true;if(c.low<c.high){path.lineTo(x,y(c.low));path.lineTo(x,y(c.high));path.lineTo(x,y(c.last));}}p.setPen(QPen(ink,1.6));p.drawPath(path);}
        // What was asked, as a line in steps: it holds from one block to the next.
        const auto floors=SeriesColumns(count,time,[&](std::size_t i){return points[qsizetype(i)].floor;},from,to,pixels);
        if(!floors.empty()){QPainterPath path;bool begun=false;double before=0;for(const auto& c:floors){const double x=area.left()+c.column+.5;if(!std::exchange(begun,true))path.moveTo(x,y(c.first));else{path.lineTo(x,y(before));path.lineTo(x,y(c.first));}if(c.low<c.high){path.lineTo(x,y(c.low));path.lineTo(x,y(c.high));path.lineTo(x,y(c.last));}before=c.last;}p.setPen(QPen(QColor("#e8fffb"),1.4));p.drawPath(path);}
        p.setClipping(false);if(at_<0||at_>=points.size())return;
        const auto& one=points[at_];const double x=area.left()+(one.time-from)/std::max(1.,span)*area.width();p.setPen(QPen(QColor("#256573"),1));p.drawLine(QPointF(x,area.top()),QPointF(x,area.bottom()));
        if(std::isfinite(one.value)){p.setPen(QPen(QColor("#061b22"),2));p.setBrush(ink);p.drawEllipse(QPointF(x,y(one.value)),5,5);p.setBrush(Qt::NoBrush);}
        QStringList lines{QString("Block %1%2").arg(one.height).arg(one.who.isEmpty()?QString():" · "+one.who),series_.name+" "+(std::isfinite(one.value)?series_.text(one.value):QString("—"))};
        if(std::isfinite(one.floor))lines<<series_.floorName+" "+series_.text(one.floor);lines<<leaseDateText(one.time,zone);
        double w=0;for(const auto& l:lines)w=std::max<double>(w,p.fontMetrics().horizontalAdvance(l));const double h=lines.size()*18+12;QRectF box(x+14,area.top()+8,w+22,h);if(box.right()>area.right())box.moveRight(x-14);
        p.setPen(QPen(QColor("#256573"),1));p.setBrush(QColor("#0a2830"));p.drawRoundedRect(box,6,6);for(int i=0;i<lines.size();++i){p.setPen(QColor(i==0?"#e8fffb":"#9fc4c4"));p.drawText(QRectF(box.left()+11,box.top()+6+i*18,w+4,18),Qt::AlignLeft|Qt::AlignVCenter,lines[i]);}
    }
private:
    // The picture is ready: it only slides into place, then the new point opens.
    void paintNews(){
        QPainter p(this);p.setRenderHint(QPainter::Antialiasing);const auto area=plot();const double ms=news_.at()*NewsMs,u=motion::eased(motion::standard(),ms/SlideMs);p.drawPixmap(0,0,still_);
        if(slide_>.5&&u<1){p.save();p.setClipRect(area.adjusted(slide_*(1-u),0,5,0));p.drawPixmap(QPointF(slide_*(1-u),0),still_);p.restore();
            // What has already left on the left: the plate and its lines, nothing twice.
            const QRectF left(area.left(),area.top()-5,slide_*(1-u),area.height()+10);p.fillRect(left,QColor("#061b22"));p.setPen(QPen(QColor("#0d323a"),1));for(double v=low_;v<=high_+step_*.01;v+=step_){const double y=area.bottom()-(v-low_)/(high_-low_)*area.height();p.drawLine(QPointF(left.left(),y),QPointF(left.right(),y));}}
        const auto& last=series_.points.last();if(!std::isfinite(last.value)||ms<SlideMs*.6)return;const QColor ink(series_.shape==Shape::Dots?"#ffd700":"#69efc5");
        const QPointF at(area.right(),area.bottom()-(last.value-low_)/(high_-low_)*area.height());const double w=motion::part(ms,SlideMs*.6,NewsMs);p.setPen(QPen(motion::faded(ink,.7*(1-w)),1.4));p.setBrush(motion::faded(ink,.3*(1-w)));p.drawEllipse(at,3+w*12,3+w*12);
    }
    motion::Motion news_{this};QPixmap still_;double slide_{};
    QRectF plot()const{return QRectF(rect()).adjusted(96,38,-18,-34);}
    int nearest(double x)const{const auto& points=series_.points;if(points.size()<2)return -1;const auto area=plot();const double t=double(points.first().time)+(x-area.left())/std::max(1.,area.width())*double(points.last().time-points.first().time);
        const auto next=std::lower_bound(points.begin(),points.end(),t,[](const Point& p,double value){return double(p.time)<value;});if(next==points.end())return int(points.size())-1;if(next==points.begin())return 0;
        return int(next-points.begin())-(t-double((next-1)->time)<double(next->time)-t?1:0);}
    void point(int index){if(index!=at_){at_=index;update();}}
    void open(){if(at_>=0&&at_<series_.points.size()&&onBlock)onBlock(series_.points[at_].height);}
    Series series_;double low_{},high_{1},step_{.2};int at_{-1};QString empty_;
};
} // namespace pgn::ui
