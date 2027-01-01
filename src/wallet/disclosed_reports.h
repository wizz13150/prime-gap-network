#pragma once

// Revealed (disclosed) reports of the CURRENT chain, for Number Lens.
//
// Both transports already publish the same validated PGN_WORK_VIEW_V1 pages:
// the local Core (getpgnworkview, Full Node) and the network gateway
// (/v1/work-view, Light Miner). A report counts as disclosed once it is
// confirmed in a block and both independent audits passed. Its interval, its
// registration height and its audit settlement height come from the chain.
//
// Every page must come from ONE chain tip. If the tip moves between two pages
// the read restarts: offsets would shift under a new block.

#include <QByteArray>
#include <QHash>
#include <QIODevice>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QList>
#include <QRegularExpression>
#include <QSet>
#include <QString>
#include <QStringList>

#include <algorithm>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

namespace pgn::wallet {

namespace disclosed_detail {
inline bool decimal(const QJsonValue& value)
{
    static const QRegularExpression pattern(QStringLiteral("^(0|[1-9][0-9]{0,159})$"));
    return value.isString() && pattern.match(value.toString()).hasMatch();
}
inline bool hash(const QJsonValue& value)
{
    static const QRegularExpression pattern(QStringLiteral("^[0-9a-f]{64}$"));
    return value.isString() && pattern.match(value.toString()).hasMatch() && value.toString() != QString(64, '0');
}
inline bool script(const QJsonValue& value)
{
    static const QRegularExpression pattern(QStringLiteral("^([0-9a-f]{2}){1,200}$"));
    return value.isString() && pattern.match(value.toString()).hasMatch();
}
inline qint64 blockHeight(const QJsonValue& value)
{
    const auto n = value.toInteger(-1);
    return value.isDouble() && n >= 0 && n <= 2147483647 && value.toDouble() == double(n) ? n : -1;
}
// Exact order of canonical decimal strings.
inline bool less(const QString& a, const QString& b)
{
    return a.size() != b.size() ? a.size() < b.size() : a < b;
}
inline const QString& moved()
{
    static const QString text = QStringLiteral("The chain moved during the read");
    return text;
}
}

class DisclosedReportCollector
{
public:
    static constexpr int PageRows = 100;

    explicit DisclosedReportCollector(QString genesis) : m_genesis(std::move(genesis)) {}

