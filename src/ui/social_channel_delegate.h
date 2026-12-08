#pragma once
#include "ui/social_dark.h"
#include <QPainter>
#include <QPainterPath>
#include <QStyledItemDelegate>

namespace pgn::ui {
constexpr int ChannelUnreadRole=Qt::UserRole+70;
constexpr int ChannelNameRole=Qt::UserRole+71;
inline QString SocialUnreadLabel(int unread){return unread>99?QStringLiteral("99+"):QString::number(unread);}
// One channel in the rail: "#", its name, and how many messages wait there.
// A channel with something new is brighter and carries a mark on its left edge.
class SocialChannelDelegate final:public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QSize sizeHint(const QStyleOptionViewItem&,const QModelIndex&)const override{return {120,34};}
    static QRect badgeRect(const QRect& row,const QFontMetrics& metrics,int unread){
        if(unread<=0)return {};
        const int width=qMax(20,metrics.horizontalAdvance(SocialUnreadLabel(unread))+12);
        return {row.right()-8-width,row.center().y()-9,width,19};
    }
    void paint(QPainter* painter,const QStyleOptionViewItem& option,const QModelIndex& index)const override{
        namespace D=SocialDark;
        painter->save();painter->setRenderHint(QPainter::Antialiasing);
        const QRect row=option.rect.adjusted(4,2,-4,-2);
        const bool selected=option.state&QStyle::State_Selected,hover=option.state&QStyle::State_MouseOver;
        const int unread=index.data(ChannelUnreadRole).toInt();
        if(selected||hover){QPainterPath path;path.addRoundedRect(row,7,7);painter->fillPath(path,D::color(selected?D::Selected:D::Surface));}
        if(option.state&QStyle::State_HasFocus){painter->setPen(QPen(D::color(D::Accent),1));painter->setBrush(Qt::NoBrush);painter->drawRoundedRect(QRectF(row).adjusted(.5,.5,-.5,-.5),7,7);}
        if(unread>0&&!selected){painter->setPen(Qt::NoPen);painter->setBrush(D::color(D::Accent));painter->drawRoundedRect(QRect(option.rect.left(),row.center().y()-5,3,11),1.5,1.5);}
        QFont font=option.font;font.setPixelSize(14);font.setWeight(unread>0||selected?QFont::DemiBold:QFont::Normal);painter->setFont(font);
        const QFontMetrics metrics(font);
        painter->setPen(D::color(D::TextFaint));painter->drawText(QRect(row.left()+9,row.top(),16,row.height()),Qt::AlignVCenter|Qt::AlignLeft,"#");
        QFont small=option.font;small.setPixelSize(11);small.setWeight(QFont::Bold);const QFontMetrics smallMetrics(small);
        const QRect badge=badgeRect(row,smallMetrics,unread);
        const int right=badge.isValid()?badge.left()-6:row.right()-8;
        painter->setPen(D::color(selected||unread>0?D::Text:hover?D::TextSoft:D::TextMuted));
        const QRect nameRect(row.left()+27,row.top(),qMax(0,right-row.left()-27),row.height());
        painter->drawText(nameRect,Qt::AlignVCenter|Qt::AlignLeft,metrics.elidedText(index.data(ChannelNameRole).toString(),Qt::ElideRight,nameRect.width()));
        if(badge.isValid()){painter->setPen(Qt::NoPen);painter->setBrush(D::color(D::Accent));painter->drawRoundedRect(badge,9.5,9.5);
            painter->setFont(small);painter->setPen(D::color(D::Deep));painter->drawText(badge,Qt::AlignCenter,SocialUnreadLabel(unread));}
        painter->restore();
    }
};
} // namespace pgn::ui
