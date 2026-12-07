#pragma once

// The optional Number Lens corpus of a Full Node, built by the node from its
// OWN chain: nothing is downloaded and nothing needs a signature. It holds
// every revealed report of the current chain exactly as the local Core
// publishes it (ticket lease, confirmed report, both audit records), one JSON
// line per report, with a manifest that names the chain tip it was read at.

#include "wallet/disclosed_reports.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>

#include <memory>

namespace pgn::wallet {

struct RevealedCorpusPaths {
    QString folder;
    QString data() const { return QDir(folder).filePath(QStringLiteral("revealed-reports.jsonl")); }
    QString part() const { return data() + QStringLiteral(".part"); }
    QString manifest() const { return QDir(folder).filePath(QStringLiteral("manifest.json")); }
};

// The installed corpus of this chain, or an empty object.
inline QJsonObject readRevealedCorpus(const QString& folder, const QString& genesis)
{
    const RevealedCorpusPaths paths{folder};
    QFile file(paths.manifest());
    if (!file.open(QIODevice::ReadOnly) || file.size() > 65536) return {};
    const auto manifest = QJsonDocument::fromJson(file.readAll()).object();
    const QFileInfo data(paths.data());
    if (manifest.value("schema") != "PGN_NUMBER_LENS_CORPUS_V1" || manifest.value("genesis") != genesis ||
        !data.isFile() || data.size() != manifest.value("bytes").toInteger(-1))
        return {};
    return manifest;
}

// Removes only the corpus files: the chain and every other archive stay.
inline bool removeRevealedCorpus(const QString& folder)
{
    const RevealedCorpusPaths paths{folder};
    bool removed = true;
    for (const auto& path : {paths.manifest(), paths.data(), paths.part()})
        if (QFileInfo::exists(path)) removed = QFile::remove(path) && removed;
    return removed;
}

class RevealedCorpusBuild : public std::enable_shared_from_this<RevealedCorpusBuild>
{
public:
    static constexpr qint64 MaxBytes = 512LL * 1024 * 1024;
    using Progress = std::function<void(qint64 read, qint64 total)>;
    using Done = std::function<void(QJsonObject manifest, QString error)>;

    static std::shared_ptr<RevealedCorpusBuild> start(QString folder, QString genesis, DisclosedPageRead read,
                                                      Progress progress, Done done)
    {
        auto build = std::shared_ptr<RevealedCorpusBuild>(new RevealedCorpusBuild);
        build->m_paths.folder = std::move(folder);
        build->m_genesis = std::move(genesis);
        build->m_read = std::move(read);
        build->m_progress = std::move(progress);
        build->m_done = std::move(done);
        if (!QDir().mkpath(build->m_paths.folder)) {
            build->finish({}, QStringLiteral("The corpus folder cannot be created"));
            return build;
        }
        build->m_file.setFileName(build->m_paths.part());
        if (!build->m_file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            build->finish({}, QStringLiteral("The corpus file cannot be written"));
            return build;
        }
        build->restart();
        return build;
    }

    // Takes effect when the page being read arrives; the partial file is removed.
    void cancel() { m_cancelled = true; }
    bool running() const { return static_cast<bool>(m_done); }

private:
    RevealedCorpusBuild() = default;

    void restart()
    {
        m_file.resize(0);
        m_file.seek(0);
        m_rows = m_bytes = 0;
        m_collector = std::make_unique<DisclosedReportCollector>(m_genesis);
        m_collector->record = [this](const QJsonObject& row) {
            if (m_failed) return;
            const auto line = QJsonDocument(row).toJson(QJsonDocument::Compact) + '\n';
            if (m_bytes + line.size() > MaxBytes || m_file.write(line) != line.size()) m_failed = true;
            else { ++m_rows; m_bytes += line.size(); }
        };
        next();
    }

    void next()
    {
        m_read(m_collector->nextOffset(), [self = shared_from_this()](QJsonObject view, QString error) {
            self->page(view, std::move(error));
        });
    }

    void page(const QJsonObject& view, QString error)
    {
        if (m_cancelled) { finish({}, QStringLiteral("cancelled")); return; }
        if (error.isEmpty()) error = m_collector->accept(view);
        if (error.isEmpty() && m_failed) error = QStringLiteral("The corpus file could not be written (disk full or over 512 MB)");
        if (error == disclosed_detail::moved() && --m_attempts > 0) { restart(); return; }
        if (!error.isEmpty()) { finish({}, error); return; }
        if (m_progress) m_progress(m_collector->nextOffset(), m_collector->total());
        if (m_collector->complete()) install();
        else next();
    }

    void install()
    {
        if (!m_file.flush()) { finish({}, QStringLiteral("The corpus file could not be written")); return; }
        m_file.close();
        QFile data(m_paths.part());
        QCryptographicHash sha(QCryptographicHash::Sha256);
        if (!data.open(QIODevice::ReadOnly) || !sha.addData(&data)) { finish({}, QStringLiteral("The corpus file could not be read back")); return; }
        const auto bytes = data.size();
        data.close();
        QFile::remove(m_paths.data());
        if (!QFile::rename(m_paths.part(), m_paths.data())) { finish({}, QStringLiteral("The corpus file could not be installed")); return; }
        const QJsonObject manifest{{"schema", "PGN_NUMBER_LENS_CORPUS_V1"}, {"genesis", m_genesis},
                                   {"bestblockhash", m_collector->tip()}, {"height", m_collector->height()},
                                   {"rows", m_rows}, {"bytes", bytes}, {"sha256", QString::fromLatin1(sha.result().toHex())},
                                   {"file", QFileInfo(m_paths.data()).fileName()},
                                   {"built_utc", QDateTime::currentDateTimeUtc().toString(Qt::ISODate)},
                                   {"source", "full_node"}};
        QSaveFile out(m_paths.manifest());
        if (!out.open(QIODevice::WriteOnly) || out.write(QJsonDocument(manifest).toJson()) < 0 || !out.commit()) {
            QFile::remove(m_paths.data());
            finish({}, QStringLiteral("The corpus manifest could not be written"));
            return;
        }
        finish(manifest, {});
    }

    void finish(QJsonObject manifest, QString error)
    {
        if (!error.isEmpty()) {
            if (m_file.isOpen()) m_file.close();
            QFile::remove(m_paths.part());
        }
        m_read = nullptr;
        m_collector.reset();
        auto done = std::move(m_done);
        m_done = nullptr;
        if (done) done(std::move(manifest), std::move(error));
    }

    RevealedCorpusPaths m_paths;
    QString m_genesis;
    DisclosedPageRead m_read;
    Progress m_progress;
    Done m_done;
    QFile m_file;
    std::unique_ptr<DisclosedReportCollector> m_collector;
    qint64 m_rows = 0, m_bytes = 0;
    int m_attempts = 3;
    bool m_cancelled = false, m_failed = false;
};

}  // namespace pgn::wallet
