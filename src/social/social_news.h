#pragma once

#include <QDateTime>
#include <QAbstractListModel>
#include <QHash>
#include <QJsonObject>
#include <QMap>
#include <QSet>
#include <QStringList>
#include <QVector>
#include <algorithm>
#include <optional>

namespace pgn::social::news {

inline const QString channel = QStringLiteral("sys/news-1");
inline const QStringList pages{"Updates", "Mining", "Wallet", "Chat", "Leaderboard"};
inline constexpr qint64 day = 86400000;
inline constexpr int maxText = 240;

struct Link {
    QString kind, value;
    bool operator==(const Link&) const = default;
    bool valid() const {
        if (kind.isEmpty()) return value.isEmpty();
        if (kind == "page") return pages.contains(value);
        if (kind != "ticket" && kind != "block") return false;
        bool ok = false;
        const auto number = value.toULongLong(&ok);
        return ok && value == QString::number(number)
            && (kind == "block" ? number <= 2147483647 : number > 0 && number <= 999999999);
    }
    QString label() const {
        if (kind == "page") return value;
        if (kind == "ticket") return QStringLiteral("Ticket #") + value;
        if (kind == "block") return QStringLiteral("Block #") + value;
        return {};
    }
};

enum class Action { Publish, Edit, Extend, Remove };
struct Content {
    QString text;
    Link link;
    qint64 start{}, end{};
    bool operator==(const Content&) const = default;
    bool valid() const {
        const auto codepoints = text.toUcs4();
        if (text.trimmed().isEmpty() || codepoints.size() > maxText || text.count(u'\n') >= 3 || !link.valid()) return false;
        for (const auto code : codepoints) {
            const auto category = QChar::category(code);
            if (code != '\n' && (category == QChar::Other_Control || category == QChar::Other_Surrogate
                || category == QChar::Separator_Line || category == QChar::Separator_Paragraph
                || (code >= 0x202a && code <= 0x202e) || (code >= 0x2066 && code <= 0x2069))) return false;
        }
        return start > 0 && end > start && end < 253402300800000LL;
    }
};
struct Request { Action action{}; QString id, previous; Content content; };
struct Event {
    Action action{};
    QString id, previous, proof, actor;
    qint64 created{}, mandate{};
    int revision{};
    Content content;
    QString author;
    qint64 observed{};
};
struct Row {
    QString id, proof, author, name;
    Content content;
    qint64 published{}, mandate{}, modified{};
    int revision{}, rank{};
    bool removed{};
    int removalRank{};
    bool operator==(const Row&) const = default;
    bool open(qint64 at) const { return !removed && at < content.end; }
    bool active(qint64 at) const { return open(at) && content.start <= at; }
};
struct View {
    int rank{};
    bool writable{};
    QString reason;
    QVector<Row> rows;
};
struct Authority { int rank{}; qint64 since{}; };

inline bool idValid(const QString& id) {
    if (id.size() != 64) return false;
    for (const auto c : id) if (!(c >= u'0' && c <= u'9') && !(c >= u'a' && c <= u'f')) return false;
    return true;
}

inline QJsonObject encode(const Event& event) {
    return {{"v",1},{"action",int(event.action)},{"id",event.id},{"author",event.author},{"prev",event.previous},{"revision",event.revision},
            {"mandate",event.mandate},{"text",event.content.text},{"link",event.content.link.kind},
            {"target",event.content.link.value},{"start",event.content.start},{"end",event.content.end}};
}

inline std::optional<Event> decode(const QJsonObject& value, const QJsonObject& body) {
    Event event;
    const auto action = value.value("action").toInt(-1);
    if (action < int(Action::Publish) || action > int(Action::Remove)) return {};
    event.action = Action(action);
    event.id = value.value("id").toString();
    event.previous = value.value("prev").toString();
    event.proof = body.value("event_id").toString();
    event.actor = body.value("sender_script").toString();
    event.author = value.value("author").toString();
    event.created = body.value("created_ms").toInteger();
    event.mandate = value.value("mandate").toInteger(-1);
    event.revision = value.value("revision").toInt(-1);
    event.content = {value.value("text").toString(), {value.value("link").toString(),value.value("target").toString()},
                     value.value("start").toInteger(),value.value("end").toInteger()};
    if (encode(event) != value || !idValid(event.id) || !idValid(event.proof) || event.created <= 0
        || event.author.size()!=44 || !event.author.startsWith("0014") || event.mandate < 0 || event.mandate > event.created || !event.content.valid()) return {};
    if (event.action == Action::Publish) {
        if (event.revision != 1 || event.actor!=event.author || !event.previous.isEmpty() || event.content.start < event.created) return {};
    } else if (event.revision <= 1 || !idValid(event.previous)) return {};
    return event;
}

inline QString refusal(const Event& event, const Row* previous, int rank, int authorRank, bool sameMandate) {
    if (!rank) return QStringLiteral("Your role may no longer post news.");
    if (!event.content.valid()) return QStringLiteral("Check the announcement, link and dates.");
    if (event.action == Action::Publish)
        return !previous && event.content.start >= event.created ? QString{} : QStringLiteral("The start has already passed.");
    if (!previous || previous->author!=event.author || !previous->open(event.created) || !sameMandate || previous->proof != event.previous
        || event.revision != previous->revision + 1 || event.created <= previous->modified)
        return QStringLiteral("Announcement changed or ended. Review it again.");
    if (event.action == Action::Remove)
        return event.content == previous->content && (event.actor == previous->author || rank >= authorRank)
            ? QString{} : QStringLiteral("Your rank cannot remove this announcement.");
    if (event.actor != previous->author) return QStringLiteral("Only the author may change this announcement.");
    if (event.action == Action::Extend)
        return event.content.text == previous->content.text && event.content.link == previous->content.link
            && event.content.start == previous->content.start && event.content.end > previous->content.end
            ? QString{} : QStringLiteral("Pick a later end time.");
    const bool live = previous->content.start <= event.created;
    return (live ? event.content.start == previous->content.start : event.content.start >= event.created)
        && event.content.end > event.created ? QString{} : QStringLiteral("Check the announcement dates.");
}

class Book {
public:
    void add(const Event& event) { events_[event.author+event.id][event.revision].append(event); }

