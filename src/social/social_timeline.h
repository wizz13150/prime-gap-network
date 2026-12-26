#pragma once
#include "social/social_data.h"
#include <QHash>
#include <QRegularExpression>
#include <QTimeZone>
#include <algorithm>
namespace pgn::social {
// What the conversation shows, row by row, derived from what is known. The
// view never edits rows: it rebuilds this list (cheap, a few hundred plain
// structs) and applies the difference to the widget (timelinePatch).
enum class Delivery { Published, Sending, Failed };
// A message the user just sent, shown before the node has it (step "send at once").
struct PendingMessage {
    QString requestId,channel,bbcode;QDateTime createdUtc;
    Delivery delivery{Delivery::Sending};QString note;QStringList parents;
    QString publishedId;   // set once the node accepted it; the row stays until the node shows it
    int seenReads{};       // reads since then: a row the node never shows is dropped, not kept forever
};
// A fact read from the chain and drawn locally as a card; never a network message.
struct ChainCard {
    enum class Kind { Gold, MeritRecord, NewMiner };
    Kind kind{Kind::Gold};QString id,title,text,minerId,minerName;QDateTime time;
    QDateTime observedUtc; // place undated cards in the conversation without dating the activity
    qint64 lastActivityHeight{-1};
    qint64 merit{-1},beaten{-1};  // hundredths, as the leaderboard; -1 when unknown
    qint64 gap{-1};               // length of the gap; -1 when unknown
    QList<int> rosettes;          // Gold, Silver, Bronze, Rust of the ticket; empty when unknown
    QString owner{};              // the script the block paid, when read from the chain
};
struct TimelineRow {
    enum class Kind { Message, Card };
    Kind kind{Kind::Message};
    QString id,authorId,author,body;QDateTime time;
    bool bbcode{true},pinned{},own{},edited{};
    QString nameColor;                   // the author's role colour; empty without one
    QString person;                      // who the author is, whichever of their computers wrote: their name, picture and colour
    bool mine{};                         // written by the reader, here or on another of their computers
    bool groupStart{true},dayStart{},firstNew{},mentionsMe{};
    Delivery delivery{Delivery::Published};QString deliveryNote;
    QString replyTo,replyAuthor,replyPerson,replyExcerpt;bool replyMissing{};
    LinkPreview preview;                 // the card under the message for a link it holds; no link, no card
    QVector<Reaction> reactions;         // under the message: each emoji, how many members chose it, whether the reader did
    quint64 reacted()const{quint64 h=0;for(const auto& r:reactions)h=h*131+qHash(r.id)+qHash(r.count.value_or(QString{}))*7+quint64(r.selected)*3+qHash(r.label)*11;return h*59;}
    ChainCard::Kind cardKind{ChainCard::Kind::Gold};QString cardTitle,cardTimeFallback;
    qint64 cardMerit{-1},cardBeaten{-1},cardHeight{-1},cardGap{-1};QList<int> cardRosettes;
    int editing{};                       // its author is correcting it in place: the height kept for the field, the text left undrawn
    // Everything a row displays. Two rows with one stamp paint the same pixels.
    quint64 stamp()const{
        return qHash(id)^(qHash(author)*3)^(qHash(body)*5)^(quint64(time.toMSecsSinceEpoch())*7)^(qHash(nameColor)*43)^(quint64(edited)*47)^(qHash(person)*71)^(quint64(mine)*73)
            ^(quint64(groupStart)|quint64(dayStart)<<1|quint64(firstNew)<<2|quint64(mentionsMe)<<3|quint64(pinned)<<4|quint64(own)<<5
              |quint64(replyMissing)<<6|quint64(static_cast<int>(delivery))<<8|quint64(static_cast<int>(kind))<<12|quint64(static_cast<int>(cardKind))<<14)
            ^(qHash(deliveryNote)*11)^(qHash(replyTo+replyAuthor+replyPerson+replyExcerpt)*13)^(qHash(cardTitle)*17)^(qHash(cardTimeFallback)*19)
            ^(quint64(editing)*53)^(quint64(cardMerit+1)*23)^(quint64(cardBeaten+1)*29)^(quint64(cardHeight+1)*31)^(quint64(cardGap+1)*41)^(quint64(qHashRange(cardRosettes.begin(),cardRosettes.end(),size_t(37)))<<1)^reacted()^(qHash(preview.id+preview.url+preview.title+preview.description+preview.site)*61)^(quint64(qHash(preview.jpeg))*67);
    }
};
struct TimelineInput {
    QVector<Entry> entries;              // published messages, oldest first
    QVector<PendingMessage> pending;     // this channel only
    QVector<ChainCard> cards;
    QString self;                        // the reader's own author id
    QHash<QString,QString> persons;      // a code to the one that stands for its person, when they have several
    QStringList selfNames;               // names a mention of the reader may use
    QString firstNewId;                  // first message that arrived while reading history
    QTimeZone zone{QTimeZone::systemTimeZone()};  // Qt 6.4 (Ubuntu 24.04) has no QTimeZone::LocalTime
};
constexpr int TimelineGroupSeconds=300;       // silence that ends a group
constexpr int TimelineGroupSpanSeconds=600;   // a long monologue shows its author and time again
// Pending rows still worth showing. One leaves when the node shows its
// message: by the id the node returned, or, after an answer that never came,
// as the reader's own message with the same words sent around the same time.
inline QVector<PendingMessage> unsettled(const QVector<PendingMessage>& pending,const QVector<Entry>& entries,const QString& self,const QString& channel){
    QSet<QString> ids,taken;for(const auto& e:entries)ids.insert(e.id);
    QVector<PendingMessage> out;
    for(const auto& p:pending){
        if(p.channel!=channel){out.append(p);continue;} // these entries say nothing about another channel
        if(!p.publishedId.isEmpty()){
            if(ids.contains(p.publishedId)||p.seenReads>=2)continue;
            out.append(p);continue;
        }
        bool shown=false;
        for(const auto& e:entries)
            if(e.authorId==self&&e.body==p.bbcode&&!taken.contains(e.id)&&e.createdUtc>=p.createdUtc.addSecs(-120)){taken.insert(e.id);shown=true;break;}
        if(!shown)out.append(p);
    }
    return out;
}
inline QString timelineDayLabel(const QDate& day,const QDate& today){
    if(day==today)return "Today";
    if(day==today.addDays(-1))return "Yesterday";
    return day.toString(day.year()==today.year()?"d MMMM":"d MMMM yyyy");
}
inline QString timelineClock(const QDateTime& time,const QTimeZone& zone){return time.toTimeZone(zone).toString("HH:mm");}
// "Today at 14:02", "Yesterday at 09:15", "7 December 2025 at 18:40".
inline QString timelineStamp(const QDateTime& time,const QDateTime& now,const QTimeZone& zone){
    const auto local=time.toTimeZone(zone);
    return timelineDayLabel(local.date(),now.toTimeZone(zone).date())+" at "+local.toString("HH:mm");
}
inline QString cardTimeLabel(const TimelineRow& row,const QString& stamp){
    if(row.cardKind!=ChainCard::Kind::NewMiner)return stamp;
    if(!row.cardTimeFallback.isEmpty())return row.cardTimeFallback;
    return "Last activity · "+stamp;
}
// A message as one short line of plain words, for the line above a reply.
inline QString timelineExcerpt(const QString& body,int limit=90){
    static const QRegularExpression tag(R"(\[/?(b|i|u|s|quote|code|url)(=[^\]]*)?\])",QRegularExpression::CaseInsensitiveOption);
    auto text=QString(body).remove(tag).simplified();
    if(text.size()<=limit)return text;
    int keep=limit-1;if(keep>0&&text.at(keep-1).isHighSurrogate())--keep;   // never half of a character written on two
    return text.left(keep)+QChar(0x2026);
}
// "@Name" written as a word of its own, for any of the reader's names.
inline bool timelineMentions(const QString& body,const QStringList& names){
    for(const auto& name:names){
        if(name.trimmed().size()<2)continue;
        const QRegularExpression mention("(?<![\\w@/])@"+QRegularExpression::escape(name.trimmed())+"(?!\\w)",
            QRegularExpression::CaseInsensitiveOption|QRegularExpression::UseUnicodePropertiesOption);
        if(mention.match(body).hasMatch())return true;
    }
    return false;
}
inline QVector<TimelineRow> timeline(const TimelineInput& in){
    QHash<QString,const Entry*> known;known.reserve(in.entries.size());for(const auto& e:in.entries)known.insert(e.id,&e);
    const auto person=[&](const QString& code){return in.persons.value(code,code);};
    const auto me=person(in.self);
    // The line above a reply: who is answered and the first words, or the plain fact that the original is not loaded.
    const auto answer=[&](TimelineRow& row,const QStringList& parents){
        if(parents.isEmpty())return;
        row.replyTo=parents.first();const auto* original=known.value(row.replyTo,nullptr);
        if(!original){row.replyMissing=true;return;}
        row.replyAuthor=original->author.isEmpty()?"Miner "+original->authorId.left(6):original->author;
        row.replyPerson=person(original->authorId);row.replyExcerpt=timelineExcerpt(original->body);
        if(!row.mine&&!me.isEmpty()&&row.replyPerson==me)row.mentionsMe=true;
    };
    QVector<TimelineRow> rows;rows.reserve(in.entries.size()+in.pending.size()+in.cards.size());
    for(const auto& e:in.entries){
        TimelineRow row;row.id=e.id;row.authorId=e.authorId;row.person=person(e.authorId);row.mine=!me.isEmpty()&&row.person==me;row.author=e.author;row.body=e.body;row.time=e.createdUtc;
        row.bbcode=e.bbcode;row.pinned=e.pinned;row.own=!in.self.isEmpty()&&e.authorId==in.self;row.nameColor=e.nameColor;row.edited=e.edited;if(e.reactions)row.reactions=*e.reactions;if(e.preview)row.preview=*e.preview;
        answer(row,e.parents);if(!row.mine&&timelineMentions(e.body,in.selfNames))row.mentionsMe=true;rows.append(row);
    }
    for(const auto& card:in.cards){
        TimelineRow row;row.kind=TimelineRow::Kind::Card;row.id=card.id;row.authorId=card.minerId;row.author=card.minerName;row.person=person(card.owner.isEmpty()?card.minerId:card.owner);
        row.body=card.text;row.cardTitle=card.title;row.cardKind=card.kind;row.time=card.time;row.bbcode=false;
        row.cardMerit=card.merit;row.cardBeaten=card.beaten;row.cardHeight=card.lastActivityHeight;row.cardRosettes=card.rosettes;row.cardGap=card.gap;
        if(card.kind==ChainCard::Kind::NewMiner&&!card.time.isValid()){
            row.time=card.observedUtc;
            row.cardTimeFallback=card.lastActivityHeight>=0
                ?QString("Last activity · block %1").arg(card.lastActivityHeight):QString("Time unavailable");
        }
        rows.append(row);
    }
    std::stable_sort(rows.begin(),rows.end(),[](const TimelineRow& a,const TimelineRow& b){return a.time==b.time?a.id<b.id:a.time<b.time;});
    // Messages still on their way always close the conversation, in send order.
    auto waiting=in.pending;
    std::stable_sort(waiting.begin(),waiting.end(),[](const PendingMessage& a,const PendingMessage& b){return a.createdUtc<b.createdUtc;});
    for(const auto& p:waiting){
        TimelineRow row;row.id="pending:"+p.requestId;row.authorId=in.self;row.person=me;row.author=in.selfNames.value(0);row.body=p.bbcode;row.time=p.createdUtc;
        row.own=row.mine=true;row.delivery=p.delivery;row.deliveryNote=p.note;answer(row,p.parents);rows.append(row);
    }
    const TimelineRow* previous=nullptr;QDateTime opened;
    for(auto& row:rows){
        const auto day=row.time.toTimeZone(in.zone).date();
        row.dayStart=!previous||previous->time.toTimeZone(in.zone).date()!=day;
        row.firstNew=!in.firstNewId.isEmpty()&&row.id==in.firstNewId;
        row.groupStart=row.kind==TimelineRow::Kind::Card||!previous||previous->kind==TimelineRow::Kind::Card||row.dayStart||row.firstNew
            ||row.pinned||row.edited||!row.replyTo.isEmpty()||previous->person!=row.person||previous->time.secsTo(row.time)>TimelineGroupSeconds
            ||previous->time.secsTo(row.time)<0||opened.secsTo(row.time)>TimelineGroupSpanSeconds;
        if(row.groupStart)opened=row.time;
        previous=&row;
    }
    return rows;
}
// The smallest change that turns the widget's rows into the new ones.
struct TimelinePatch {
    bool rebuild{};          // order changed: start over
    QVector<int> remove;     // old indices, highest first
    QVector<int> insert;     // new indices, lowest first
    QVector<int> update;     // new indices already present whose pixels changed
    bool empty()const{return !rebuild&&remove.isEmpty()&&insert.isEmpty()&&update.isEmpty();}
};
struct TimelineKey { QString id;quint64 stamp{}; };
inline TimelinePatch timelinePatch(const QVector<TimelineKey>& old,const QVector<TimelineRow>& rows){
    TimelinePatch patch;
    QHash<QString,int> position;position.reserve(rows.size());
    for(int i=0;i<rows.size();++i)position.insert(rows[i].id,i);
    if(position.size()!=rows.size()){patch.rebuild=true;return patch;}
    int last=-1;QVector<bool> kept(rows.size(),false);
    for(int i=0;i<old.size();++i){
        const auto found=position.constFind(old[i].id);
        if(found==position.cend()){patch.remove.prepend(i);continue;}
        if(*found<=last){patch={};patch.rebuild=true;return patch;}
        last=*found;kept[*found]=true;
        if(old[i].stamp!=rows[*found].stamp())patch.update.append(*found);
    }
    for(int i=0;i<rows.size();++i)if(!kept[i])patch.insert.append(i);
    return patch;
}
}