    // Accepts the page read at nextOffset(). Returns an empty string, or why
    // the page cannot be joined with the pages already read.
    QString accept(const QJsonObject& view)
    {
        using namespace disclosed_detail;
        if (view.value("schema") != "PGN_WORK_VIEW_V1" || view.value("kind") != "tickets" ||
            view.value("offset").toInteger(-1) != m_next)
            return QStringLiteral("The work view page does not match the requested position");
        const auto state = view.value("state").toObject();
        if (state.value("genesis") != m_genesis || !hash(state.value("bestblockhash")) || blockHeight(state.value("height")) < 0)
            return QStringLiteral("The work view is not anchored to this chain");
        const auto total = blockHeight(state.value("active_lease_count"));
        if (total < 0) return QStringLiteral("The work view does not state its row count");
        if (m_tip.isEmpty()) {
            m_tip = state.value("bestblockhash").toString();
            m_height = blockHeight(state.value("height"));
            for (const char* key : {"range_origin", "range_limit", "ticket_width"})
                if (decimal(state.value(QLatin1String(key)))) m_domain.insert(QLatin1String(key), state.value(QLatin1String(key)));
        } else if (state.value("bestblockhash") != m_tip || blockHeight(state.value("height")) != m_height) {
            return moved();
        }
        // Unsettled gateway rows may come and go between two pages at one tip. They are listed first: when some of
        // them leave, every later row moves up by as many places, so those places are read again.
        if (const auto gone = m_total - total; gone > 0 && m_next > 0) {
            m_next = std::max<qint64>(0, m_next - gone);
            m_total = total;
            return {};
        }
        m_total = total;
        const auto index = [&view](const char* name) {
            QHash<QString, QJsonObject> result;
            for (const auto& value : view.value(QLatin1String(name)).toArray())
                result.insert(value.toObject().value("request_id").toString(), value.toObject());
            return result;
        };
        const auto reports = index("reports"), audits = index("audits");
        const auto leases = state.value("leases").toArray();
        if (leases.size() > PageRows) return QStringLiteral("The work view page is too large");
        for (const auto& value : leases) {
            const auto lease = value.toObject();
            const auto id = lease.value("request").toString();
            if (!hash(lease.value("request"))) return QStringLiteral("A report has no valid identity");
            if (m_seen.contains(id)) continue;  // Shifted by an unsettled row: already counted.
            m_seen.insert(id);
            ++m_listed;
            if (lease.value("source") == "gateway_pending") continue;  // Not on the chain yet.
            const auto report = reports.value(id), audit = audits.value(id);
            if (report.isEmpty() || !hash(report.value("block")) || blockHeight(report.value("height")) < 0) continue;
            QStringList stages;
            qint64 passed = -1;
            const auto jobs = audit.value("jobs").toArray();
            bool bothPassed = jobs.size() == 2;
            for (const auto& item : jobs) {
                const auto job = item.toObject();
                const auto stage = job.value("state").toString();
                static const QStringList known{"assigned", "committed", "passed", "failed"};
                stages.append(known.contains(stage) ? stage : QStringLiteral("unknown"));
                bothPassed = bothPassed && stage == "passed";
                passed = std::max(passed, blockHeight(job.value("passed_height")));
            }
            if (lease.value("state") != "audits_passed" && audit.value("audited") != true) { ++m_waiting; continue; }
            if (!decimal(lease.value("start")) || !decimal(lease.value("end")) ||
                !less(lease.value("start").toString(), lease.value("end").toString()))
                return QStringLiteral("A disclosed report has no exact interval");
            // The block that received the report. commitment_height is the block of the receipt, written when the audits
            // settle: read as the registration, it made every delay zero (1 Jan 2027).
            const auto registered = report.value("deposit_height").isDouble() ? blockHeight(report.value("deposit_height"))
                                  : report.contains("commitment_height")      ? blockHeight(report.value("commitment_height"))
                                                                              : blockHeight(report.value("height"));
            auto settled = blockHeight(lease.value("settlement_height"));
            if (settled < 0 && bothPassed) settled = passed;
            if (registered < 0 || registered > m_height || settled > m_height || (settled >= 0 && settled < registered))
                return QStringLiteral("A disclosed report has impossible block heights");
            if (record) record(QJsonObject{{"lease", lease}, {"report", report}, {"audit", audit}});
            QJsonObject row{{"request", id}, {"start", lease.value("start")}, {"end", lease.value("end")},
                            {"registered", registered}, {"settled", settled >= 0 ? QJsonValue(settled) : QJsonValue()},
                            {"audits", QJsonArray::fromStringList(stages)}};
            if (decimal(lease.value("ticket_number"))) row.insert("ticket_number", lease.value("ticket_number"));
            if (hash(report.value("report_root"))) row.insert("report_root", report.value("report_root"));
            // The request of an audit is the one of the ticket only when the ticket holds a Gold.
            if (report.value("ticket_request") != id && hash(report.value("ticket_request")))
                row.insert("ticket_request", report.value("ticket_request"));
            const auto owner = script(lease.value("miner_script")) ? lease.value("miner_script") : report.value("miner_script");
            if (script(owner)) row.insert("owner", owner);
            m_rows.append({lease.value("start").toString(), row});
        }
        m_next += leases.size();
        if (leases.isEmpty() || m_next >= m_total) {
            m_done = true;
        } else if (leases.size() < PageRows) {
            return QStringLiteral("The work view ended before its stated row count");
        }
        return {};
    }

    bool complete() const { return m_done; }
    int nextOffset() const { return int(m_next); }
    qint64 total() const { return m_total; }
    QString tip() const { return m_tip; }
    qint64 height() const { return m_height; }

    // Optional: receives every disclosed row exactly as published (lease, report, audit).
    std::function<void(const QJsonObject&)> record;

    // PGN_NUMBER_LENS_DISCLOSURES_V1, rows in number-line order.
    QJsonObject snapshot(const QString& source) const
    {
        auto rows = m_rows;
        std::sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) { return disclosed_detail::less(a.first, b.first); });
        QJsonArray array;
        for (const auto& row : rows) array.append(row.second);
        QJsonObject result{{"schema", "PGN_NUMBER_LENS_DISCLOSURES_V1"}, {"source", source},
                           {"genesis", m_genesis}, {"bestblockhash", m_tip}, {"height", m_height},
                           {"listed", m_listed}, {"waiting", m_waiting}, {"disclosed", qint64(m_rows.size())},
                           {"rows", array}};
        for (auto it = m_domain.begin(); it != m_domain.end(); ++it) result.insert(it.key(), it.value());
        return result;
    }

private:
    QString m_genesis, m_tip;
    qint64 m_height = -1, m_total = -1, m_next = 0, m_listed = 0, m_waiting = 0;
    bool m_done = false;
    QSet<QString> m_seen;
    QList<std::pair<QString, QJsonObject>> m_rows;  // by exact start
    QJsonObject m_domain;
};

using DisclosedPageReply = std::function<void(QJsonObject, QString)>;
using DisclosedPageRead = std::function<void(int offset, DisclosedPageReply)>;
using DisclosedReply = std::function<void(QJsonObject, QString)>;
using DisclosedProgress = std::function<void(int read, int total)>;

