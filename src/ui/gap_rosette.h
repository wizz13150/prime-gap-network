#pragma once
#include "ui/merit_palette.h"
#include <QApplication>
#include <QHash>
#include <QIcon>
#include <QPainter>
#include <QPainterPath>
#include <QFontMetrics>
#include <QPolygonF>
#include <QStyledItemDelegate>
#include <QStyle>
#include <QWidget>
#include <algorithm>
#include <utility>

namespace pgn::ui {
// A merit drawn right before the rosette, when the item carries one (Alex 20 Dec 2026, tab 02 Gold merit).
inline constexpr int gapRosetteMeritRole=Qt::UserRole+77;
// Tab 02 ticket cell (Alex 20 Dec 2026, proposal A): {Gold, Silver, Bronze, Rust} paid to the ticket, each colour in a
// fixed place at the cell's right so ranks line up row after row; a count above 1 is a round badge on its rosette
// (Material count badge), never a digit column.
inline constexpr int gapRosetteCountsRole=Qt::UserRole+78;
// The same four places for the rosettes found and not paid yet (Alex, 22 Dec 2026): a paler rosette and a hollow badge until the first is paid.
inline constexpr int gapRosetteWaitingRole=Qt::UserRole+81;
// The colour of the ticket's stage, a thin edge at the left of its row (Alex 20 Dec 2026).
inline constexpr int ticketEdgeRole=Qt::UserRole+79;
inline QIcon gapRosetteIcon(MeritTier tier,bool referenceImprovement);
// Gold, Silver, Bronze and Rust, one fixed place per colour from `left`, with the exact amount beside the icon from two on.
inline constexpr int GapRosetteSlot=27;  // room for a two-digit badge beside the rosette (Robert, 20 Dec 2026)
inline void paintGapRosetteCounts(QPainter* p,int left,int middle,const QSize& icon,const QList<int>& counts,const QFont& font,const QList<int>& waiting={}){
    static const MeritTier tiers[]{MeritTier::Gold,MeritTier::Silver,MeritTier::Bronze,MeritTier::NearMiss};
    const int top=middle-icon.height()/2;
    for(int k=0;k<4;++k){
        const int paid=k<counts.size()?counts.at(k):0,n=paid+(k<waiting.size()?waiting.at(k):0);
        if(n<=0)continue;
        const QRect at(left+k*GapRosetteSlot,top,icon.width(),icon.height());
        const bool waits=paid<=0;const double opacity=p->opacity();if(waits)p->setOpacity(opacity*.55);
        gapRosetteIcon(tiers[k],false).paint(p,at);p->setOpacity(opacity);
        if(n<2)continue;
        const QString text=QString::number(n);  // always the exact amount (Robert, 20 Dec 2026)
        QFont f(font);f.setPixelSize(9);f.setBold(true);p->setFont(f);
        const double d=std::max(13.0,QFontMetricsF(f).horizontalAdvance(text)+5.0);
        const QRectF badge(at.left()+GapRosetteSlot-2-d,at.top()-2,d,13);
        // A full badge is paid; a hollow one, just as readable, still waits.
        const QColor dark("#0b1d22"),colour=meritColor(tiers[k]);
        p->setPen(waits?QPen(colour,1):QPen(dark,1.6));p->setBrush(waits?dark:colour);p->drawRoundedRect(badge,6.5,6.5);
        // The digits themselves are centred, not their line box (Alex, 20 Dec 2026).
        QPainterPath digits;digits.addText(0,0,f,text);digits.translate(badge.center()-digits.boundingRect().center());
        p->fillPath(digits,waits?colour:dark);
    }
}
class GapRosetteDelegate final:public QStyledItemDelegate {
public:
    explicit GapRosetteDelegate(QObject* parent):QStyledItemDelegate(parent){}
    static constexpr int Slot=GapRosetteSlot;
    void paint(QPainter* p,const QStyleOptionViewItem& option,const QModelIndex& index)const override{
        const auto countsData=index.data(gapRosetteCountsRole);
        const auto edge=index.data(ticketEdgeRole).value<QColor>();
        if(!countsData.isValid()){
            if(edge.isValid()){QStyleOptionViewItem opt(option);initStyleOption(&opt,index);paintEdged(p,opt,edge);}
            else QStyledItemDelegate::paint(p,option,index);
            const auto merit=index.data(gapRosetteMeritRole).toString();if(merit.isEmpty())return;
            const int icon=option.decorationSize.width()>0?option.decorationSize.width():18;
            p->save();p->setPen(QColor("#ffd700"));
            p->drawText(option.rect.adjusted(0,0,-(icon+10),0),Qt::AlignRight|Qt::AlignVCenter,merit);p->restore();
            return;
        }
        QStyleOptionViewItem opt(option);initStyleOption(&opt,index);
        const QIcon goldIcon=opt.icon;opt.icon=QIcon();opt.features&=~QStyleOptionViewItem::HasDecoration;
        const QStyle* style=opt.widget?opt.widget->style():nullptr;
        if(edge.isValid())paintEdged(p,opt,edge);
        else if(style)style->drawControl(QStyle::CE_ItemViewItem,&opt,p,opt.widget);else QStyledItemDelegate::paint(p,opt,index);
        const auto counts=countsData.toList();
        const QSize icon=option.decorationSize.isValid()&&!option.decorationSize.isEmpty()?option.decorationSize:QSize(17,20);
        const auto slotLeft=[&](int k){return option.rect.right()-6-(4-k)*Slot+1;};
        p->save();p->setRenderHint(QPainter::Antialiasing);
        const auto merit=index.data(gapRosetteMeritRole).toString();
        if(!merit.isEmpty()){p->setPen(QColor("#ffd700"));p->setFont(option.font);
            p->drawText(QRect(option.rect.left(),option.rect.top(),slotLeft(0)-4-option.rect.left(),option.rect.height()),Qt::AlignRight|Qt::AlignVCenter,merit);}
        QList<int> amounts;for(const auto& count:counts)amounts.append(count.toInt());
        if(amounts.isEmpty())amounts.append(0);
        if(amounts[0]==0&&!goldIcon.isNull())amounts[0]=1;  // a Gold known before its coins are read
        QList<int> waiting;for(const auto& count:index.data(gapRosetteWaitingRole).toList())waiting.append(count.toInt());
        // The badge stands 3 px above its rosette, its edge included. Kept inside the row: the row above, drawn again under
        // the pointer, would wipe what stands on it (Alex, 23 Dec 2026).
        const int middle=std::max(option.rect.center().y(),option.rect.top()+3+icon.height()/2);
        paintGapRosetteCounts(p,slotLeft(0),middle,icon,amounts,option.font,waiting);
        p->restore();
    }
    QSize sizeHint(const QStyleOptionViewItem& option,const QModelIndex& index)const override{
        auto size=QStyledItemDelegate::sizeHint(option,index);const auto merit=index.data(gapRosetteMeritRole).toString();
        if(index.data(gapRosetteCountsRole).isValid()){
            QStyleOptionViewItem opt(option);initStyleOption(&opt,index);
            size.setWidth(QFontMetrics(option.font).horizontalAdvance(opt.text)+QFontMetrics(option.font).horizontalAdvance(QStringLiteral("28.888"))+4*Slot+28);
            return size;
        }
        if(!merit.isEmpty())size.rwidth()+=QFontMetrics(option.font).horizontalAdvance(merit)+14;return size;
    }
private:
    // The coloured edge of the row, and the words clear of it. Windows' style leaves the six pixels of the table's
    // padding before them; Ubuntu's does not, and the edge bit into the first letter.
    static void paintEdged(QPainter* p,QStyleOptionViewItem opt,const QColor& edge){
        const auto* style=opt.widget?opt.widget->style():QApplication::style();const auto whole=opt.rect;
        const int clear=std::max(0,6-(style->subElementRect(QStyle::SE_ItemViewItemText,&opt,opt.widget).left()-whole.left()));
        const auto line=[&]{p->fillRect(QRect(whole.left(),whole.top()+3,3,whole.height()-6),edge);};
        if(!clear){style->drawControl(QStyle::CE_ItemViewItem,&opt,p,opt.widget);line();return;}
        const QString words=std::exchange(opt.text,QString());
        style->drawControl(QStyle::CE_ItemViewItem,&opt,p,opt.widget);
        opt.text=words;opt.rect.adjust(0,0,-clear,0);
        p->save();p->setClipRect(whole.adjusted(clear,0,0,0),Qt::IntersectClip);p->translate(clear,0);
        style->drawControl(QStyle::CE_ItemViewItem,&opt,p,opt.widget);p->restore();
        line();
    }
protected:
    void initStyleOption(QStyleOptionViewItem* option,const QModelIndex& index)const override{
        QStyledItemDelegate::initStyleOption(option,index);
        // Keep the same text rectangle on ordinary and decorated rows.
        // The view supplies one icon size for this complete column.
        option->features|=QStyleOptionViewItem::HasDecoration;
        option->decorationPosition=QStyleOptionViewItem::Right;
        option->decorationAlignment=Qt::AlignRight|Qt::AlignVCenter;
    }
};
// Discovery/record decoration only. Audit evidence and wallet crediting are
// deliberately supplied by their existing authoritative views, never by merit.
inline QString gapRosetteDescription(MeritTier tier,bool referenceImprovement){
    QString category;
    switch(tier){
    case MeritTier::NearMiss:category="Rust discovery";break;
    case MeritTier::Bronze:category="Bronze discovery";break;
    case MeritTier::Silver:category="Silver discovery";break;
    case MeritTier::Gold:category="Gold discovery";break;
    default:break;
    }
    if(referenceImprovement)category=category.isEmpty()?"Reference improvement":category+" · reference improvement";
    return category;
}
inline QIcon gapRosetteIcon(MeritTier tier,bool referenceImprovement){
    if(tier==MeritTier::Ordinary&&!referenceImprovement)return {};
    const int key=int(tier)*2+int(referenceImprovement);
    static QHash<int,QIcon> cache;
    if(const auto found=cache.constFind(key);found!=cache.cend())return *found;
    const QColor base=referenceImprovement?QColor("#e9c85c"):meritColor(tier);
    QIcon icon;
    for(const int scale:{1,2,3}){
        QPixmap pixmap(24*scale,28*scale);pixmap.setDevicePixelRatio(scale);pixmap.fill(Qt::transparent);
        QPainter p(&pixmap);p.setRenderHint(QPainter::Antialiasing);p.setPen(Qt::NoPen);
        p.setBrush(referenceImprovement?QColor("#43ac87"):base.darker(125));
        p.drawPolygon(QPolygonF{{7,15},{4,26},{9,23},{12,26},{13,16}});
        p.setBrush(base.darker(110));p.drawPolygon(QPolygonF{{12,16},{13,26},{17,23},{21,26},{17,15}});
        const QPointF center(12,10.5);const double step=std::acos(-1.)/16;
        for(int fold=0;fold<32;++fold){
            const double a=fold*step,b=(fold+1)*step;
            const QPointF outer=center+QPointF(std::cos(a),std::sin(a))*(fold%2?8.2:10.0);
            const QPointF next=center+QPointF(std::cos(b),std::sin(b))*((fold+1)%2?8.2:10.0);
            p.setBrush(referenceImprovement&&fold%4<2?QColor("#43ac87"):fold%2?base.darker(112):base.lighter(113));
            p.drawPolygon(QPolygonF{center,outer,next});
        }
        p.setPen(QPen(base.lighter(135),.8));p.setBrush(QColor("#10272c"));p.drawEllipse(center,5.7,5.7);
        p.setPen(Qt::NoPen);p.setBrush(base);
        if(referenceImprovement){
            QPolygonF star;
            for(int i=0;i<10;++i){const double a=i*std::acos(-1.)/5-std::acos(-1.)/2;star<<center+QPointF(std::cos(a),std::sin(a))*(i%2?1.8:4.0);}
            p.drawPolygon(star);
        }else p.drawEllipse(center,2.3,2.3);
        p.end();icon.addPixmap(pixmap);
        // Selection highlights the row without recoloring its discovery tier.
        icon.addPixmap(pixmap,QIcon::Selected);icon.addPixmap(pixmap,QIcon::Active);
    }
    cache.insert(key,icon);return icon;
}
}
