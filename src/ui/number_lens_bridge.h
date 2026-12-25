#pragma once

// Host side of the Number Lens page bridge that needs no widget: the files the
// page offers for export and the external links it may open. The embedded
// browser refuses downloads and new windows, so the host does both itself.

#include <QByteArray>
#include <QElapsedTimer>
#include <QFile>
#include <QIODevice>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QList>
#include <QObject>
#include <QPair>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QUrl>

#include <algorithm>
#include <atomic>
#include <exception>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <thread>
#include <utility>

namespace pgn::ui::number_lens {

// The page carries its datasets in one JSON block.
inline QJsonObject pageData(const QByteArray& html)
{
    static const QByteArray open = QByteArrayLiteral(R"(<script type="application/json" id="lens-data">)");
    const auto start = html.indexOf(open);
    if (start < 0) return {};
    const auto body = start + open.size();
    const auto end = html.indexOf("</script>", body);
    if (end < 0) return {};
    QJsonParseError error{};
    const auto document = QJsonDocument::fromJson(html.mid(body, end - body), &error);
    return error.error == QJsonParseError::NoError && document.isObject() ? document.object() : QJsonObject{};
}

// The calls that hand one packet to the page. A browser takes a call of a limited size: a longer packet leaves in numbered
// parts, put back together by the page (pgnNumberLensPart). Until 25 Dec 2026 a view past 528 KB was refused, and the page
// was not told which one: with 5,053 tickets on the chain, "Anatomy of a gap" waited for ever.
inline QStringList lensCalls(const QJsonObject& packet, qsizetype most = 256 * 1024)
{
    const auto text = QString::fromUtf8(QJsonDocument(packet).toJson(QJsonDocument::Compact));
    if (text.size() <= most) return {QStringLiteral("window.pgnNumberLensApply?.(") + text + QStringLiteral(");")};
    QStringList calls;
    for (qsizetype at = 0; at < text.size();) {
        auto size = std::min(most, text.size() - at);
        if (at + size < text.size() && size > 1 && text.at(at + size - 1).isHighSurrogate()) --size;  // never half a letter
        const auto part = QString::fromUtf8(QJsonDocument(QJsonArray{text.mid(at, size)}).toJson(QJsonDocument::Compact));
        calls.append(QStringLiteral("window.pgnNumberLensPart?.(") + part + QStringLiteral("[0],%1,%2);").arg(at).arg(text.size()));
        at += size;
    }
    return calls;
}

struct ExportFile {
    QString fileName, mimeType;
    QByteArray bytes;
};

// Asks the disk a question off the thread of the window. A network drive out of reach holds its caller for a minute: past
// most milliseconds it is Silent, and its thread is left to end by itself, so that a closing Horizon does not wait either.
enum class Place { Silent, There, Gone };
inline void askPlace(QObject* to, std::function<bool()> there, std::function<void(Place)> then, int most = 1000)
{
    const auto said = std::make_shared<std::atomic<Place>>(Place::Silent);
    std::thread([said, there = std::move(there)] { *said = there() ? Place::There : Place::Gone; }).detach();
    auto* timer = new QTimer(to);
    QElapsedTimer spent;
    spent.start();
    QObject::connect(timer, &QTimer::timeout, to, [timer, said, spent, most, then = std::move(then)] {
        const auto place = said->load();
        if (place == Place::Silent && !spent.hasExpired(most)) return;
        timer->stop();
        timer->deleteLater();
        then(place);
    });
    timer->start(5);
}

// Writes a file whole or not at all: the rows go to a temporary file beside it, which takes its name only once every
// byte is there (QSaveFile). An error, an interruption or a closed Horizon leaves the former file, or none.
// write returns why the file cannot be whole, or nothing. Returns the same, or nothing once the file is saved.
struct ExportRun {
    std::atomic<qsizetype> done{0}, total{0};  // rows written, rows in all (0: not known before the end)
    std::atomic_bool stop{false};              // asked by the user or by a closing Horizon
    qint64 op = 0;                             // the number of the request, which every answer about it carries
    QString note;                              // what the user must know of the saved file; read once it is written
    qint64 size = 0;                           // of the saved file; read once it is written
    std::function<bool(qsizetype, qsizetype)> step()
    {
        return [this](qsizetype now, qsizetype all) { done = now; total = all; return !stop; };
    }
};
using ExportWrite = std::function<QString(QIODevice&, ExportRun&)>;
// A write that a full disk cuts short is not an error for QSaveFile (seen with Qt 6.4.2): it is one here.
class WholeFile final : public QSaveFile {
public:
    using QSaveFile::QSaveFile;
    bool cut = false;

protected:
    qint64 writeData(const char* data, qint64 size) override
    {
        const auto done = QSaveFile::writeData(data, size);
        if (done != size) {
            cut = true;
            cancelWriting();
        }
        return done;
    }
};
inline QString saveWhole(const QString& path, const ExportWrite& write, ExportRun& run)
{
    WholeFile out(path);
    const auto refused = [&out, &path] {
        auto why = out.errorString();
        while (why.endsWith(QLatin1Char('.'))) why.chop(1);  // Windows ends its own sentences, and ours goes on
        return QFile::exists(path) ? QStringLiteral("%1: close the file if another program has it open, or save under another name").arg(why) : why;
    };
    if (!out.open(QIODevice::WriteOnly)) return refused();
    try {
        if (const auto why = write(out, run); !why.isEmpty()) return why;
        if (run.stop) return QStringLiteral("cancelled");
    } catch (const std::exception& why) {
        return QString::fromUtf8(why.what());
    }
    // The last kilobytes wait in memory, and commit() says nothing when they do not fit: they leave before it.
    const bool whole = out.flush();
    if (!whole) out.cancelWriting();
    if (out.commit()) return {};  // refused after any write that failed
    if (out.cut || !whole) return QStringLiteral("the disk is full or refuses the file: free some space, or save it elsewhere");
    return refused();
}

// The bytes QJsonDocument would give for `object` holding `count` rows in its array `key`, one row in memory at a time.
template <class Row>
void writeJsonRows(QIODevice& out, QJsonObject object, const QString& key, qsizetype count, Row row,
                   const std::function<bool(qsizetype done, qsizetype total)>& step = {})
{
    object.insert(key, QJsonArray{});
    const auto frame = QJsonDocument(object).toJson(QJsonDocument::Indented);
    const auto open = "\n    \"" + key.toUtf8() + "\": [\n";
    const auto at = frame.indexOf(open) + open.size();
    out.write(frame.left(at));
    for (qsizetype i = 0; i < count; ++i) {
        if (step && !step(i, count)) return;
        auto text = QJsonDocument(row(i)).toJson(QJsonDocument::Indented);
        text.chop(1);
        text.replace("\n", "\n        ");
        out.write("        " + text + (i + 1 < count ? ",\n" : "\n"));
    }
    out.write(frame.mid(at));
}

inline bool exportFileName(const QString& name)
{
    static const QRegularExpression pattern(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._-]{0,120}\\.(json|csv)$"));
    return pattern.match(name).hasMatch();
}

// A file that ships inside the page itself, by its export key.
inline std::optional<ExportFile> pageExport(const QJsonObject& data, const QString& key)
{
    static const QRegularExpression keyPattern(QStringLiteral("^[a-z][a-z0-9-]{0,40}$"));
    if (!keyPattern.match(key).hasMatch()) return std::nullopt;
    const auto entry = data.value("exports").toObject().value(key).toArray();
    if (entry.size() != 3 || !entry[0].isString() || !entry[1].isString() || !entry[2].isString()) return std::nullopt;
    ExportFile file{entry[0].toString(), entry[1].toString(), entry[2].toString().toUtf8()};
    if (!exportFileName(file.fileName) || (file.mimeType != "application/json" && file.mimeType != "text/csv"))
        return std::nullopt;
    return file;
}

// Only https links that are written in the page itself may leave Horizon.
inline std::optional<QUrl> pageLink(const QByteArray& html, const QString& text)
{
    if (text.isEmpty() || text.size() > 2048 || text.contains('"') || text.contains('\\') || text.contains('<'))
        return std::nullopt;
    const QUrl url(text, QUrl::StrictMode);
    if (!url.isValid() || url.scheme() != "https" || url.host().isEmpty() || !url.userInfo().isEmpty() || url.port() != -1)
        return std::nullopt;
    auto escaped = text.toUtf8();
    escaped.replace("&", "&amp;");
    for (const auto& written : {text.toUtf8(), escaped})
        if (html.contains("href=\"" + written + "\"") || html.contains("href=\\\"" + written + "\\\"")) return url;
    return std::nullopt;
}

// A list of the page: one of its messages has a maximum size, a list has none. It comes in several, the first one saying
// what it is, the last one how many rows it holds.
struct PageList {
    QJsonObject head;
    QJsonArray rows;
    bool missing = false;  // a part did not arrive
};
class PageLists {
public:
    std::optional<PageList> take(const QJsonObject& message)
    {
        auto& list = lists_[message.value("event").toString()];
        if (message.value("first").toBool()) list = {message, {}};
        for (const auto& row : message.value("rows").toArray()) list.rows.append(row);
        if (!message.value("last").toBool()) return std::nullopt;
        auto whole = std::exchange(list, {});
        whole.missing = whole.rows.size() != message.value("count").toInteger(-1);
        return whole;
    }

private:
    std::map<QString, PageList> lists_;
};

// What the page asks while its tab is out of sight, in the order asked. A reading or a comparison is waited for by one view, which
// needs its last answer only: the last question of each sort is kept. Every file asked is kept, and a list in several parts whole.
// A question that would take more memory than Held is dropped whole and said at once (Full).
class HiddenQuestions {
public:
    enum class Kept { Yes, Full, Dropped };  // Dropped: the rest of a list already said to be too much
    static constexpr qsizetype Held = 64 * 1024 * 1024;  // characters: some 600,000 gaps
    explicit HiddenQuestions(qsizetype most = Held) : most_(most) {}

