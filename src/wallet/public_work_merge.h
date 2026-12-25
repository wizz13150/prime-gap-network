#pragma once

#include <QCryptographicHash>
#include <QHash>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QSet>
#include <QRegularExpression>
#include <QString>
#include <algorithm>
#include <boost/multiprecision/cpp_int.hpp>
#include "ticket_lease.h"

namespace pgn::wallet {

// What a page of the work says of its tickets, without what may change while nothing moves: hours, previews, counters.
// Two pages with the same face show the same tickets at the same stage.
inline QJsonObject publicWorkFace(const QJsonObject& state, const QJsonArray& audits)
{
    const auto keep = [](const QJsonObject& from, std::initializer_list<const char*> names) {
        QJsonObject kept;
        for (const char* name : names)
            if (const auto value = from.value(QLatin1String(name)); !value.isUndefined()) kept.insert(QLatin1String(name), value);
        return kept;
    };
    auto face = keep(state, {"genesis", "height", "bestblockhash", "active_lease_count", "ticket_page_revision"});
    QJsonArray leases, checks;
    for (const auto& value : state.value("leases").toArray())
        leases.append(keep(value.toObject(), {"request", "ticket_request", "ticket_number", "miner_script", "source", "state",
                                              "settlement_height", "report_root", "report_staged", "audited", "started"}));
    for (const auto& value : audits) {
        const auto audit = value.toObject();
        auto one = keep(audit, {"request_id", "ticket_request", "audited"});
        QJsonArray jobs;
        for (const auto& job : audit.value("jobs").toArray()) jobs.append(keep(job.toObject(), {"actor", "state", "expired"}));
        one.insert("jobs", jobs);
        checks.append(one);
    }
    face.insert("leases", leases);
    face.insert("audits", checks);
    return face;
}

// Unsettled reports exist only on the node that received them. Confirmed tickets
// come from the chain, so every node at one head lists the same confirmed rows.
// A node returns its unsettled rows first, followed by the confirmed rows.
struct PublicWorkSource
{
    struct Row { QJsonObject lease, report, audit; };

    QJsonObject view;        // First page, kept for the chain state of that node.
    QList<Row> pending;
    QList<Row> confirmed;    // Confirmed rows already received, from the first one.
    bool pendingPrefixOnly = false;
    bool changed = false;
    qint64 received = 0;
    qint64 total = 0;

    static bool unsettled(const QJsonObject& lease) { return lease.value("source") == "gateway_pending"; }

    static QList<Row> rows(const QJsonObject& view)
    {
        const auto index = [&view](const char* name) {
            QHash<QString, QJsonObject> result;
            for (const auto& value : view.value(QLatin1String(name)).toArray())
                result.insert(value.toObject().value("request_id").toString(), value.toObject());
            return result;
        };
        const auto reports = index("reports"), audits = index("audits");
        QList<Row> result;
        for (const auto& value : view.value("state").toObject().value("leases").toArray()) {
            const auto lease = value.toObject();
            const auto id = lease.value("request").toString();
            result.append({lease, reports.value(id), audits.value(id)});
        }
        return result;
    }

    // A report may replace its reservation at the same tip and the same count.
    // Compare each peer with its own first page, including later confirmed reads.
    bool sameRevision(const QJsonObject& page) const
    {
        if (changed) return false;
        if (view.isEmpty()) return true;
        const auto first = view.value("state").toObject(), next = page.value("state").toObject();
        for (const char* key : {"genesis", "height", "bestblockhash", "active_lease_count",
                                "work_order", "ticket_page_revision"})
            if (first.value(key) != next.value(key)) return false;
        return true;
    }

    // Returns true while the following page may still hold unsettled rows.
    bool append(const QJsonObject& page, bool newestOnly = false)
    {
        if (!sameRevision(page)) {
            changed = true;
            return false;
        }
        if (view.isEmpty()) view = page;
        total = page.value("state").toObject().value("active_lease_count").toInteger(-1);
        const auto received_rows = rows(page);
        for (const auto& row : received_rows) (unsettled(row.lease) ? pending : confirmed).append(row);
        received += received_rows.size();
        const bool more = confirmed.isEmpty() && !received_rows.isEmpty() && received < total;
        pendingPrefixOnly = newestOnly && more;
        return more && !newestOnly;
    }

    qint64 confirmedTotal() const { return std::max<qint64>(0, total - pending.size()); }

    // Only the node that issued a ticket knows its dates, even once it is confirmed.
    static bool dated(const Row& row) { return row.lease.value("issued_time").toInteger() > 0; }

