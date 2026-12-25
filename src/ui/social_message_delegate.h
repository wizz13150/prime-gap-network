#pragma once
#include "social/social_bbcode.h"
#include "social/social_timeline.h"
#include "social/social_link_preview.h"
#include "ui/gap_rosette.h"
#include "ui/motion_material.h"
#include "ui/social_dark.h"
#include "ui/social_emoji.h"
#include "ui/social_miner_profile_panel.h"
#include "ui/social_presentation.h"
#include "ui/social_face_cache.h"
#include "ui/social_icons.h"
#include <QAbstractTextDocumentLayout>
#include <QAbstractItemView>
#include <QBuffer>
#include <QImageReader>
#include <QTextLayout>
#include <QHelpEvent>
#include <QToolTip>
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
enum SocialMessageItemRole { MessageRowRole=Qt::UserRole+60,JumpedRole=Qt::UserRole+62 };
namespace SocialMessageMetrics {
constexpr int AvatarLeft=16,Avatar=38,TextLeft=68,Right=28;
constexpr int DayBand=40,NewBand=22,GroupTop=12,NameLine=22,GroupedTop=1,Bottom=2,NoteLine=18;
constexpr int BodyPixels=15;
constexpr int EmojiInline=20;      // an emoji inside a sentence, the height of its line
constexpr int EmojiAlone=44;       // the emoji of a message made only of emoji, as in Discord
constexpr int PreviewTop=6,PreviewHigh=84,PreviewWide=440,PreviewPicture=104;   // a link's card under a message: room above, its size, the room of its picture
constexpr int ChipHigh=24,ChipGap=6,ChipTop=4,ChipEmoji=17;   // a reaction under a message: its cell, the room between cells and above them, its picture
constexpr int EmojiExcerpt=15;     // in the excerpt of the message someone answers
constexpr int EmojiAloneMost=30;   // beyond that many they are shown at the size of the text
constexpr int CardGap=6;          // air above and below a chain card
constexpr int CardHeight=62;
constexpr int ReplyLine=20;       // "answering …" above the name of a reply
}
class SocialMessageDelegate final:public QStyledItemDelegate {
public:
    // A reaction that changed at the last reading (Alex, 24 Dec 2026, choice 44A): the reader's own one is pressed and
    // settles, somebody else's only appears, and the count rolls. The cells are already in their final place.
    struct ReactionMove{QString message,emoji,before;bool fresh{},pressed{},wasMine{};};
private:
    struct Layout { std::unique_ptr<QTextDocument> body;int height{}; };
    mutable QCache<QPair<quint64,int>,Layout> cache_{1200};
    mutable int built_{};
    mutable bool probed_{};
    QString highlight_;   // the searched words, marked in every body that contains them
    mutable QCache<QString,QPixmap> pictures_{8192};   // the pictures of the link cards already read, by the message that carries them; 8 MB together at most (the cost is in kilobytes)
    QVector<ReactionMove> moved_;double movedMs_{};double glow_{1};
    const ReactionMove* moveOf(const QString& message,const QString& emoji)const{
        for(const auto& m:moved_)if(m.emoji==emoji&&m.message==message)return &m;
        return nullptr;}
    // The size of the emoji of a reaction the reader just chose: down, up, then at rest.
    static double pressedSize(double ms,bool fresh){
        using motion::soft;
        if(ms<160)return motion::between(fresh?.3:1,.8,soft(ms/160));
        if(ms<420)return motion::between(.8,1.25,soft((ms-160)/260));
        return motion::between(1.25,1,soft(motion::part(ms,420,660)));}
    QPoint pointer_{-1,-1};bool canEdit_{},canReact_{};   // where the pointer is in the list; whether one's own messages can be corrected now; whether the reader may react here
    static QFont face(int pixels,QFont::Weight weight=QFont::Normal){QFont f("Segoe UI");f.setPixelSize(pixels);f.setWeight(weight);return f;}
    int listWidth(const QStyleOptionViewItem& option)const{
        const auto* list=qobject_cast<const QListWidget*>(parent());return list?list->viewport()->width():option.rect.width();
    }
    static int bodyWidth(int width){return qMax(160,width-SocialMessageMetrics::TextLeft-SocialMessageMetrics::Right);}
    const Layout& layout(const social::TimelineRow& row,int width)const{
        // A body without the searched words keeps its layout while the search changes.
        const bool marked=!highlight_.isEmpty()&&row.body.contains(highlight_,Qt::CaseInsensitive);
        const QPair<quint64,int> key{qHash(row.body)^(quint64(row.bbcode)<<1)^(quint64(row.mentionsMe)<<2)^(marked?qHash(highlight_.toCaseFolded())<<3|1u<<3:0),bodyWidth(width)};
        if(const auto* found=cache_.object(key))return *found;
        auto* made=new Layout;made->body=std::make_unique<social::bbcode::Document>();
        made->body->setDefaultFont(face(SocialMessageMetrics::BodyPixels));made->body->setDocumentMargin(0);
        social::bbcode::render(*made->body,row.body,social::bbcode::MaxSource,SocialDark::bbcode());
        decorate(*made->body);
        if(marked)mark(*made->body,highlight_);
        // Emoji become the pictures that come with Horizon, last, so that the places found above stay as they are.
        SocialEmojiInDocument(*made->body,SocialMessageMetrics::EmojiInline,SocialMessageMetrics::EmojiAlone,SocialMessageMetrics::EmojiAloneMost);
        for(auto block=made->body->begin();block.isValid();block=block.next())if(block.layout())block.layout()->setCacheEnabled(true);
        made->body->setTextWidth(key.second);made->height=int(std::ceil(made->body->size().height()));
        ++built_;cache_.insert(key,made);return *made;
    }
    // Web addresses become links that can be clicked, and "@name" stands out.
    // Done on the laid-out text, so the stored message is never rewritten.
    static void decorate(QTextDocument& document){
        static const QRegularExpression mention(R"((?<![\w@/])@[\p{L}\p{N}_.\-]{2,32})",QRegularExpression::UseUnicodePropertiesOption);
        const QString text=document.toPlainText();
        const auto mark=[&](int start,int length,const QTextCharFormat& format){QTextCursor cursor(&document);cursor.setPosition(start);cursor.setPosition(start+length,QTextCursor::KeepAnchor);cursor.mergeCharFormat(format);};
        // The addresses, cut by the one cutter (social_link_preview.h): what is underlined here is what a preview speaks for.
        for(const auto& span:social::preview::linkSpans(text)){
            const QString url=text.mid(span.first,span.second);
            if(!social::bbcode::webUrl(url))continue;
            QTextCharFormat link;link.setAnchor(true);link.setAnchorHref(url);link.setForeground(SocialDark::color(SocialDark::Link));link.setFontUnderline(true);
            mark(int(span.first),int(span.second),link);
        }
        for(auto found=mention.globalMatch(text);found.hasNext();){
            const auto match=found.next();QTextCharFormat name;name.setForeground(SocialDark::color(SocialDark::Accent));name.setFontWeight(QFont::DemiBold);
            mark(match.capturedStart(),match.capturedLength(),name);
        }
    }
    // The searched words stand out in the messages found, as in Discord's search: a warm background, text unchanged.
    static void mark(QTextDocument& document,const QString& words){
        QTextCharFormat found;found.setBackground(SocialDark::color(SocialDark::MentionEdge,96));found.setForeground(SocialDark::color(SocialDark::Text));
        for(auto cursor=document.find(words);!cursor.isNull();cursor=document.find(words,cursor))cursor.mergeCharFormat(found);
    }
    // Vertical offsets of one row, shared by sizeHint, paint and bodyOrigin.
    struct Frame { int day{},fresh{},head{},reply{},name{},body{},preview{},reactions{},note{},height{}; };
    Frame frame(const social::TimelineRow& row,int width)const{
        namespace M=SocialMessageMetrics;Frame f;int y=0;
        if(row.dayStart){f.day=y;y+=M::DayBand;}
        if(row.firstNew){f.fresh=y;y+=M::NewBand;}
        f.head=y;
        if(row.kind==social::TimelineRow::Kind::Card){f.body=y+M::CardGap;f.height=f.body+M::CardHeight+M::CardGap;return f;}
        if(row.groupStart){y+=M::GroupTop;if(!row.replyTo.isEmpty()){f.reply=y;y+=M::ReplyLine;}f.name=y;y+=M::NameLine;}
        else y+=M::GroupedTop;
        f.body=y;y+=row.editing>0?row.editing:layout(row,width).height;
        if(row.editing<=0&&!row.preview.url.isEmpty()){y+=M::PreviewTop;f.preview=y;y+=M::PreviewHigh;}
        if(row.editing<=0&&!row.reactions.isEmpty()){const auto cells=chips(reactionsShown(row),width);if(!cells.isEmpty()){y+=SocialMessageMetrics::ChipTop;f.reactions=y;y+=cells.last().bottom()+1+2;}}
        if(row.delivery==social::Delivery::Failed){f.note=y;y+=M::NoteLine;}
        f.height=y+M::Bottom;return f;
    }
public:
    explicit SocialMessageDelegate(QObject* parent):QStyledItemDelegate(parent){}
    static constexpr int ReactionMs=700;
    void setMoved(QVector<ReactionMove> moved){moved_=std::move(moved);movedMs_=0;}
    void setMovedAt(double ms){movedMs_=ms;if(ms>=ReactionMs)moved_.clear();}
    bool movedNow()const{return !moved_.isEmpty();}
    void setGlow(double strength){glow_=strength;}
    // The words being searched for; false when they did not change.
    bool setHighlight(const QString& words){if(words==highlight_)return false;highlight_=words;return true;}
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
        const auto message=row(index);if(message.kind==social::TimelineRow::Kind::Card)return {};
        if(!message.preview.url.isEmpty()&&previewRect(option,index).contains(point))return message.preview.url;   // the card opens its link
        return layout(message,option.rect.width()).body->documentLayout()->anchorAt(point-bodyOrigin(option,index));
    }
    // The full date of a message, as Discord shows it under the pointer: "Friday 18 December 2026 at 22:07".
    static QString fullStamp(const QDateTime& time){return time.toTimeZone(QTimeZone::systemTimeZone()).toString("dddd d MMMM yyyy 'at' HH:mm");}
    // Where the time of a message is drawn: beside the name, or in the margin of a grouped message.
    QRect stampRect(const QStyleOptionViewItem& option,const QModelIndex& index)const{
        namespace M=SocialMessageMetrics;const auto message=row(index);if(message.kind==social::TimelineRow::Kind::Card)return {};
        const auto f=frame(message,option.rect.width());const auto& r=option.rect;
        if(!message.groupStart)return {r.left(),r.top()+f.body+1,M::TextLeft-8,18};
        const QFontMetrics name(face(15,QFont::DemiBold)),small(face(11));
        const auto shown=name.elidedText(SocialDisplayName(message.authorId,message.author),Qt::ElideRight,qMax(80,r.width()-M::TextLeft-220));
        const int left=r.left()+M::TextLeft+name.horizontalAdvance(shown)+2+8;
        return {left,r.top()+f.name-1,small.horizontalAdvance(social::timelineStamp(message.time,QDateTime::currentDateTime(),QTimeZone::systemTimeZone()))+4,M::NameLine};
    }
    bool helpEvent(QHelpEvent* event,QAbstractItemView* view,const QStyleOptionViewItem& option,const QModelIndex& index)override{
        if(event&&view&&event->type()==QEvent::ToolTip&&index.isValid()){
            const auto message=row(index);
            if(const auto tool=toolAt(option,index,event->pos());tool!=NoTool){QToolTip::showText(event->globalPos(),toolName(tool),view->viewport());return true;}
            if(!message.preview.url.isEmpty()&&previewRect(option,index).contains(event->pos())){QToolTip::showText(event->globalPos(),message.preview.url,view->viewport());return true;}
            {QString who;if(!reactionAt(option,index,event->pos(),&who).isEmpty()&&!who.isEmpty()){QToolTip::showText(event->globalPos(),who,view->viewport());return true;}}
            if(message.kind!=social::TimelineRow::Kind::Card&&stampRect(option,index).contains(event->pos())){QToolTip::showText(event->globalPos(),fullStamp(message.time),view->viewport());return true;}
        }
        return QStyledItemDelegate::helpEvent(event,view,option,index);
    }
    // Where a chain card is drawn inside its row.
    QRect cardRect(const QStyleOptionViewItem& option,const QModelIndex& index)const{
        const auto message=row(index);if(message.kind!=social::TimelineRow::Kind::Card)return {};
        return {option.rect.left()+SocialMessageMetrics::AvatarLeft,option.rect.top()+frame(message,option.rect.width()).body,
                qMin(680,option.rect.width()-SocialMessageMetrics::AvatarLeft-SocialMessageMetrics::Right),SocialMessageMetrics::CardHeight};
    }
    // A fact told by the chain, never mistaken for a message (Alex, 20 Dec 2026: side by side, the cards were all the
    // same). Three things tell one from the next: the miner's own disc and its tint, the merit in the colour the
    // leaderboard gives it, and the sign of the fact, with the period a record beats.
    void paintCard(QPainter* painter,const QRect& card,const social::TimelineRow& message,bool hover,const QDateTime& now,const QTimeZone& zone)const{
        namespace D=SocialDark;using Kind=social::ChainCard::Kind;
        const bool record=message.cardKind==Kind::MeritRecord,known=message.cardMerit>=0;
        const QColor fact=D::color(message.cardKind==Kind::Gold?D::Gold:record?D::Accent:D::Link);
        const QColor merit=known?meritInk(quint64(message.cardMerit),message.cardMerit>=4000):D::color(D::TextSoft);
        const QColor edge=record&&known?merit:fact,miner=SocialAvatarColor(message.authorId);
        const auto tint=[](QColor colour,int alpha){colour.setAlpha(alpha);return colour;};
        QPainterPath shape;shape.addRoundedRect(QRectF(card).adjusted(.5,.5,-.5,-.5),10,10);
        painter->fillPath(shape,D::color(hover?D::Raised:D::Surface));
        {QLinearGradient own(card.topLeft(),card.topRight());own.setColorAt(0,tint(miner,hover?120:96));own.setColorAt(.5,tint(miner,0));painter->fillPath(shape,own);}
        if(record){QLinearGradient won(card.topRight(),card.topLeft());won.setColorAt(0,tint(merit,58));won.setColorAt(.45,tint(merit,0));painter->fillPath(shape,won);}
        painter->setPen(QPen(tint(edge,record?150:70),1));painter->setBrush(Qt::NoBrush);painter->drawPath(shape);
        painter->save();painter->setClipPath(shape);painter->fillRect(QRect(card.left(),card.top(),4,card.height()),edge);painter->restore();
        // The miner's disc, as everywhere in Social, with the sign of the fact on its edge.
        const int middle=card.top()+card.height()/2;const QRect disc(card.left()+16,middle-19,38,38);
        if(!SocialDrawFace(painter,disc,message.authorId)){   // the miner's profile picture when the chat knows one
        painter->setPen(Qt::NoPen);painter->setBrush(miner);painter->drawEllipse(disc);
        painter->setFont(face(14,QFont::DemiBold));painter->setPen(D::color(D::Text));painter->drawText(disc,Qt::AlignCenter,SocialAvatarInitials(message.authorId,message.author));}
        const QPointF c(disc.right()-1,disc.bottom()-3);
        painter->setPen(QPen(tint(edge,170),1));painter->setBrush(D::color(D::Deep));painter->drawEllipse(c,9.5,9.5);
        if(message.cardKind==Kind::Gold)gapRosetteIcon(MeritTier::Gold,false).paint(painter,QRect(qRound(c.x())-7,qRound(c.y())-8,14,17));
        else{painter->setPen(QPen(edge,1.7,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));painter->setBrush(Qt::NoBrush);
            if(record){painter->drawPolyline(QPolygonF{{c.x()-5,c.y()+4},{c.x()-1.5,c.y()},{c.x()+1,c.y()+2},{c.x()+5,c.y()-4}});
                painter->drawPolyline(QPolygonF{{c.x()+1.8,c.y()-4},{c.x()+5,c.y()-4},{c.x()+5,c.y()-.8}});}
            else{painter->drawLine(QPointF(c.x()-4,c.y()),QPointF(c.x()+4,c.y()));painter->drawLine(QPointF(c.x(),c.y()-4),QPointF(c.x(),c.y()+4));}}
        // On the right, the merit in the leaderboard's colour and its gap.
        int right=card.right()-16;
        const auto hundredths=[](qint64 value){return QString("%1.%2").arg(value/100).arg(value%100,2,10,QChar('0'));};
        if(known){
            const QString value=hundredths(message.cardMerit),under=message.cardGap>0?QString("gap %1").arg(message.cardGap):QString("merit");
            const QFont big=face(record?24:20,QFont::DemiBold),small=face(11);
            // The room of five digits, so that the rosettes of every card stand in the same columns.
            const int wide=qMax(QFontMetrics(big).horizontalAdvance(value),qMax(QFontMetrics(face(24,QFont::DemiBold)).horizontalAdvance("88.88"),QFontMetrics(small).horizontalAdvance(under)));
            painter->setFont(big);painter->setPen(merit);painter->drawText(QRect(right-wide,card.top()+7,wide,30),Qt::AlignRight|Qt::AlignVCenter,value);
            painter->setFont(small);painter->setPen(D::color(D::TextMuted));painter->drawText(QRect(right-wide,card.top()+37,wide,16),Qt::AlignRight|Qt::AlignVCenter,under);
            right-=wide+18;
        }
        // The rosettes of its ticket, as in the tickets table and the explorer (Alex, 20 Dec 2026): one place per colour.
        if(!message.cardRosettes.isEmpty()&&right-4*GapRosetteSlot>card.left()+300){
            right-=4*GapRosetteSlot;paintGapRosetteCounts(painter,right,middle,QSize(19,22),message.cardRosettes,face(12));right-=14;}
        // The name, then its key in small, as the leaderboard writes it.
        const int left=card.left()+72,width=qMax(40,right-left);
        const auto who=SocialDisplayName(message.authorId,message.author);const int cut=who.lastIndexOf(QString::fromUtf8(" \u00b7 "));
        const QString key=cut>0?who.mid(cut+3):QString{};
        painter->setFont(face(15,QFont::DemiBold));painter->setPen(D::color(D::Text));
        const auto name=painter->fontMetrics().elidedText(cut>0?who.left(cut):who,Qt::ElideRight,width);const int used=painter->fontMetrics().horizontalAdvance(name)+9;
        painter->drawText(QRect(left,card.top()+9,width,21),Qt::AlignLeft|Qt::AlignVCenter,name);
        if(!key.isEmpty()&&width-used>40){painter->setFont(face(11));painter->setPen(D::color(D::TextFaint));
            painter->drawText(QRect(left+used,card.top()+11,width-used,19),Qt::AlignLeft|Qt::AlignVCenter,painter->fontMetrics().elidedText(key,Qt::ElideRight,width-used));}
        // Under it, the fact in its colour, then the block and the time.
        const int line=card.top()+34;int at=left;
        QFont title=face(10,QFont::Bold);title.setLetterSpacing(QFont::AbsoluteSpacing,.5);painter->setFont(title);
        {
         QString words=message.cardTitle.toUpper().trimmed();
         if(record)switch(message.recordWindow){
             case social::Window::Day:words="DAILY RECORD";break;
             case social::Window::Week:words="WEEKLY RECORD";break;
             default:words="ALL-TIME RECORD";break;
         }
         const auto shown=painter->fontMetrics().elidedText(words,Qt::ElideRight,qMax(20,width-14));const int pill=painter->fontMetrics().horizontalAdvance(shown)+14;
         painter->setPen(Qt::NoPen);painter->setBrush(tint(edge,38));painter->drawRoundedRect(QRectF(at,line,pill,18),9,9);
         painter->setPen(edge);painter->drawText(QRect(at,line,pill,18),Qt::AlignCenter,shown);at+=pill+9;}
        const auto stamp=social::cardTimeLabel(message,social::timelineStamp(message.time,now,zone));
        const QString rest=message.cardHeight>=0&&!stamp.contains("block ")?QString::fromUtf8("block %1 \u00b7 ").arg(message.cardHeight)+stamp:stamp;
        // The merit a record beat stands beside the word record, never beside the gap (Alex, 20 Dec 2026).
        painter->setFont(face(12));
        if(record&&message.cardBeaten>=0){const QString beat="beat "+hundredths(message.cardBeaten);const int wide=painter->fontMetrics().horizontalAdvance(beat);
            if(right-at>wide){painter->setPen(D::color(D::TextSoft));painter->drawText(QRect(at,line,wide,18),Qt::AlignLeft|Qt::AlignVCenter,beat);at+=wide+14;}}
        painter->setPen(D::color(D::TextMuted));
        if(right-at>30)painter->drawText(QRect(at,line,right-at,18),Qt::AlignLeft|Qt::AlignVCenter,painter->fontMetrics().elidedText(rest,Qt::ElideRight,right-at));
    }
    // The card of a link under its message: the site, the title, two lines of description and a small picture, all
    // of them sent by the message's author. Nothing is asked of the site here.
    QRect previewRect(const QStyleOptionViewItem& option,const QModelIndex& index)const{
        namespace M=SocialMessageMetrics;const auto message=row(index);const auto f=frame(message,option.rect.width());if(!f.preview)return {};
        return {option.rect.left()+M::TextLeft,option.rect.top()+f.preview,qMin(bodyWidth(option.rect.width()),int(M::PreviewWide)),M::PreviewHigh};}
    // The picture of a card: a small JPEG as a sender's Horizon makes them (160 x 90 at most; twice that is let in),
    // read once and kept no larger than it is drawn. Anything else is not read at all: a picture written to weigh
    // on the reader's memory or time shows nothing, and that too is remembered, so it is looked at once.
    QPixmap picture(const social::LinkPreview& told)const{
        if(told.jpeg.isEmpty())return {};
        if(const auto* known=pictures_.object(told.id))return *known;
        QPixmap out;{QBuffer buffer;buffer.setData(told.jpeg);buffer.open(QIODevice::ReadOnly);QImageReader reader(&buffer,"jpeg");const QSize size=reader.size();
            if(told.jpeg.size()<=social::preview::MaxJpeg&&size.isValid()&&size.width()>=16&&size.height()>=16&&size.width()<=320&&size.height()<=180){const QImage image=reader.read();
                if(!image.isNull())out=QPixmap::fromImage(image.width()>208||image.height()>136?image.scaled(208,136,Qt::KeepAspectRatio,Qt::SmoothTransformation):image);}}
        pictures_.insert(told.id,new QPixmap(out),1+out.width()*out.height()*4/1024);return out;}
    // Words on two lines at most, the second one cut with an ellipsis.
    static void twoLines(QPainter& painter,const QRect& area,const QString& text,const QFont& font){
        painter.setFont(font);const QFontMetrics metrics(font);const int high=area.height()/2;
        QTextLayout lines(text,font);lines.beginLayout();
        auto first=lines.createLine();if(!first.isValid()){lines.endLayout();return;}
        first.setLineWidth(area.width());auto second=lines.createLine();if(second.isValid())second.setLineWidth(area.width());
        const QString top=text.mid(first.textStart(),first.textLength()).trimmed(),rest=second.isValid()?text.mid(second.textStart()):QString{};
        lines.endLayout();
        painter.drawText(QRect(area.left(),area.top(),area.width(),high),Qt::AlignLeft|Qt::AlignVCenter,top);
        if(!rest.isEmpty())painter.drawText(QRect(area.left(),area.top()+high,area.width(),high),Qt::AlignLeft|Qt::AlignVCenter,metrics.elidedText(rest,Qt::ElideRight,area.width()));}
    // The reactions under a message: one rounded cell per emoji, its picture and how many members chose it. One whose
    // emoji this Horizon cannot draw is left out.
    static bool reactionKnown(const QString& emoji){const auto spans=SocialEmojiSpans(emoji);return spans.size()==1&&spans[0].start==0&&spans[0].length==emoji.size();}
    static QVector<social::Reaction> reactionsShown(const social::TimelineRow& row){QVector<social::Reaction> out;for(const auto& r:row.reactions)if(reactionKnown(r.id))out.append(r);return out;}
    QVector<QRect> chips(const QVector<social::Reaction>& shown,int width)const{   // from the left of the text, top of the first line
        namespace M=SocialMessageMetrics;const QFontMetrics digits(face(12,QFont::DemiBold));QVector<QRect> out;int x=0,y=0;const int room=bodyWidth(width);
        for(const auto& r:shown){const int w=8+M::ChipEmoji+5+digits.horizontalAdvance(r.count.value_or("1"))+9;if(x>0&&x+w>room){x=0;y+=M::ChipHigh+M::ChipGap;}out.append({x,y,w,M::ChipHigh});x+=w+M::ChipGap;}
        return out;}
    QRect reactionRect(const QStyleOptionViewItem& option,const QModelIndex& index,const QString& emoji)const{
        const auto message=row(index);const auto f=frame(message,option.rect.width());if(!f.reactions)return {};
        const auto shown=reactionsShown(message);const auto cells=chips(shown,option.rect.width());
        for(int n=0;n<shown.size();++n)if(shown[n].id==emoji)return cells[n].translated(option.rect.left()+SocialMessageMetrics::TextLeft,option.rect.top()+f.reactions);
        return {};}
    // The cell of a reaction while it changes.
    void paintMoved(QPainter* painter,const QRect& cell,const social::Reaction& r,const ReactionMove& move,bool on)const{
        namespace D=SocialDark;namespace M=SocialMessageMetrics;using motion::between;const QString count=r.count.value_or("1");
        painter->save();if(move.fresh&&!move.pressed)painter->setOpacity(motion::part(movedMs_,0,300));
        const double mine=r.selected==move.wasMine?double(r.selected):r.selected?motion::part(movedMs_,160,310):1-motion::part(movedMs_,0,150);
        painter->setPen(QPen(between(D::color(on?D::BorderStrong:D::Border),D::color(D::AccentDim),mine),1));
        painter->setBrush(between(D::color(on?D::Raised:D::Surface),D::color(D::AccentDeep),mine));painter->drawRoundedRect(QRectF(cell).adjusted(.5,.5,-.5,-.5),8,8);
        const QRect picture(cell.left()+8,cell.top()+(M::ChipHigh-M::ChipEmoji)/2,M::ChipEmoji+2,M::ChipEmoji);
        {const double size=move.pressed?pressedSize(movedMs_,move.fresh):1;const QPointF centre=QRectF(picture).center();
         painter->save();painter->setRenderHint(QPainter::SmoothPixmapTransform);painter->translate(centre);painter->scale(size,size);painter->translate(-centre);
         SocialEmojiDrawLine(*painter,picture,r.id,M::ChipEmoji);painter->restore();
         if(mine>0||move.fresh){painter->save();painter->setRenderHint(QPainter::Antialiasing);painter->setClipRect(cell,Qt::IntersectClip);const auto light=D::color(D::Accent);
             motion::drawGlow(*painter,centre,24,light,.5*motion::bump(movedMs_,120,620));material::gleam(*painter,QRectF(cell).adjusted(.5,.5,-.5,-.5),8,light,motion::part(movedMs_,220,660),.35);painter->restore();}}
        painter->setFont(face(12,QFont::DemiBold));painter->setPen(between(D::color(D::TextSoft),D::color(D::Text),mine));
        const double turn=move.fresh?1:move.pressed?motion::part(movedMs_,200,500):motion::part(movedMs_,0,300);
        const QRectF room(cell.left()+8+M::ChipEmoji+5,cell.top(),painter->fontMetrics().horizontalAdvance(count),cell.height());
        if(turn>=1)painter->drawText(QRectF(room.topLeft(),QSizeF(cell.width()-8-M::ChipEmoji-5-4,cell.height())),Qt::AlignLeft|Qt::AlignVCenter,count);
        else motion::rollText(*painter,room,move.before,count,turn,painter->pen().color());
        painter->restore();}
    // The reaction under a point of the row: its emoji, and through `tip` who chose it.
    QString reactionAt(const QStyleOptionViewItem& option,const QModelIndex& index,const QPoint& point,QString* tip=nullptr)const{
        const auto message=row(index);if(message.kind!=social::TimelineRow::Kind::Message||message.reactions.isEmpty())return {};
        const auto f=frame(message,option.rect.width());if(!f.reactions)return {};
        const auto shown=reactionsShown(message);const auto cells=chips(shown,option.rect.width());const QPoint local=point-QPoint(option.rect.left()+SocialMessageMetrics::TextLeft,option.rect.top()+f.reactions);
        for(int n=0;n<shown.size();++n)if(cells[n].contains(local)){if(tip)*tip=shown[n].label;return shown[n].id;}
        return {};}
    // The actions offered on the message under the pointer, at its top right as in Discord: react to it, answer it,
    // correct it when it is one's own, and the rest of what its menu holds.
    enum Tool{NoTool,ToolReply,ToolEdit,ToolMore,ToolReact};
    static constexpr int ToolSide=28,ToolHigh=24;
    void setPointer(QPoint point){pointer_=point;}
    void setCanEdit(bool can){canEdit_=can;}
    void setCanReact(bool can){canReact_=can;}
    bool canReact()const{return canReact_;}
    bool canEdit()const{return canEdit_;}
    QVector<Tool> tools(const social::TimelineRow& message)const{
        if(message.kind!=social::TimelineRow::Kind::Message||message.delivery!=social::Delivery::Published||message.editing>0||message.id.startsWith("pending:"))return {};
        QVector<Tool> out;if(canReact_)out<<ToolReact;out<<ToolReply;if(message.own&&canEdit_)out<<ToolEdit;out<<ToolMore;return out;}
    static const char* toolName(Tool tool){return tool==ToolReact?"Add reaction":tool==ToolReply?"Reply":tool==ToolEdit?"Edit":tool==ToolMore?"More":"";}
    QRect toolsRect(const QStyleOptionViewItem& option,const QModelIndex& index)const{
        const auto message=row(index);const int count=tools(message).size();if(!count)return {};
        const auto f=frame(message,option.rect.width());const auto& r=option.rect;const int top=r.top()+f.head+(message.groupStart?SocialMessageMetrics::GroupTop-4:0)+1;
        return {r.right()-SocialMessageMetrics::Right-count*ToolSide-4,top,count*ToolSide+4,qMin(ToolHigh,r.bottom()-top)};}
    QRect toolRect(const QRect& strip,int n)const{return {strip.left()+2+n*ToolSide,strip.top()+1,ToolSide,strip.height()-2};}
    Tool toolAt(const QStyleOptionViewItem& option,const QModelIndex& index,const QPoint& point)const{
        const QRect strip=toolsRect(option,index);if(!strip.contains(point))return NoTool;
        const auto offered=tools(row(index));for(int n=0;n<offered.size();++n)if(toolRect(strip,n).contains(point))return offered[n];
        return NoTool;}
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
        const auto now=QDateTime::currentDateTime();const QTimeZone zone(QTimeZone::systemTimeZone());
        painter->save();painter->setRenderHint(QPainter::Antialiasing);
        painter->fillRect(r,D::color(D::Base));
        if(message.kind==social::TimelineRow::Kind::Card){
            if(message.dayStart){
                painter->setFont(face(11,QFont::DemiBold));
                const auto title=social::timelineDayLabel(message.time.toTimeZone(zone).date(),now.date());
                const int label=painter->fontMetrics().horizontalAdvance(title)+24,center=r.center().x(),y=r.top()+f.day+M::DayBand/2;
                painter->setPen(QPen(D::color(D::Border),1));painter->drawLine(r.left()+16,y,center-label/2-6,y);painter->drawLine(center+label/2+6,y,r.right()-16,y);
                painter->setPen(D::color(D::TextMuted));painter->drawText(QRect(center-label/2,y-10,label,20),Qt::AlignCenter,title);
            }
            paintCard(painter,cardRect(option,index),message,hover,now,zone);painter->restore();return;
        }
        const QRect content(r.left(),r.top()+f.head+(message.groupStart?M::GroupTop-4:0),r.width(),r.bottom()-(r.top()+f.head)-(message.groupStart?M::GroupTop-4:0)+1);
        if(message.mentionsMe){painter->fillRect(content,D::color(D::MentionFill));painter->fillRect(QRect(content.left(),content.top(),2,content.height()),D::color(D::MentionEdge));}
        // A message reached from a search result glows for a moment, then reads like the others (Discord's jump).
        else if(index.data(JumpedRole).toBool()){painter->fillRect(content,D::color(D::Accent,qRound(26*glow_)));painter->fillRect(QRect(content.left(),content.top(),2,content.height()),D::color(D::Accent,qRound(255*glow_)));}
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
                    painter->drawText(area,Qt::AlignLeft|Qt::AlignVCenter,message.replyExcerpt.isEmpty()?QString("Original message not loaded"):message.replyExcerpt);
                }else{
                    painter->setFont(face(12,QFont::DemiBold));painter->setPen(D::color(D::TextSoft));
                    const QRect avatar(area.left(),area.top()+2,16,16);
                    SocialDrawFaceOrInitials(*painter,avatar,message.replyAuthorId,message.replyAuthor);
                    const auto textArea=area.adjusted(22,0,0,0);
                    const auto who=painter->fontMetrics().elidedText(message.replyAuthor,Qt::ElideRight,textArea.width()/3);const int used=painter->fontMetrics().horizontalAdvance(who)+8;
                    painter->drawText(textArea,Qt::AlignLeft|Qt::AlignVCenter,who);
                    painter->setFont(face(12));painter->setPen(D::color(D::TextMuted));
                    SocialEmojiDrawLine(*painter,textArea.adjusted(used,0,0,0),message.replyExcerpt,M::EmojiExcerpt);   // the emoji of the excerpt as pictures too
                }
            }
            const QRect avatar(r.left()+M::AvatarLeft,top,M::Avatar,M::Avatar);
            painter->setOpacity(waiting?.6:1);
            if(!SocialDrawFace(painter,avatar,message.authorId)){   // their profile picture, or the coloured initials
            painter->setPen(Qt::NoPen);painter->setBrush(SocialAvatarColor(message.authorId));painter->drawEllipse(avatar);
            painter->setFont(face(13,QFont::DemiBold));painter->setPen(D::color(D::Text));painter->drawText(avatar,Qt::AlignCenter,SocialAvatarInitials(message.authorId,author));}
            painter->setOpacity(1);
            painter->setFont(face(15,QFont::DemiBold));
            if(!probed_&&parent()){probed_=true;parent()->setProperty("pgn_actual_author_font",SocialActualFont(painter->font()));
                parent()->setProperty("pgn_actual_body_font",SocialActualFont(face(M::BodyPixels)));}
            painter->setPen(D::roleColor(message.nameColor,message.own?D::Accent:D::Text));   // a role's colour, as in the members column
            const auto name=painter->fontMetrics().elidedText(author,Qt::ElideRight,qMax(80,r.width()-M::TextLeft-220));
            const QRect nameRect(r.left()+M::TextLeft,top-2,painter->fontMetrics().horizontalAdvance(name)+2,M::NameLine);
            painter->drawText(nameRect,Qt::AlignLeft|Qt::AlignVCenter,name);
            QString stamp=social::timelineStamp(message.time,now,zone);
            if(message.pinned)stamp+=QString::fromUtf8(" · pinned");
            if(message.edited)stamp+=QString::fromUtf8(" · edited");
            if(message.delivery==social::Delivery::Sending)stamp=message.deliveryNote.isEmpty()?QString::fromUtf8("sending…"):QString::fromUtf8("sending… your node is busy");
            else if(message.delivery==social::Delivery::Failed)stamp="not sent";
            painter->setFont(face(11));painter->setPen(D::color(message.delivery==social::Delivery::Failed?D::Danger:D::TextFaint));
            painter->drawText(QRect(nameRect.right()+8,top-1,220,M::NameLine),Qt::AlignLeft|Qt::AlignVCenter,stamp);
        }else if(hover||waiting){
            painter->setFont(face(10));painter->setPen(D::color(message.delivery==social::Delivery::Failed?D::Danger:D::TextFaint));
            painter->drawText(QRect(r.left(),r.top()+f.body+1,M::TextLeft-8,18),Qt::AlignRight|Qt::AlignVCenter,
                              message.delivery==social::Delivery::Sending?QString::fromUtf8("…"):message.delivery==social::Delivery::Failed?QString("!"):social::timelineClock(message.time,zone));
        }
        if(message.editing<=0){   // while its author corrects it, the field lies where the text was
        painter->save();painter->translate(r.left()+M::TextLeft,r.top()+f.body);painter->setOpacity(waiting?.55:1);
        QAbstractTextDocumentLayout::PaintContext context;context.palette.setColor(QPalette::Text,D::color(D::TextSoft));
        context.clip=QRectF(0,0,bodyWidth(r.width()),layout(message,r.width()).height);
        layout(message,r.width()).body->documentLayout()->draw(painter,context);painter->restore();}
        if(message.delivery==social::Delivery::Failed){
            painter->setFont(face(12));painter->setPen(D::color(D::Danger));
            painter->drawText(QRect(r.left()+M::TextLeft,r.top()+f.note,bodyWidth(r.width()),M::NoteLine),Qt::AlignLeft|Qt::AlignVCenter,
                              painter->fontMetrics().elidedText(message.deliveryNote.isEmpty()?QString("Not sent. Press Enter in the message box to try again."):message.deliveryNote,Qt::ElideRight,bodyWidth(r.width())));
        }
        if(f.preview){const QRect card=previewRect(option,index);const auto& told=message.preview;const bool on=card.contains(pointer_);
            painter->setPen(QPen(D::color(on?D::BorderStrong:D::Border),1));painter->setBrush(D::color(D::Surface));painter->drawRoundedRect(QRectF(card).adjusted(.5,.5,-.5,-.5),6,6);
            painter->setPen(Qt::NoPen);painter->setBrush(D::color(D::AccentDim));painter->drawRoundedRect(QRectF(card.left()+1,card.top()+1,3,card.height()-2),1.5,1.5);
            int right=card.right()-10;
            if(const QPixmap image=picture(told);!image.isNull()){const QRect box(card.right()-9-M::PreviewPicture,card.top()+8,M::PreviewPicture,M::PreviewHigh-16);
                const QSize size=image.size().scaled(box.size(),Qt::KeepAspectRatio);const QRect at(box.right()-size.width()+1,box.center().y()-size.height()/2,size.width(),size.height());
                QPainterPath round;round.addRoundedRect(QRectF(at),4,4);painter->save();painter->setClipPath(round);painter->setRenderHint(QPainter::SmoothPixmapTransform);painter->drawPixmap(at,image);painter->restore();right=at.left()-10;}
            const int left=card.left()+14,wide=qMax(40,right-left);int line=card.top()+8;
            painter->setFont(face(11));painter->setPen(D::color(D::TextMuted));painter->drawText(QRect(left,line,wide,14),Qt::AlignLeft|Qt::AlignVCenter,QFontMetrics(face(11)).elidedText(social::preview::shownSite(told),Qt::ElideRight,wide));line+=16;
            painter->setFont(face(14,QFont::DemiBold));painter->setPen(D::color(D::AccentDim));painter->drawText(QRect(left,line,wide,18),Qt::AlignLeft|Qt::AlignVCenter,QFontMetrics(face(14,QFont::DemiBold)).elidedText(told.title,Qt::ElideRight,wide));line+=20;
            if(!told.description.isEmpty()){painter->setPen(D::color(D::TextSoft));twoLines(*painter,QRect(left,line,wide,32),told.description,face(12));}
            painter->setBrush(Qt::NoBrush);}
        if(f.reactions){const auto shown=reactionsShown(message);const auto cells=chips(shown,r.width());
            for(int n=0;n<shown.size();++n){const QRect cell=cells[n].translated(r.left()+M::TextLeft,r.top()+f.reactions);const bool mine=shown[n].selected,on=cell.contains(pointer_);
                if(const auto* move=moveOf(message.id,shown[n].id)){paintMoved(painter,cell,shown[n],*move,on);continue;}
                painter->setPen(QPen(D::color(mine?D::AccentDim:on?D::BorderStrong:D::Border),1));painter->setBrush(D::color(mine?D::AccentDeep:on?D::Raised:D::Surface));painter->drawRoundedRect(QRectF(cell).adjusted(.5,.5,-.5,-.5),8,8);
                SocialEmojiDrawLine(*painter,QRect(cell.left()+8,cell.top()+(M::ChipHigh-M::ChipEmoji)/2,M::ChipEmoji+2,M::ChipEmoji),shown[n].id,M::ChipEmoji);
                painter->setFont(face(12,QFont::DemiBold));painter->setPen(D::color(mine?D::Text:D::TextSoft));
                painter->drawText(QRect(cell.left()+8+M::ChipEmoji+5,cell.top(),cell.width()-8-M::ChipEmoji-5-4,cell.height()),Qt::AlignLeft|Qt::AlignVCenter,shown[n].count.value_or("1"));}
            painter->setBrush(Qt::NoBrush);}
        // Under the pointer: what can be done with this message, one click away.
        if(hover){const auto offered=tools(message);if(!offered.isEmpty()){
            const QRect strip=toolsRect(option,index);
            painter->setPen(QPen(D::color(D::BorderStrong),1));painter->setBrush(D::color(D::Surface));painter->drawRoundedRect(QRectF(strip).adjusted(.5,.5,-.5,-.5),6,6);
            for(int n=0;n<offered.size();++n){const QRect cell=toolRect(strip,n);const bool on=cell.contains(pointer_);
                if(on){painter->setPen(Qt::NoPen);painter->setBrush(D::color(D::Selected));painter->drawRoundedRect(QRectF(cell).adjusted(1,1,-1,-1),4,4);}
                const int side=qMin(16,cell.height()-4);
                SocialIcon(offered[n]==ToolReact?SocialGlyph::React:offered[n]==ToolReply?SocialGlyph::Reply:offered[n]==ToolEdit?SocialGlyph::Pencil:SocialGlyph::More,D::color(on?D::Text:D::TextMuted))
                    .paint(painter,QRect(cell.center().x()-side/2,cell.center().y()-side/2,side,side));}}}
        painter->restore();
    }
};
}
