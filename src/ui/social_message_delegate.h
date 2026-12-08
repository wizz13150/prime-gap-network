#pragma once
#include "social/social_bbcode.h"
#include "social/social_timeline.h"
#include "ui/social_dark.h"
#include "ui/social_presentation.h"
#include <QAbstractTextDocumentLayout>
#include <QCache>
#include <QListWidget>
#include <QPainter>
#include <QPainterPath>
#include <QRegularExpression>
#include <QTextCursor>
#include <QStyledItemDelegate>
#include <QTextBlock>
#include <cmath>
#include <memory>
namespace pgn::ui {
// One conversation row. The row's data is a social::TimelineRow stored whole
// in the item; the text layout of each body is built once per (content, width)
// and reused for measuring, painting and hit-testing.
enum SocialMessageItemRole { MessageRowRole=Qt::UserRole+60 };
namespace SocialMessageMetrics {
constexpr int AvatarLeft=16,Avatar=38,TextLeft=68,Right=28;
constexpr int DayBand=40,NewBand=22,GroupTop=12,NameLine=22,GroupedTop=1,Bottom=2,NoteLine=18;
constexpr int BodyPixels=15;
constexpr int ReplyLine=20;       // "answering …" above the name of a reply
}
class SocialMessageDelegate final:public QStyledItemDelegate {
    struct Layout { std::unique_ptr<QTextDocument> body;int height{}; };
    mutable QCache<QPair<quint64,int>,Layout> cache_{1200};
    mutable int built_{};
    mutable bool probed_{};
    static QFont face(int pixels,QFont::Weight weight=QFont::Normal){QFont f("Segoe UI");f.setPixelSize(pixels);f.setWeight(weight);return f;}
    int listWidth(const QStyleOptionViewItem& option)const{
        const auto* list=qobject_cast<const QListWidget*>(parent());return list?list->viewport()->width():option.rect.width();
    }
    static int bodyWidth(int width){return qMax(160,width-SocialMessageMetrics::TextLeft-SocialMessageMetrics::Right);}
    const Layout& layout(const social::TimelineRow& row,int width)const{
        const QPair<quint64,int> key{qHash(row.body)^(quint64(row.bbcode)<<1)^(quint64(row.mentionsMe)<<2),bodyWidth(width)};
        if(const auto* found=cache_.object(key))return *found;
        auto* made=new Layout;made->body=std::make_unique<social::bbcode::Document>();
        made->body->setDefaultFont(face(SocialMessageMetrics::BodyPixels));made->body->setDocumentMargin(0);
        social::bbcode::render(*made->body,row.body,social::bbcode::MaxSource,SocialDark::bbcode());
        decorate(*made->body);
        for(auto block=made->body->begin();block.isValid();block=block.next())if(block.layout())block.layout()->setCacheEnabled(true);
        made->body->setTextWidth(key.second);made->height=int(std::ceil(made->body->size().height()));
        ++built_;cache_.insert(key,made);return *made;
    }
    // Web addresses become links that can be clicked, and "@name" stands out.
    // Done on the laid-out text, so the stored message is never rewritten.
    static void decorate(QTextDocument& document){
        static const QRegularExpression address(R"(https?://[^\s<>\[\]()"]+)");
        static const QRegularExpression mention(R"((?<![\w@/])@[\p{L}\p{N}_.\-]{2,32})",QRegularExpression::UseUnicodePropertiesOption);
        const QString text=document.toPlainText();
        const auto mark=[&](int start,int length,const QTextCharFormat& format){QTextCursor cursor(&document);cursor.setPosition(start);cursor.setPosition(start+length,QTextCursor::KeepAnchor);cursor.mergeCharFormat(format);};
        for(auto found=address.globalMatch(text);found.hasNext();){
            const auto match=found.next();QString url=match.captured();
            while(!url.isEmpty()&&QStringLiteral(".,;:!?'").contains(url.back()))url.chop(1);
            if(!social::bbcode::webUrl(url))continue;
            QTextCharFormat link;link.setAnchor(true);link.setAnchorHref(url);link.setForeground(SocialDark::color(SocialDark::Link));link.setFontUnderline(true);
            mark(match.capturedStart(),url.size(),link);
        }
        for(auto found=mention.globalMatch(text);found.hasNext();){
            const auto match=found.next();QTextCharFormat name;name.setForeground(SocialDark::color(SocialDark::Accent));name.setFontWeight(QFont::DemiBold);
            mark(match.capturedStart(),match.capturedLength(),name);
        }
    }
    // Vertical offsets of one row, shared by sizeHint, paint and bodyOrigin.
    struct Frame { int day{},fresh{},head{},reply{},name{},body{},note{},height{}; };
    Frame frame(const social::TimelineRow& row,int width)const{
        namespace M=SocialMessageMetrics;Frame f;int y=0;
        if(row.dayStart){f.day=y;y+=M::DayBand;}
        if(row.firstNew){f.fresh=y;y+=M::NewBand;}
        f.head=y;
        if(row.groupStart){y+=M::GroupTop;if(!row.replyTo.isEmpty()){f.reply=y;y+=M::ReplyLine;}f.name=y;y+=M::NameLine;}
        else y+=M::GroupedTop;
        f.body=y;y+=layout(row,width).height;
        if(row.delivery==social::Delivery::Failed){f.note=y;y+=M::NoteLine;}
        f.height=y+M::Bottom;return f;
    }
public:
    explicit SocialMessageDelegate(QObject* parent):QStyledItemDelegate(parent){}
    // Text layouts built so far: a refresh that changes nothing builds none.
    int layoutsBuilt()const{return built_;}
    static social::TimelineRow row(const QModelIndex& index){return index.data(MessageRowRole).value<social::TimelineRow>();}
    QSize sizeHint(const QStyleOptionViewItem& option,const QModelIndex& index)const override{
        const int width=listWidth(option);return {width,frame(row(index),width).height};
    }
    // Where the body text starts inside the row, for hit-testing links.
    QPoint bodyOrigin(const QStyleOptionViewItem& option,const QModelIndex& index)const{
        return {option.rect.left()+SocialMessageMetrics::TextLeft,option.rect.top()+frame(row(index),option.rect.width()).body};
    }
    // The web address under a point of the row, if any.
    QString linkAt(const QStyleOptionViewItem& option,const QModelIndex& index,const QPoint& point)const{
        const auto message=row(index);
        return layout(message,option.rect.width()).body->documentLayout()->anchorAt(point-bodyOrigin(option,index));
    }
    // The "answering …" line of a reply; clicking it shows the original.
    QRect replyRect(const QStyleOptionViewItem& option,const QModelIndex& index)const{
        const auto message=row(index);if(message.replyTo.isEmpty()||!message.groupStart)return {};
        return {option.rect.left()+SocialMessageMetrics::TextLeft,option.rect.top()+frame(message,option.rect.width()).reply,bodyWidth(option.rect.width()),SocialMessageMetrics::ReplyLine};
    }
    void paint(QPainter* painter,const QStyleOptionViewItem& option,const QModelIndex& index)const override{
        namespace D=SocialDark;namespace M=SocialMessageMetrics;
        const auto message=row(index);const auto f=frame(message,option.rect.width());const auto& r=option.rect;
        const bool hover=option.state&QStyle::State_MouseOver,selected=option.state&QStyle::State_Selected;
        const bool waiting=message.delivery!=social::Delivery::Published;
        const auto now=QDateTime::currentDateTime();const QTimeZone zone(QTimeZone::LocalTime);
        painter->save();painter->setRenderHint(QPainter::Antialiasing);
        painter->fillRect(r,D::color(D::Base));
        const QRect content(r.left(),r.top()+f.head+(message.groupStart?M::GroupTop-4:0),r.width(),r.bottom()-(r.top()+f.head)-(message.groupStart?M::GroupTop-4:0)+1);
        if(message.mentionsMe){painter->fillRect(content,D::color(D::MentionFill));painter->fillRect(QRect(content.left(),content.top(),2,content.height()),D::color(D::MentionEdge));}
        else if(selected)painter->fillRect(content,D::color(D::Surface));
        else if(hover)painter->fillRect(content,D::color(D::Hover));
        if(message.dayStart){
            painter->setFont(face(11,QFont::DemiBold));
            const auto title=social::timelineDayLabel(message.time.toTimeZone(zone).date(),now.date());
            const int label=painter->fontMetrics().horizontalAdvance(title)+24,center=r.center().x(),y=r.top()+f.day+M::DayBand/2;
            painter->setPen(QPen(D::color(D::Border),1));painter->drawLine(r.left()+16,y,center-label/2-6,y);painter->drawLine(center+label/2+6,y,r.right()-16,y);
            painter->setPen(D::color(D::TextMuted));painter->drawText(QRect(center-label/2,y-10,label,20),Qt::AlignCenter,title);
        }
        if(message.firstNew){
            const int y=r.top()+f.fresh+M::NewBand/2;painter->setFont(face(10,QFont::Bold));
            const int tag=painter->fontMetrics().horizontalAdvance("NEW")+12;
            painter->setPen(QPen(D::color(D::Danger),1));painter->drawLine(r.left()+16,y,r.right()-16-tag,y);
            painter->setPen(Qt::NoPen);painter->setBrush(D::color(D::Danger));painter->drawRoundedRect(QRect(r.right()-16-tag,y-8,tag,16),4,4);
            painter->setPen(D::color(D::Deep));painter->drawText(QRect(r.right()-16-tag,y-8,tag,16),Qt::AlignCenter,"NEW");
        }
        const auto author=SocialDisplayName(message.authorId,message.author);
        if(message.groupStart){
            const int top=r.top()+f.name;
            if(!message.replyTo.isEmpty()){
                // A hook from the avatar to the words being answered.
                const int line=r.top()+f.reply+M::ReplyLine/2,from=r.left()+M::AvatarLeft+M::Avatar/2,to=r.left()+M::TextLeft-6;
                QPainterPath hook;hook.moveTo(from,top-2);hook.lineTo(from,line+5);hook.quadTo(from,line,from+5,line);hook.lineTo(to,line);
                painter->setPen(QPen(D::color(D::BorderStrong),1.5));painter->setBrush(Qt::NoBrush);painter->drawPath(hook);
                const QRect area(r.left()+M::TextLeft,r.top()+f.reply,bodyWidth(r.width()),M::ReplyLine);
                if(message.replyMissing){
                    QFont faint=face(12);faint.setItalic(true);painter->setFont(faint);painter->setPen(D::color(D::TextFaint));
                    painter->drawText(area,Qt::AlignLeft|Qt::AlignVCenter,"Original message not loaded");
                }else{
                    painter->setFont(face(12,QFont::DemiBold));painter->setPen(D::color(D::TextSoft));
                    const auto who=painter->fontMetrics().elidedText(message.replyAuthor,Qt::ElideRight,area.width()/3);const int used=painter->fontMetrics().horizontalAdvance(who)+8;
                    painter->drawText(area,Qt::AlignLeft|Qt::AlignVCenter,who);
                    painter->setFont(face(12));painter->setPen(D::color(D::TextMuted));
                    painter->drawText(area.adjusted(used,0,0,0),Qt::AlignLeft|Qt::AlignVCenter,painter->fontMetrics().elidedText(message.replyExcerpt,Qt::ElideRight,qMax(0,area.width()-used)));
                }
            }
            const QRect avatar(r.left()+M::AvatarLeft,top,M::Avatar,M::Avatar);
            painter->setOpacity(waiting?.6:1);painter->setPen(Qt::NoPen);painter->setBrush(SocialAvatarColor(message.authorId));painter->drawEllipse(avatar);
            painter->setFont(face(13,QFont::DemiBold));painter->setPen(D::color(D::Text));painter->drawText(avatar,Qt::AlignCenter,SocialAvatarInitials(message.authorId,author));
            painter->setOpacity(1);
            painter->setFont(face(15,QFont::DemiBold));
            if(!probed_&&parent()){probed_=true;parent()->setProperty("pgn_actual_author_font",SocialActualFont(painter->font()));
                parent()->setProperty("pgn_actual_body_font",SocialActualFont(face(M::BodyPixels)));}
            painter->setPen(D::color(message.own?D::Accent:D::Text));
            const auto name=painter->fontMetrics().elidedText(author,Qt::ElideRight,qMax(80,r.width()-M::TextLeft-220));
            const QRect nameRect(r.left()+M::TextLeft,top-2,painter->fontMetrics().horizontalAdvance(name)+2,M::NameLine);
            painter->drawText(nameRect,Qt::AlignLeft|Qt::AlignVCenter,name);
            QString stamp=social::timelineStamp(message.time,now,zone);
            if(message.pinned)stamp+=QString::fromUtf8(" · pinned");
            if(message.delivery==social::Delivery::Sending)stamp=QString::fromUtf8("sending…");
            else if(message.delivery==social::Delivery::Failed)stamp="not sent";
            painter->setFont(face(11));painter->setPen(D::color(message.delivery==social::Delivery::Failed?D::Danger:D::TextFaint));
            painter->drawText(QRect(nameRect.right()+8,top-1,220,M::NameLine),Qt::AlignLeft|Qt::AlignVCenter,stamp);
        }else if(hover||waiting){
            painter->setFont(face(10));painter->setPen(D::color(message.delivery==social::Delivery::Failed?D::Danger:D::TextFaint));
            painter->drawText(QRect(r.left(),r.top()+f.body+1,M::TextLeft-8,18),Qt::AlignRight|Qt::AlignVCenter,
                              message.delivery==social::Delivery::Sending?QString::fromUtf8("…"):message.delivery==social::Delivery::Failed?QString("!"):social::timelineClock(message.time,zone));
        }
        painter->save();painter->translate(r.left()+M::TextLeft,r.top()+f.body);painter->setOpacity(waiting?.55:1);
        QAbstractTextDocumentLayout::PaintContext context;context.palette.setColor(QPalette::Text,D::color(D::TextSoft));
        context.clip=QRectF(0,0,bodyWidth(r.width()),layout(message,r.width()).height);
        layout(message,r.width()).body->documentLayout()->draw(painter,context);painter->restore();
        if(message.delivery==social::Delivery::Failed){
            painter->setFont(face(12));painter->setPen(D::color(D::Danger));
            painter->drawText(QRect(r.left()+M::TextLeft,r.top()+f.note,bodyWidth(r.width()),M::NoteLine),Qt::AlignLeft|Qt::AlignVCenter,
                              painter->fontMetrics().elidedText(message.deliveryNote.isEmpty()?QString("Not sent. Press Enter in the message box to try again."):message.deliveryNote,Qt::ElideRight,bodyWidth(r.width())));
        }
        painter->restore();
    }
};
}