    // Keep progress selection independent of the hour signed by the
    // issuer. Copy only a complete pair on this same verified member.
    static void keepMemberHour(Row& target, const Row& source)
    {
        const auto& from = source.lease;
        auto& to = target.lease;
        if (to.contains("issued_time") || to.contains("deadline_time") ||
            !to.value("ticket_in_block").toBool() || !from.value("ticket_in_block").toBool() ||
            from.value("issued_time_source") != "issuer_wall" || from.value("deadline_clock") != "issuer_time" ||
            from.value("compute_deadline_source") != "issuer_hour") return;
        const auto issued = from.value("issued_time").toInteger();
        const auto hour = from.value("deadline_time").toInteger();
        if (issued <= 0 || hour <= issued || hour - issued != reservedSeconds(issued)) return;
        for (const char* name : {"request", "miner_script", "report_root", "start", "end"}) {
            const QLatin1String key(name);
            if (from.value(key).toString().isEmpty() || from.value(key) != to.value(key)) return;
        }
        for (const char* name : {"issued_time", "issued_time_source", "deadline_time", "deadline_clock",
                                 "compute_deadline_source"}) {
            const QLatin1String key(name);
            to.insert(key, from.value(key));
        }
    }

    static void addDates(QList<Row>& rows, const QList<Row>& known)
    {
        QHash<QString, QJsonObject> leases;
        for (const auto& row : known)
            if (!unsettled(row.lease) && dated(row)) leases.insert(row.lease.value("request").toString(), row.lease);
        for (auto& row : rows) {
            const auto lease = leases.value(row.lease.value("request").toString());
            if (dated(row) || lease.isEmpty()) continue;
            const auto same = [&](const char* name) { return lease.value(QLatin1String(name)) == row.lease.value(QLatin1String(name)); };
            if (!same("start") || !same("end") || !same("report_root")) continue;
            for (const char* name : {"issued_time", "issued_time_source", "deadline_time", "deadline_clock",
                                     "compute_deadline_source", "reported_time", "report_deadline_time"}) {
                const QLatin1String key(name);
                if (lease.contains(key) && !row.lease.contains(key)) row.lease.insert(key, lease.value(key));
            }
        }
    }
};

class PublicWorkMerge
{
public:
    // The first source supplies the confirmed rows and the chain state.
    explicit PublicWorkMerge(const QList<PublicWorkSource>& sources) : m_base(sources.first())
    {
        // Only a node that issues tickets lists the next unissued ones: take them from the first that does.
        for (const auto& source : sources) {
            const auto next = source.view.value("state").toObject().value("next_unissued_tickets");
            if (next.isArray()) { m_unissued = next; break; }
        }
        // My tickets reads multiple independently merged windows. Bind them to
        // all contributing revisions in tie-breaking order, not to the first node.
        // Old peers have no revision. Their ordered live IDs are already in memory.
        if (std::any_of(sources.cbegin(), sources.cend(), [](const auto& source) {
            return source.view.value("state").toObject().contains("ticket_page_revision");
        })) {
            QCryptographicHash hash(QCryptographicHash::Sha256);
            for (const auto& source : sources) {
                const auto revision = source.view.value("state").toObject().value("ticket_page_revision");
                QJsonArray identity{revision, source.total};
                if (revision.isUndefined()) {
                    for (const auto& row : source.pending)
                        identity.append(QJsonArray{row.lease.value("request"), row.lease.value("miner_script"),
                                                   row.lease.value("report_root")});
                }
                hash.addData(QJsonDocument(identity).toJson(QJsonDocument::Compact));
            }
            m_revision = QString::fromLatin1(hash.result().toHex());
        }
        // The total of a union cannot be smaller than its largest source.
        // Overlap beyond the first window is unknown until explicit navigation.
        for (const auto& source : sources) {
            m_partial |= source.pendingPrefixOnly;
            m_minimum = std::max(m_minimum, source.total);
        }
        QSet<QString> settled;
        for (const auto& source : sources)
            for (const auto& row : source.confirmed) settled.insert(row.lease.value("request").toString());
        // Older peers can still show the same signed reservation under the physical ID.
        QMultiHash<QString,QJsonObject> submitted;
        for (const auto& source : sources)
            for (const auto& row : source.pending) {
                const auto& lease = row.lease;
                const auto ticket = lease.value("ticket_request").toString();
                if (ticket.isEmpty() || !lease.value("report_staged").toBool() ||
                    lease.value("request") != row.report.value("request_id") ||
                    lease.value("miner_script") != row.report.value("miner_script") ||
                    lease.value("report_root") != row.report.value("report_root") ||
                    lease.value("report_root").toString().isEmpty()) continue;
                submitted.insert(ticket, lease);
            }
        QHash<QString, qsizetype> known;
        for (const auto& source : sources) {
            for (const auto& row : source.pending) {
                const auto id = row.lease.value("request").toString();
                if (settled.contains(id)) continue;
                if (row.lease.value("state") == "assigned" && !row.lease.contains("report_root") &&
                    submitted.contains(id)) {
                    const auto choices = submitted.values(id);
                    if (std::any_of(choices.cbegin(), choices.cend(), [&](const auto& candidate) {
                        return sameReservation(row.lease, candidate);
                    })) continue;
                }
                const auto previous = known.constFind(id);
                if (previous == known.constEnd()) {
                    known.insert(id, m_pending.size());
                    m_pending.append(row);
                } else {
                    auto& best = m_pending[*previous];
                    const auto card = best.lease.contains("worker") ? best.lease.value("worker") : row.lease.value("worker");
                    if (progress(row) > progress(best)) {
                        auto next = row;
                        PublicWorkSource::keepMemberHour(next, best);
                        best = next;
                    } else {
                        PublicWorkSource::keepMemberHour(best, row);
                    }
                    // An older node does not name the card of an open ticket: the one that does tells it.
                    if (card.isDouble()) best.lease.insert("worker", card);
                }
            }
        }
        // One list, the newest ticket first whatever its colour, as every node orders its own (Alex, 17 Dec 2026).
        // A report without a known issue hour stands at the hour it was received.
        const auto hour = [](const auto& row) {
            const auto issued = row.lease.value("issued_time").toInteger();
            return issued > 0 ? issued : row.lease.value("reported_time").toInteger();
        };
        std::stable_sort(m_pending.begin(), m_pending.end(),
                         [&](const auto& a, const auto& b) { return hour(a) > hour(b); });
    }