namespace disclosed_detail {
struct Run : std::enable_shared_from_this<Run> {
    QString genesis, source;
    DisclosedPageRead read;
    DisclosedReply done;
    DisclosedProgress progress;
    int attempts = 3;
    std::unique_ptr<DisclosedReportCollector> collector;

    void next()
    {
        if (!collector) collector = std::make_unique<DisclosedReportCollector>(genesis);
        // The pending callback owns the run; nothing else keeps it alive.
        read(collector->nextOffset(), [self = shared_from_this()](QJsonObject view, QString error) {
            self->page(view, std::move(error));
        });
    }
    void page(const QJsonObject& view, QString error)
    {
        if (error.isEmpty()) error = collector->accept(view);
        if (error == moved() && --attempts > 0) {
            collector.reset();
            next();
        } else if (!error.isEmpty()) {
            finish({}, error);
        } else if (collector->complete()) {
            finish(collector->snapshot(source), {});
        } else {
            if (progress) progress(collector->nextOffset(), int(collector->total()));
            next();
        }
    }
    void finish(QJsonObject snapshot, QString error)
    {
        auto reply = std::move(done);
        read = nullptr;
        if (reply) reply(std::move(snapshot), std::move(error));
    }
};
}

// Reads every page at one tip. A moving tip restarts the read, at most three times.
inline void readDisclosedReports(const QString& genesis, const QString& source, DisclosedPageRead read, DisclosedReply done,
                                 DisclosedProgress progress = {})
{
    auto run = std::make_shared<disclosed_detail::Run>();
    run->genesis = genesis;
    run->source = source;
    run->read = std::move(read);
    run->done = std::move(done);
    run->progress = std::move(progress);
    run->next();
}

// Bounded bridge packets: each one stays far below the 528 KB WebView budget.
inline QList<QJsonObject> disclosurePackets(const QJsonObject& snapshot, int generation, int maxBytes = 200 * 1024)
{
    auto meta = snapshot;
    meta.remove("rows");
    QList<QJsonArray> chunks{QJsonArray{}};
    qsizetype used = 0;
    for (const auto& value : snapshot.value("rows").toArray()) {
        auto row = value.toObject();
        row.remove("ticket_request");  // names a list on this computer: nothing for the page
        const auto size = QJsonDocument(row).toJson(QJsonDocument::Compact).size() + 1;
        if (!chunks.last().isEmpty() && used + size > maxBytes) {
            chunks.append(QJsonArray{});
            used = 0;
        }
        chunks.last().append(row);
        used += size;
    }
    QList<QJsonObject> packets;
    for (qsizetype i = 0; i < chunks.size(); ++i)
        packets.append({{"channel", "disclosures"}, {"status", "ready"}, {"generation", generation},
                        {"page", int(i)}, {"pages", int(chunks.size())}, {"meta", meta}, {"rows", chunks[i]}});
    return packets;
}

// Spreadsheet export, the newest settlement first, one row at a time: no line waits in memory and there is no maximum.
// step hears of every row and stops the file by answering false. Exact decimals stay quoted text.
inline void writeDisclosuresCsv(const QJsonObject& snapshot, QIODevice& out,
                                const std::function<bool(qsizetype done, qsizetype total)>& step = {})
{
    const auto rows = snapshot.value("rows").toArray();
    std::vector<std::pair<qint64, qsizetype>> order;
    order.reserve(rows.size());
    for (qsizetype i = 0; i < rows.size(); ++i) {
        const auto row = rows.at(i).toObject();
        order.emplace_back(row.value("settled").toInteger(row.value("registered").toInteger()), i);
    }
    std::stable_sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    const auto quote = [](QString text) { return QStringLiteral("\"") + text.replace('"', QStringLiteral("\"\"")) + '"'; };
    out.write("\"Start (inclusive)\",\"End (exclusive)\",\"Ticket number\",\"Registration block\","
              "\"Audit settlement block\",\"Audits\",\"Report root\",\"Request\"\r\n");
    qsizetype done = 0;
    for (const auto& [height, i] : order) {
        if (step && !step(done++, rows.size())) return;
        const auto row = rows.at(i).toObject();
        QStringList audits;
        for (const auto& audit : row.value("audits").toArray()) audits.append(audit.toString());
        const auto settled = row.value("settled");
        out.write((QStringList{quote(row.value("start").toString()), quote(row.value("end").toString()),
                               quote(row.value("ticket_number").toString()),
                               quote(QString::number(row.value("registered").toInteger())),
                               quote(settled.isDouble() ? QString::number(settled.toInteger()) : QString()),
                               quote(audits.join(QStringLiteral(" / "))), quote(row.value("report_root").toString()),
                               quote(row.value("request").toString())}
                       .join(',') + QStringLiteral("\r\n")).toUtf8());
    }
}

}  // namespace pgn::wallet
