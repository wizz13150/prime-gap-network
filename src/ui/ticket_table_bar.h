#pragma once
// Tab 02's ticket table and the bar above it, drawn as one block (Alex, 20 Dec 2026): whose tickets, which stages,
// and the stage of every row in the same colour.
#include "ui/audit_status_presentation.h"
#include "ui/table_pager.h"
#include <QAbstractItemView>
#include <QButtonGroup>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QToolButton>
#include <QPushButton>
#include <QResizeEvent>
#include <QSet>
#include <QStyledItemDelegate>
#include <functional>

namespace pgn::ui {
// The stage of a ticket as a coloured pill, from the item's own text and foreground.
class TicketStageDelegate final:public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    void paint(QPainter* p,const QStyleOptionViewItem& option,const QModelIndex& index)const override{
        QStyleOptionViewItem back(option);initStyleOption(&back,index);const QString text=back.text;back.text.clear();back.icon={};
        const auto* style=option.widget?option.widget->style():QApplication::style();style->drawControl(QStyle::CE_ItemViewItem,&back,p,option.widget);
        if(text.isEmpty())return;
        const QColor ink=index.data(Qt::ForegroundRole).value<QBrush>().color();QColor fill=ink,edge=ink;fill.setAlpha(34);edge.setAlpha(110);
        const double high=std::min(18,option.rect.height()-4);
        const QRectF pill(option.rect.left()+Margin+.5,option.rect.center().y()-high/2+.5,QFontMetrics(option.font).horizontalAdvance(text)+Inside,high);
        p->save();p->setRenderHint(QPainter::Antialiasing);p->setFont(option.font);
        p->setPen(QPen(edge,1));p->setBrush(fill);p->drawRoundedRect(pill,high/2,high/2);
        p->setPen(Qt::NoPen);p->setBrush(ink);p->drawEllipse(QPointF(pill.left()+11,pill.center().y()),3.2,3.2);
        p->setPen(ink.lighter(112));p->drawText(pill.adjusted(20,0,0,0),Qt::AlignLeft|Qt::AlignVCenter,text);p->restore();
    }
    QSize sizeHint(const QStyleOptionViewItem& option,const QModelIndex& index)const override{
        return {QFontMetrics(option.font).horizontalAdvance(index.data().toString())+int(Inside)+2*Margin+2,QFontMetrics(option.font).lineSpacing()+8};
    }
private:
    static constexpr int Margin=6;static constexpr double Inside=30;
};

inline QIcon searchGlass(){
    QPixmap image(32,32);image.setDevicePixelRatio(2);image.fill(Qt::transparent);QPainter p(&image);p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(QColor("#8fb3b6"),1.6,Qt::SolidLine,Qt::RoundCap));p.drawEllipse(QPointF(7,7),4.5,4.5);p.drawLine(QPointF(10.5,10.5),QPointF(14,14));return QIcon(image);
}

// The circular arrow of the bar's reset key under the graph (#rail-home in audit_native_rail.mjs), drawn the same
// way: a 14 px box, an open circle, its corner, 1.5 px round strokes (Alex, 22 Dec 2026: on Refresh).
inline QIcon refreshArrow(const QColor& ink){
    QIcon icon;
    for(const int scale:{2,3}){
        QPixmap image(14*scale,14*scale);image.setDevicePixelRatio(scale);image.fill(Qt::transparent);QPainter p(&image);p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(ink,1.5,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));p.setBrush(Qt::NoBrush);
        // SVG "M2.6 5.2A4.8 4.8 0 1 1 2.2 7.6M2.2 2.4v3h3": the circle of centre (7, 7), clockwise from 157.7 to 187.1 degrees.
        QPainterPath path;const QRectF circle(2.2,2.2,9.6,9.6);path.arcMoveTo(circle,157.7);path.arcTo(circle,157.7,-330.6);
        path.moveTo(2.2,2.4);path.lineTo(2.2,5.4);path.lineTo(5.2,5.4);p.drawPath(path);p.end();icon.addPixmap(image);
    }
    return icon;
}