    bool partial() const { return m_partial; }
    struct Span { qint64 offset; qint64 count; };

    // Confirmed rows needed by a page, counted from the first confirmed row.
    Span confirmedSpan(int offset, int limit) const
    {
        const qint64 live = std::clamp<qint64>(m_pending.size() - offset, 0, limit);
        const qint64 start = std::max<qint64>(0, offset - m_pending.size());
        return {start, std::clamp<qint64>(m_base.confirmedTotal() - start, 0, limit - live)};
    }

    bool holds(const Span& span) const { return span.count == 0 || span.offset + span.count <= m_base.confirmed.size(); }
    qint64 sourceOffset(const Span& span) const { return m_base.pending.size() + span.offset; }
    QList<PublicWorkSource::Row> held(const Span& span) const { return m_base.confirmed.mid(span.offset, span.count); }

    // Every ticket read, with its audits: the list of a view that shows them all at once. No report goes with them.
    QJsonObject everything() const
    {
        QJsonArray leases, audits;
        QSet<QString> shown;
        const auto show = [&](const PublicWorkSource::Row& row) {
            const auto id = row.lease.value("request").toString();
            if (shown.contains(id)) return;
            shown.insert(id);
            leases.append(row.lease);
            if (!row.audit.isEmpty()) audits.append(row.audit);
        };
        for (const auto& row : m_pending) show(row);
        for (const auto& row : m_base.confirmed) show(row);
        auto state = m_base.view.value("state").toObject();
        state.insert("leases", leases);
        state.insert("audits", audits);
        state.insert("lease_offset", 0);
        if (!m_revision.isEmpty()) state.insert("ticket_page_revision", m_revision);
        if (m_partial) state.remove("active_lease_count");
        else state.insert("active_lease_count", m_base.confirmedTotal() + m_pending.size());
        return state;
    }

