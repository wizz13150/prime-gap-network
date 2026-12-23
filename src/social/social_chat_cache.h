#pragma once
#include "social/social_data.h"
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QSet>
#include <QTimeZone>
#include <algorithm>
#include <iterator>
#include <optional>

// The chat as it was last read from the node, kept beside the saved ranking so that an opening shows the channels and
// their last messages before the node answers (Alex, 23 Dec 2026). One file per chain and per profile. It holds what
// the node published and nothing else: no draft, no message still waiting, no key and no token.
namespace pgn::social {
struct ChatCache {
    QString subject, channel;                 // whose chat it is, and the channel that was on screen
    QVector<Channel> channels;
    QMap<QString, QVector<Entry>> messages;   // by channel, oldest first
    bool empty() const { return channels.isEmpty(); }
};
namespace chat_cache {
inline constexpr qint64 maxBytes = 2 * 1024 * 1024;
inline constexpr int maxMessages = 100, maxChannels = 64;
inline constexpr auto schema = "PGN_SOCIAL_CHAT_CACHE_V1";

inline QString folder(const QString& directory, const QString& genesis)
{
    if (directory.isEmpty() || !Identity{genesis, "public"}.valid()) return {};
    return QDir(directory).filePath(genesis);
}
inline QString path(const QString& directory, const QString& genesis, const QString& subject)
{
    const auto place = folder(directory, genesis);
    if (place.isEmpty() || !Identity{genesis, subject}.valid()) return {};
    return place + "/chat-" + QString::fromLatin1(QCryptographicHash::hash(subject.toUtf8(), QCryptographicHash::Sha256).toHex().left(16)) + ".json";
}
// What a reading of the node just showed: the directory, and the last messages of the channel on screen.
inline void remember(ChatCache& cache, const QString& subject, const QString& channel, const QVector<Channel>& channels,
                     const QVector<Entry>& entries)
{
    if (cache.subject != subject) cache = {};
    cache.subject = subject;
    cache.channels = channels.mid(0, maxChannels);
    QSet<QString> listed;
    for (auto& one : cache.channels) { one.unread = 0; listed.insert(one.id); }
    for (auto it = cache.messages.begin(); it != cache.messages.end();) it = listed.contains(it.key()) ? std::next(it) : cache.messages.erase(it);
    if (channel.isEmpty() || !listed.contains(channel)) return;
    cache.channel = channel;
    cache.messages[channel] = entries.mid(qMax(0, int(entries.size()) - maxMessages));
}
// The same bytes for the same content: nothing in them tells when they were made. Empty when there is nothing to keep.
inline QByteArray bytes(const ChatCache& cache, const QString& genesis)
{
    if (cache.empty() || !Identity{genesis, cache.subject}.valid()) return {};
    for (int most = maxMessages; most > 0; most /= 2) {
        QJsonArray channels;
        for (const auto& one : cache.channels)
            channels.append(QJsonObject{{"id", one.id}, {"name", one.name}, {"description", one.description}, {"category", one.category}});
        QJsonObject messages;
        for (auto it = cache.messages.cbegin(); it != cache.messages.cend(); ++it) {
            QJsonArray rows;
            for (const auto& e : it.value().mid(qMax(0, int(it.value().size()) - most))) {
                QJsonObject row{{"id", e.id}, {"author", e.author}, {"author_id", e.authorId}, {"body", e.body},
                                {"created_ms", e.createdUtc.toMSecsSinceEpoch()}, {"bbcode", e.bbcode}};
                if (e.pinned) row.insert("pinned", true);
                if (!e.parents.isEmpty()) row.insert("parents", QJsonArray::fromStringList(e.parents));
                rows.append(row);
            }
            messages.insert(it.key(), rows);
        }
        const auto data = QJsonDocument(QJsonObject{{"schema", schema}, {"genesis", genesis}, {"subject", cache.subject},
            {"channel", cache.channel}, {"channels", channels}, {"messages", messages}}).toJson(QJsonDocument::Compact);
        if (data.size() <= maxBytes) return data;
    }
    return {};
}
// Nothing unless the bytes are a chat of this chain (and of this profile when one is named), within the limits above.
inline std::optional<ChatCache> parse(const QByteArray& data, const QString& genesis, const QString& subject = {})
{
    if (data.isEmpty() || data.size() > maxBytes) return {};
    const auto all = QJsonDocument::fromJson(data).object();
    ChatCache cache;
    cache.subject = all.value("subject").toString();
    if (all.value("schema") != schema || all.value("genesis") != genesis || !Identity{genesis, cache.subject}.valid() ||
        (!subject.isEmpty() && subject != cache.subject)) return {};
    const auto text = [](const QJsonValue& value, int most) { const auto s = value.toString(); return s.size() <= most ? s : QString{}; };
    QSet<QString> listed;
    for (const auto& value : all.value("channels").toArray()) {
        const auto one = value.toObject();
        Channel channel{text(one.value("id"), 128), text(one.value("name"), 128), text(one.value("description"), 512), 0, text(one.value("category"), 128)};
        if (channel.id.isEmpty() || channel.name.isEmpty() || listed.contains(channel.id) || cache.channels.size() >= maxChannels) continue;
        listed.insert(channel.id);
        cache.channels.append(channel);
    }
    if (cache.empty()) return {};
    const auto messages = all.value("messages").toObject();
    for (auto it = messages.constBegin(); it != messages.constEnd(); ++it) {
        if (!listed.contains(it.key())) continue;
        QVector<Entry> rows;
        QSet<QString> ids;
        for (const auto& value : it.value().toArray()) {
            const auto row = value.toObject();
            Entry e;
            e.id = text(row.value("id"), 128); e.author = text(row.value("author"), 128); e.authorId = text(row.value("author_id"), 256);
            e.body = text(row.value("body"), 32768); e.bbcode = row.value("bbcode").toBool(); e.pinned = row.value("pinned").toBool();
            e.createdUtc = QDateTime::fromMSecsSinceEpoch(row.value("created_ms").toInteger(), QTimeZone::utc());
            for (const auto& parent : row.value("parents").toArray()) if (e.parents.size() < 8) e.parents.append(text(parent, 128));
            if (e.id.isEmpty() || e.authorId.isEmpty() || row.value("created_ms").toInteger() <= 0 || ids.contains(e.id)) continue;
            ids.insert(e.id);
            rows.append(e);
        }
        std::stable_sort(rows.begin(), rows.end(), [](const Entry& a, const Entry& b) { return a.createdUtc == b.createdUtc ? a.id < b.id : a.createdUtc < b.createdUtc; });
        cache.messages.insert(it.key(), rows.mid(qMax(0, int(rows.size()) - maxMessages)));
    }
    cache.channel = listed.contains(all.value("channel").toString()) ? all.value("channel").toString() : cache.channels.first().id;
    return cache;
}
// Reads the disk: never called on the interface's thread. Without a profile, the chat this chain kept last.
inline std::optional<ChatCache> load(const QString& directory, const QString& genesis, const QString& subject = {})
{
    auto filename = path(directory, genesis, subject);
    if (subject.isEmpty()) {
        const auto found = QDir(folder(directory, genesis)).entryInfoList({"chat-*.json"}, QDir::Files, QDir::Time);
        if (folder(directory, genesis).isEmpty() || found.isEmpty()) return {};
        filename = found.first().absoluteFilePath();
    }
    QFile file(filename);
    if (filename.isEmpty() || !file.open(QIODevice::ReadOnly) || file.size() > maxBytes) return {};
    return parse(file.read(maxBytes + 1), genesis, subject);
}
// Writes the disk: never called on the interface's thread.
inline bool save(const QString& filename, const QByteArray& data)
{
    if (filename.isEmpty() || data.isEmpty() || data.size() > maxBytes || !QDir().mkpath(QFileInfo(filename).absolutePath())) return false;
    QSaveFile file(filename);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size() && file.commit();
}
} // namespace chat_cache
} // namespace pgn::social
