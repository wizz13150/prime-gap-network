#pragma once
#include <string>
#include <cmath>

// Host side of the Number Lens page bridge that needs no widget: the files the
// page offers for export and the external links it may open. The embedded
// browser refuses downloads and new windows, so the host does both itself.

#include <QByteArray>
#include <QFile>
#include <QIODevice>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QRegularExpression>
#include <QSaveFile>
#include <QString>
#include <QUrl>

#include <atomic>
#include <exception>
#include <functional>
#include <optional>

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

struct ExportFile {
    QString fileName, mimeType;
    QByteArray bytes;
};

// Writes a file whole or not at all: the rows go to a temporary file beside it, which takes its name only once every
// byte is there (QSaveFile). An error, an interruption or a closed Horizon leaves the former file, or none.
// write returns why the file cannot be whole, or nothing. Returns the same, or nothing once the file is saved.
struct ExportRun {
    std::atomic<qsizetype> done{0}, total{0};  // rows written, rows in all (0: not known before the end)
    std::atomic_bool stop{false};              // asked by the user or by a closing Horizon
    QString note;                              // what the user must know of the saved file; read once it is written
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
        return QFile::exists(path) ? QStringLiteral("%1: close the file if another program has it open, or save under another name").arg(out.errorString())
                                   : out.errorString();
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

// The rows a Workbench selection exports (Alex, 21 Dec 2026): [block, report, lower prime, gap] each, checked one by
// one because they come from the page. The upper prime and the merit are worked out here, never taken from it.
// A gap of this computer's reports has no block: height -1.
struct SelectedGap {
    qint64 height{}, gap{};
    QString report, lower, upper;
    double merit{};
};
inline std::optional<SelectedGap> selectedGap(const QJsonArray& row)
{
    static const QRegularExpression request(QStringLiteral("^[A-Za-z0-9_.:-]{1,96}$")), prime(QStringLiteral("^[1-9][0-9]{0,79}$"));
    if (row.size() < 4 || !row.at(0).isDouble() || !row.at(3).isDouble()) return std::nullopt;
    const double height = row.at(0).toDouble(), gap = row.at(3).toDouble();
    SelectedGap out{row.at(0).toInteger(-1), row.at(3).toInteger(), row.at(1).toString(), row.at(2).toString(), {}, 0};
    if (height < -1 || height > 1e9 || height != std::floor(height) || gap < 1 || gap > 1e7 || gap != std::floor(gap) ||
        !request.match(out.report).hasMatch() || !prime.match(out.lower).hasMatch())
        return std::nullopt;
    // Upper prime: decimal addition, exact at any size.
    QByteArray upper = out.lower.toLatin1();
    qint64 carry = out.gap;
    for (int i = upper.size() - 1; i >= 0 && carry; --i) {
        const qint64 digit = (upper[i] - '0') + carry;
        upper[i] = char('0' + digit % 10);
        carry = digit / 10;
    }
    if (carry) upper.prepend(QByteArray::number(carry));
    out.upper = QString::fromLatin1(upper);
    out.merit = double(gap / std::log(std::stold(out.lower.toStdString())));
    return out;
}
// Both return why the file cannot be whole, or nothing.
inline QString writeSelectionCsv(const QJsonArray& rows, QIODevice& out, const std::function<bool(qsizetype, qsizetype)>& step = {})
{
    if (rows.isEmpty()) return QStringLiteral("the selection is empty");
    out.write("block,report,lower_prime,upper_prime,gap,merit\n");
    for (qsizetype i = 0; i < rows.size(); ++i) {
        if (step && !step(i, rows.size())) return QStringLiteral("cancelled");
        const auto gap = selectedGap(rows.at(i).toArray());
        if (!gap) return QStringLiteral("a row of the selection is malformed");
        out.write((gap->height < 0 ? QByteArray() : QByteArray::number(gap->height)) + ',' + gap->report.toLatin1() + ',' + gap->lower.toLatin1() + ',' + gap->upper.toLatin1() +
                  ',' + QByteArray::number(gap->gap) + ',' + QByteArray::number(gap->merit, 'f', 6) + '\n');
    }
    return {};
}
inline QString writeSelectionJson(const QJsonArray& rows, const QJsonObject& head, QIODevice& out,
                                  const std::function<bool(qsizetype, qsizetype)>& step = {})
{
    bool whole = true;
    writeJsonRows(out, head, QStringLiteral("gaps"), rows.size(), [&](qsizetype i) {
        const auto gap = selectedGap(rows.at(i).toArray());
        whole = whole && gap;
        return gap ? QJsonObject{{"block", gap->height < 0 ? QJsonValue() : QJsonValue(gap->height)}, {"report", gap->report}, {"lower_prime", gap->lower}, {"upper_prime", gap->upper},
                                 {"gap", gap->gap}, {"merit", gap->merit}} : QJsonObject{};
    }, step);
    return whole ? QString() : QStringLiteral("a row of the selection is malformed");
}

}  // namespace pgn::ui::number_lens
