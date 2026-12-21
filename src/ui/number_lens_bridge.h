#pragma once
#include <string>
#include <cmath>

// Host side of the Number Lens page bridge that needs no widget: the files the
// page offers for export and the external links it may open. The embedded
// browser refuses downloads and new windows, so the host does both itself.

#include <QByteArray>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QRegularExpression>
#include <QString>
#include <QUrl>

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
inline std::optional<QByteArray> selectionCsv(const QJsonArray& rows, QString* error)
{
    static const QRegularExpression request(QStringLiteral("^[A-Za-z0-9_.:-]{1,96}$")), prime(QStringLiteral("^[1-9][0-9]{0,79}$"));
    const auto fail = [error](const QString& why) { if (error) *error = why; return std::optional<QByteArray>{}; };
    if (rows.isEmpty()) return fail(QStringLiteral("the selection is empty"));
    if (rows.size() > 50000) return fail(QStringLiteral("the selection holds more than 50,000 gaps"));
    QByteArray out("block,report,lower_prime,upper_prime,gap,merit\n");
    for (const auto& value : rows) {
        const auto row = value.toArray();
        if (row.size() != 4 || !row.at(0).isDouble() || !row.at(3).isDouble()) return fail(QStringLiteral("a row of the selection is malformed"));
        const double height = row.at(0).toDouble(), gap = row.at(3).toDouble();
        const auto report = row.at(1).toString(), lower = row.at(2).toString();
        if (height < 0 || height > 1e9 || height != std::floor(height) || gap < 1 || gap > 1e7 || gap != std::floor(gap) ||
            !request.match(report).hasMatch() || !prime.match(lower).hasMatch())
            return fail(QStringLiteral("a row of the selection is malformed"));
        // Upper prime: decimal addition, exact at any size.
        QByteArray upper = lower.toLatin1();
        qint64 carry = qint64(gap);
        for (int i = upper.size() - 1; i >= 0 && carry; --i) {
            const qint64 digit = (upper[i] - '0') + carry;
            upper[i] = char('0' + digit % 10);
            carry = digit / 10;
        }
        if (carry) upper.prepend(QByteArray::number(carry));
        const long double ln = std::log(std::stold(lower.toStdString()));
        out += QByteArray::number(qint64(height)) + ',' + report.toLatin1() + ',' + lower.toLatin1() + ',' + upper + ',' +
               QByteArray::number(qint64(gap)) + ',' + QByteArray::number(double(gap / ln), 'f', 6) + '\n';
    }
    return out;
}

}  // namespace pgn::ui::number_lens