    QJsonObject page(int offset, int limit, const QList<PublicWorkSource::Row>& confirmed) const
    {
        QJsonArray leases, reports, audits;
        QSet<QString> shown;
        const auto show = [&](const PublicWorkSource::Row& row) {
            const auto id = row.lease.value("request").toString();
            if (leases.size() >= limit || shown.contains(id)) return;
            shown.insert(id);
            leases.append(row.lease);
            if (!row.report.isEmpty()) reports.append(row.report);
            if (!row.audit.isEmpty()) audits.append(row.audit);
        };
        for (const auto& row : m_pending.mid(offset, limit)) show(row);
        for (const auto& row : confirmed)
            if (!PublicWorkSource::unsettled(row.lease)) show(row);
        auto view = m_base.view;
        auto state = view.value("state").toObject();
        state.insert("leases", leases);
        state.insert("lease_offset", offset);
        if (!m_revision.isEmpty()) state.insert("ticket_page_revision", m_revision);
        if (m_partial) {
            state.remove("active_lease_count");
            state.insert("ticket_count_minimum", std::max<qint64>(m_minimum, m_pending.size()));
        } else {
            state.insert("active_lease_count", m_base.confirmedTotal() + m_pending.size());
        }
        if (m_unissued.isArray()) state.insert("next_unissued_tickets", m_unissued);
        view.insert("state", state);
        view.insert("reports", reports);
        view.insert("audits", audits);
        view.insert("offset", offset);
        view.insert("limit", limit);
        // Several individually valid pages can exceed the budget together.
        // Drop only the optional indications and let normal validation run.
        qsizetype previewBytes = 0;
        for (const auto& value : reports) {
            const auto row = value.toObject();
            if (row.contains("rosette_preview"))
                previewBytes += QJsonDocument(QJsonObject{{"rosette_preview", row.value("rosette_preview")}})
                                    .toJson(QJsonDocument::Compact).size();
        }
        if (previewBytes > 65536 || (previewBytes && QJsonDocument(view).toJson(QJsonDocument::Compact).size() > 524288)) {
            QJsonArray plain;
            for (const auto& value : reports) {
                auto row = value.toObject();
                row.remove("rosette_preview");
                plain.append(row);
            }
            view.insert("reports", plain);
        }
        return view;
    }

private:
    static bool sameReservation(const QJsonObject& a, const QJsonObject& b)
    {
        const auto start = a.value("issued_time").toInteger(), end = a.value("deadline_time").toInteger();
        if (start <= 0 || end <= start || end - start != reservedSeconds(start) ||
            b.value("issued_time").toInteger() != start || b.value("deadline_time").toInteger() != end)
            return false;
        for (const char* name : {"miner_script","start","end"}) {
            const QLatin1String key(name);
            if (a.value(key).toString().isEmpty() || a.value(key) != b.value(key)) return false;
        }
        return true;
    }

    static int progress(const PublicWorkSource::Row& row)
    {
        if (row.audit.value("audited").toBool()) return 1000;
        // A confirmed placement with no jobs yet outranks a submission at another node.
        if (row.lease.value("report_staged").toBool() && !row.lease.value("ticket_in_block").toBool())
            return -1;
        int result = 0;
        for (const auto& value : row.audit.value("jobs").toArray()) {
            const auto state = value.toObject().value("state");
            result += state == "passed" || state == "committed" ? 10 : 1;
        }
        return result;
    }

    QString m_revision;
    bool m_partial = false;
    qint64 m_minimum = 0;
    PublicWorkSource m_base;
    QList<PublicWorkSource::Row> m_pending;
    QJsonValue m_unissued;
};

// Each node counts only the reports it received. The network total adds them up.
inline QJsonObject sumAuditBacklogs(const QList<QJsonObject>& nodes)
{
    const auto count = [](const QJsonObject& node, const char* name) { return node.value(QLatin1String(name)).toInteger(-1); };
    static const QRegularExpression decimal(QStringLiteral("^(0|[1-9][0-9]{0,36})$"));
    QJsonObject total, search;
    boost::multiprecision::cpp_int positions = 0;
    for (const auto& node : nodes) {
        const auto checked = count(node, "checked"), unsettled = count(node, "unsettled"), pending = count(node, "pending_audits");
        if (node.value("scope") != "gateway_signed_reports" || node.value("complete") != true ||
                unsettled < 0 || checked < unsettled || pending != 2 * unsettled)
            continue;
        if (total.isEmpty()) total = {{"scope", "gateway_signed_reports"}, {"complete", true}};
        for (const char* name : {"checked", "unsettled", "pending_audits", "available_audits", "occupied_audits"})
            if (const auto value = count(node, name); value >= 0)
                total.insert(QLatin1String(name), total.value(QLatin1String(name)).toInteger() + value);
        const auto recent = node.value("gateway_recent_search").toObject();
        const auto found = recent.value("reported_positions").toString();
        if (recent.value("scope") != "gateway_signed_search_reports" || !decimal.match(found).hasMatch()) continue;
        positions += boost::multiprecision::cpp_int(found.toStdString());
        if (search.isEmpty()) { search = recent; continue; }
        search.insert("reports", count(search, "reports") + count(recent, "reports"));
        // A miner may report to several nodes, so the same one is never counted twice.
        search.insert("reporting_miners", std::max(count(search, "reporting_miners"), count(recent, "reporting_miners")));
        search.insert("coverage_seconds", std::max(count(search, "coverage_seconds"), count(recent, "coverage_seconds")));
    }
    if (!search.isEmpty()) {
        search.insert("reported_positions", QString::fromStdString(positions.str()));
        total.insert("gateway_recent_search", search);
    }
    return total;
}

} // namespace pgn::wallet