// The key that folds tab 02's filters away (Alex, 22 Dec 2026): the pager's chevron in a small rounded key, like the + and
// − of tab 01's device cards. Down: the filters are folded and come back with it. Up: they fold away.
class FoldChevron final:public QToolButton {
public:
    explicit FoldChevron(QWidget* parent=nullptr):QToolButton(parent){
        setObjectName("pgn-work-filters-fold");setCheckable(true);setCursor(Qt::PointingHandCursor);setAttribute(Qt::WA_Hover);setFixedSize(20,20);
        setFocusPolicy(Qt::TabFocus);describe(false);connect(this,&QToolButton::toggled,this,[this](bool folded){describe(folded);update();});
    }
protected:
    void paintEvent(QPaintEvent*)override{
        QPainter p(this);p.setRenderHint(QPainter::Antialiasing);const bool hot=underMouse()||hasFocus();const QRectF key=QRectF(rect()).adjusted(1.5,1.5,-1.5,-1.5);
        p.setBrush(hot?QColor("#0d3a40"):QColor(4,24,31,235));p.setPen(QPen(QColor(hot?"#4bc9b0":"#2b6f78"),1));p.drawRoundedRect(key,7,7);
        // The chevron's point sits a quarter pixel off its middle: half a pixel back keeps it centred in the key.
        paintPagerChevron(p,key.center()+QPointF(0,isChecked()?-.25:.25),isChecked()?90:-90,hot?QColor("#ffffff"):QColor("#8fe6d6"));
    }
private:
    void describe(bool folded){const auto tip=folded?QStringLiteral("Show the search and the filters"):QStringLiteral("Fold the search and the filters away");setToolTip(tip);setAccessibleName(tip);}
};

// The line under tab 02's table (Alex, 22 Dec 2026): the pager centred under the table, which the split beside it may make
// narrower than the window, and the actions at the right end. The pager gives way to the actions, never covers them.
class TableFooter final:public QWidget {
public:
    TableFooter(QWidget* table,QWidget* pager,QWidget* parent=nullptr):QWidget(parent),table_(table),pager_(pager){
        setObjectName("pgn-work-footer");pager->setParent(this);table->installEventFilter(this);setFixedHeight(pager->sizeHint().height());
    }
    void addAction(QWidget* action){action->setParent(this);actions_.append(action);}
    // Never narrower than the smallest pager beside the actions: the window grows rather than one covering the other.
    QSize minimumSizeHint()const override{int wide=pager_->minimumSizeHint().width()+Gap;for(auto* action:actions_)wide+=action->sizeHint().width()+Between;return {wide,height()};}
    QSize sizeHint()const override{int wide=pager_->sizeHint().width()+Gap;for(auto* action:actions_)wide+=action->sizeHint().width()+Between;return {wide,height()};}
protected:
    bool eventFilter(QObject* watched,QEvent* event)override{
        if(watched==table_&&(event->type()==QEvent::Resize||event->type()==QEvent::Move))place();
        return QWidget::eventFilter(watched,event);
    }
    bool event(QEvent* event)override{if(event->type()==QEvent::LayoutRequest)place();return QWidget::event(event);}
    void resizeEvent(QResizeEvent* event)override{QWidget::resizeEvent(event);place();}
    void showEvent(QShowEvent* event)override{QWidget::showEvent(event);place();}
private:
    static constexpr int Gap=12,Between=6;
    QWidget *table_,*pager_;QList<QWidget*> actions_;
    void place(){
        int right=width();
        for(qsizetype i=actions_.size()-1;i>=0;--i){auto* action=actions_[i];if(action->isHidden())continue;
            const int wide=action->sizeHint().width();right-=wide;action->setGeometry(right,(height()-action->height())/2,wide,action->height());right-=Between;}
        const int room=std::max(0,right+Between-Gap);
        const int centre=mapFromGlobal(table_->mapToGlobal(QPoint(table_->width()/2,0))).x();
        const int wide=std::min(pager_->sizeHint().width(),room);
        pager_->setGeometry(std::clamp(centre-wide/2,0,std::max(0,room-wide)),(height()-pager_->sizeHint().height())/2,wide,pager_->sizeHint().height());
    }
};