    template<class RankAt, class Lost>
    QVector<Row> resolve(RankAt rankAt, Lost lost, QSet<QString>* qualified=nullptr) const {
        QVector<Row> rows;
        rows.reserve(events_.size());
        for (const auto& versions : events_) {
            Row current;
            QHash<QString,Row> parents;
            int revision=1;
            for (auto batch=versions.cbegin();batch!=versions.cend()&&batch.key()==revision;++batch,++revision) {
                QHash<QString,Row> next;
                Row selected,tombstone;
                const auto earlier=[](const Row& a,const Row& b){
                    return !b.revision||a.modified<b.modified||(a.modified==b.modified&&a.proof<b.proof);
                };
                for (const auto& candidate : batch.value()) {
                    const auto authority = rankAt(candidate.actor, candidate.created);
                    if(!authority.rank||authority.since!=candidate.mandate)continue;
                    if(candidate.observed&&candidate.action!=Action::Publish){
                        const auto whenRead=rankAt(candidate.actor,candidate.observed);
                        if(!whenRead.rank||whenRead.since!=candidate.mandate)continue;
                    }
                    if(qualified)qualified->insert(candidate.proof);
                    const auto parent=parents.constFind(candidate.previous);
                    const auto previous=parent==parents.cend()?nullptr:&*parent;
                    const auto authorRank=previous?qMax(previous->rank,rankAt(previous->author,candidate.created).rank):0;
                    if(!refusal(candidate,previous,authority.rank,authorRank,previous&&!lost(*previous,candidate.created)).isEmpty())continue;
                    Row row=previous?*previous:Row{candidate.id,candidate.proof,candidate.actor,{},candidate.content,
                        candidate.created,candidate.mandate,candidate.created,1,authority.rank,false};
                    row.proof=candidate.proof;
                    row.content=candidate.content;
                    row.modified=candidate.created;
                    row.revision=candidate.revision;
                    if(candidate.action==Action::Remove){
                        row.removed=true;if(earlier(row,tombstone))tombstone=std::move(row);
                        continue;
                    }
                    if(revision==current.revision+1&&candidate.previous==current.proof&&earlier(row,selected))selected=row;
                    const auto proof=row.proof;next.insert(proof,std::move(row));
                }
                // A valid removal on a concurrent parent is terminal for the logical announcement.
                if(tombstone.revision){current=std::move(tombstone);break;}
                if(selected.revision)current=std::move(selected);
                if(next.isEmpty())break;
                parents=std::move(next);
            }
            if (current.revision) rows.append(std::move(current));
        }
        std::sort(rows.begin(),rows.end(),[](const Row& a,const Row& b){
            if(a.published!=b.published)return a.published>b.published;
            return a.id!=b.id?a.id<b.id:a.author<b.author;
        });
        return rows;
    }
private:
    QHash<QString,QMap<int,QVector<Event>>> events_;
};

inline QVector<Row> active(const QVector<Row>& rows, qint64 now) {
    QVector<Row> result;
    for (const auto& row : rows) if (row.active(now)) result.append(row);
    const auto limit=qMin<qsizetype>(3,result.size());
    std::partial_sort(result.begin(),result.begin()+limit,result.end(),[](const Row& a,const Row& b){
        if(a.content.start!=b.content.start)return a.content.start>b.content.start;
        return a.id!=b.id?a.id<b.id:a.author<b.author;
    });
    result.resize(limit);
    return result;
}

class Feed final : public QAbstractListModel {
public:
    using QAbstractListModel::QAbstractListModel;
    int rowCount(const QModelIndex& parent = {}) const override { return parent.isValid() ? 0 : int(rows_.size()); }
    QVariant data(const QModelIndex& index, int role) const override {
        if (!index.isValid() || index.row() >= rows_.size()) return {};
        const auto& row = rows_.at(index.row());
        if (role == Qt::DisplayRole) return row.content.text;
        if (role == Qt::ToolTipRole) return row.content.link.label();
        return {};
    }
    const QVector<Row>& rows() const { return rows_; }
    void update(QVector<Row> rows) {
        if (rows == rows_) return;
        beginResetModel();
        rows_ = std::move(rows);
        endResetModel();
    }
private:
    QVector<Row> rows_;
};

} // namespace pgn::social::news