    static bool file(const QString& event) { return event == "export" || event == "export-findings" || event == "export-selection"; }

    Kept keep(QJsonObject message)
    {
        const auto event = message.value("event").toString();
        const auto op = message.value("op").toInteger();  // every part of a list says which request it belongs to
        const bool part = message.contains("rows"), first = !part || message.value("first").toBool();
        if (first) {
            dropped_.remove({event, op});
            if (!file(event) && !event.startsWith("export-"))
                removeIf([&](const Asked& old) {
                    if (old.event != event) return false;
                    if (old.message.value("force").toBool()) message["force"] = true;  // a reading asked by hand stays one
                    return true;
                });
        } else if (dropped_.contains({event, op})) return Kept::Dropped;
        const auto size = QJsonDocument(message).toJson(QJsonDocument::Compact).size() + 200;
        if (size_ + size > most_ && (part || event.startsWith("export"))) {
            if (part) {
                removeIf([&](const Asked& old) { return old.event == event && old.op == op; });
                dropped_.insert({event, op});
            }
            return Kept::Full;
        }
        size_ += size;
        asked_.append({event, op, size, message});
        return Kept::Yes;
    }
    QList<QJsonObject> take()
    {
        QList<QJsonObject> all;
        for (const auto& one : std::as_const(asked_)) all.append(one.message);
        asked_.clear();
        size_ = 0;
        return all;
    }

private:
    struct Asked {
        QString event;
        qint64 op;
        qsizetype size;
        QJsonObject message;
    };
    template <class Which> void removeIf(Which which)
    {
        asked_.removeIf([&](const Asked& old) {
            if (!which(old)) return false;
            size_ -= old.size;
            return true;
        });
    }
    qsizetype most_, size_ = 0;
    QSet<QPair<QString, qint64>> dropped_;
    QList<Asked> asked_;
};

// Explorer cuts its arguments at a comma, even inside a path, unless the path is between quotes.
inline QString explorerSelect(const QString& nativePath)
{
    return QStringLiteral("/select,\"%1\"").arg(nativePath);
}

}  // namespace pgn::ui::number_lens