// One switch per stage: a click hides or shows its tickets (Alex, 16 Dec 2026). It is also the table's legend.
class StageSwitches final:public QWidget {
public:
    std::function<void(const QString&)> onToggle;
    explicit StageSwitches(QWidget* parent=nullptr):QWidget(parent){
        setObjectName("pgn-network-state-legend");
        show_=new QLabel("Show",this);show_->setStyleSheet("color:#8fb3b6;font:12px 'Segoe UI';background:transparent;");
        for(const auto& entry:ticketStageLegend()){
            auto* button=new QPushButton(this);button->setObjectName("pgn-work-stage-"+entry.key);button->setCheckable(true);button->setChecked(true);
            button->setCursor(Qt::PointingHandCursor);button->setFixedHeight(High);
            button->setAccessibleName(entry.text);button->setToolTip("Click to hide or show these tickets");
            const auto tint=[&](int alpha){return QString("rgba(%1,%2,%3,%4)").arg(entry.color.red()).arg(entry.color.green()).arg(entry.color.blue()).arg(alpha);};
            button->setStyleSheet(QString("QPushButton{min-height:0;min-width:0;border-radius:12px;padding:0 11px;font:12px 'Segoe UI';background:transparent;border:1px solid #1d4046;color:#6f9296;}"
                "QPushButton:checked{background:%1;border-color:%2;color:%4;} QPushButton:hover{border-color:%3;}").arg(tint(34),tint(120),tint(220),entry.color.lighter(112).name()));
            connect(button,&QPushButton::clicked,this,[this,key=entry.key]{if(onToggle)onToggle(key);});
            switches_.append({entry.key,entry.text,button});
        }
        present({});
    }
    void present(const QSet<QString>& hidden){
        for(const auto& s:switches_){const bool on=!hidden.contains(s.key);s.button->setChecked(on);s.button->setText((on?QStringLiteral("●  "):QStringLiteral("○  "))+s.text);}
        arrange();
    }
protected:
    void resizeEvent(QResizeEvent* event)override{QWidget::resizeEvent(event);arrange();}
    void showEvent(QShowEvent* event)override{QWidget::showEvent(event);arrange();}
private:
    static constexpr int High=24,Gap=6;
    struct Switch{QString key,text;QPushButton* button;};
    QList<Switch> switches_;QLabel* show_{};
    // As many lines as the width needs: a switch is never cut.
    void arrange(){
        show_->adjustSize();show_->move(0,(High-show_->height())/2);int x=show_->width()+Gap+4,y=0;
        for(const auto& s:switches_){const int wide=s.button->sizeHint().width();
            if(x>0&&x+wide>width()){x=0;y+=High+Gap;}
            s.button->setGeometry(x,y,wide,High);x+=wide+Gap;}
        if(minimumHeight()!=y+High)setFixedHeight(y+High);
    }
};

// Every ticket, or only this miner's.
class TicketScope final:public QWidget {
public:
    std::function<void(bool mine)> onScope;
    explicit TicketScope(QWidget* parent=nullptr):QWidget(parent){
        setObjectName("pgn-work-scope");setAttribute(Qt::WA_StyledBackground);
        setStyleSheet("#pgn-work-scope{background:#041418;border:1px solid #123a41;border-radius:8px;}"
                      "#pgn-work-scope QPushButton{min-height:0;min-width:0;border:1px solid transparent;border-radius:6px;background:transparent;color:#8fb3b6;font:600 12px 'Segoe UI';padding:0 14px;}"
                      "#pgn-work-scope QPushButton:hover{color:#f1fbf7;} #pgn-work-scope QPushButton:checked{background:#12454e;color:#f1fbf7;border-color:#2b6f78;}");
        auto* box=new QHBoxLayout(this);box->setContentsMargins(2,2,2,2);box->setSpacing(2);auto* group=new QButtonGroup(this);
        for(const bool mine:{false,true}){auto* button=new QPushButton(mine?"My tickets":"All tickets");button->setObjectName(mine?"pgn-work-scope-mine":"pgn-work-scope-all");
            button->setCheckable(true);button->setChecked(!mine);button->setFixedHeight(24);button->setCursor(Qt::PointingHandCursor);group->addButton(button);box->addWidget(button);(mine?mine_:all_)=button;
            connect(button,&QPushButton::clicked,this,[this,mine]{if(onScope)onScope(mine);});}
    }
    void setMine(bool mine){(mine?mine_:all_)->setChecked(true);}
private:
    QPushButton *all_{},*mine_{};
};
}
