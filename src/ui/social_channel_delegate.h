#pragma once
#include "ui/social_dark.h"
#include "ui/social_miner_profile_panel.h"
#include <QPainter>
#include <QPainterPath>
#include <QStyledItemDelegate>

namespace pgn::ui {
constexpr int ChannelUnreadRole=Qt::UserRole+70;
constexpr int ChannelNameRole=Qt::UserRole+71;
constexpr int ChannelCategoryRole=Qt::UserRole+72;   // on the first channel of a group: its title, drawn above it
constexpr int ChannelRecordWindowRole=Qt::UserRole+73;
constexpr int ChannelRecordFoldRole=Qt::UserRole+74;
constexpr int ChannelRecordMeritRole=Qt::UserRole+75;   // the best merit of a period, beside its name
constexpr int ChannelCategoryHeight=38;
inline QString SocialUnreadLabel(int unread){return unread>99?QStringLiteral("99+"):QString::number(unread);}
// One channel in the rail: "#", its name, and how many messages wait there.
// A channel with something new is brighter and carries a mark on its left edge.
class SocialChannelDelegate final:public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    static int categoryHeight(const QModelIndex& index){return index.data(ChannelCategoryRole).toString().isEmpty()?0:ChannelCategoryHeight;}
    QSize sizeHint(const QStyleOptionViewItem&,const QModelIndex& index)const override{return {120,34+categoryHeight(index)};}
    static QRect badgeRect(const QRect& row,const QFontMetrics& metrics,int unread){
        if(unread<=0)return {};
        const int width=qMax(20,metrics.horizontalAdvance(SocialUnreadLabel(unread))+12);
        return {row.right()-8-width,row.center().y()-9,width,19};
    }
    void paint(QPainter* painter,const QStyleOptionViewItem& option,const QModelIndex& index)const override{
        namespace D=SocialDark;
        painter->save();painter->setRenderHint(QPainter::Antialiasing);
        const QRect row=option.rect.adjusted(4,2+categoryHeight(index),-4,-2);
        if(const auto category=index.data(ChannelCategoryRole).toString();!category.isEmpty()){
            const QRect head(option.rect.left()+4,option.rect.top(),option.rect.width()-8,ChannelCategoryHeight);
            painter->setPen(QPen(D::color(D::Border),1));painter->drawLine(head.left(),head.top()+8,head.right(),head.top()+8);
            QFont title=option.font;title.setPixelSize(12);title.setWeight(QFont::Normal);painter->setFont(title);painter->setPen(D::color(D::TextMuted));
            painter->drawText(head.adjusted(0,14,0,0),Qt::AlignLeft|Qt::AlignVCenter,QFontMetrics(title).elidedText(category,Qt::ElideRight,head.width()));}
        const bool selected=option.state&QStyle::State_Selected,hover=option.state&QStyle::State_MouseOver;
        const int unread=index.data(ChannelUnreadRole).toInt();
        if(selected||hover){QPainterPath path;path.addRoundedRect(row,7,7);painter->fillPath(path,D::color(selected?D::Selected:D::Surface));}
        if(option.state&QStyle::State_HasFocus){painter->setPen(QPen(D::color(D::Accent),1));painter->setBrush(Qt::NoBrush);painter->drawRoundedRect(QRectF(row).adjusted(.5,.5,-.5,-.5),7,7);}
        if(unread>0&&!selected){painter->setPen(Qt::NoPen);painter->setBrush(D::color(D::Accent));painter->drawRoundedRect(QRect(option.rect.left(),row.center().y()-5,3,11),1.5,1.5);}
        QFont font=option.font;font.setPixelSize(14);font.setWeight(unread>0||selected?QFont::DemiBold:QFont::Normal);painter->setFont(font);
        const QFontMetrics metrics(font);
        painter->setPen(D::color(D::TextFaint));
        const bool child=index.data(ChannelRecordWindowRole).isValid();
        const auto fold=index.data(ChannelRecordFoldRole);
        if(child){
            // The branch of a thread: a stem, a round elbow, and a point that lights when a record waits there.
            const qreal x=row.left()+14.5,y=row.center().y()+.5;
            const QColor point=D::color(selected||unread>0?D::Accent:D::TextFaint);
            painter->setBrush(Qt::NoBrush);painter->setPen(QPen(D::color(D::BorderStrong),1.4));
            QPainterPath branch(QPointF(x,option.rect.top()-1));branch.lineTo(x,y-7);branch.quadTo(x,y,x+7,y);branch.lineTo(x+11,y);
            if(index.data(ChannelRecordWindowRole).toInt()<2){branch.moveTo(x,y-7);branch.lineTo(x,option.rect.bottom()+1);}
            painter->drawPath(branch);painter->setPen(Qt::NoPen);painter->setBrush(point);painter->drawEllipse(QPointF(x+15,y),2.6,2.6);
        }else if(fold.isValid()){
            const QPoint center(row.left()+14,row.center().y());
            QPolygon chevron;
            if(fold.toBool())chevron<<center+QPoint(-4,-2)<<center+QPoint(0,2)<<center+QPoint(4,-2);
            else chevron<<center+QPoint(-2,-4)<<center+QPoint(2,0)<<center+QPoint(-2,4);
            painter->drawPolyline(chevron);
        }else painter->drawText(QRect(row.left()+9,row.top(),16,row.height()),Qt::AlignVCenter|Qt::AlignLeft,"#");
        QFont small=option.font;small.setPixelSize(11);small.setWeight(QFont::Bold);const QFontMetrics smallMetrics(small);
        const QRect badge=badgeRect(row,smallMetrics,unread);
        int right=badge.isValid()?badge.left()-6:row.right()-8;
        if(const auto best=index.data(ChannelRecordMeritRole);best.isValid()&&!badge.isValid()){
            const auto hundredths=qRound64(best.toDouble()*100);const auto words=social::meritLabel(quint64(hundredths));
            QFont figure=option.font;figure.setPixelSize(12);figure.setWeight(QFont::DemiBold);painter->setFont(figure);painter->setPen(meritInk(quint64(hundredths),hundredths>=4000));
            const int wide=QFontMetrics(figure).horizontalAdvance(words);painter->drawText(QRect(right-wide,row.top(),wide,row.height()),Qt::AlignCenter,words);right-=wide+8;painter->setFont(font);}
        painter->setPen(D::color(selected||unread>0?D::Text:hover?D::TextSoft:D::TextMuted));
        const int indent=child?38:27;
        const QRect nameRect(row.left()+indent,row.top(),qMax(0,right-row.left()-indent),row.height());
        painter->drawText(nameRect,Qt::AlignVCenter|Qt::AlignLeft,metrics.elidedText(index.data(ChannelNameRole).toString(),Qt::ElideRight,nameRect.width()));
        if(badge.isValid()){painter->setPen(Qt::NoPen);painter->setBrush(D::color(D::Accent));painter->drawRoundedRect(badge,9.5,9.5);
            painter->setFont(small);painter->setPen(D::color(D::Deep));painter->drawText(badge,Qt::AlignCenter,SocialUnreadLabel(unread));}
        painter->restore();
    }
};
} // namespace pgn::ui
