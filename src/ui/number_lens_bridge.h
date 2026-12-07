#pragma once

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

}  // namespace pgn::ui::number_lens
