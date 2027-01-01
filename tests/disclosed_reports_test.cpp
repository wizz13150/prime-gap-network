#include "wallet/disclosed_reports.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QJsonDocument>

#include <deque>
#include <iostream>
#include <stdexcept>

using namespace pgn::wallet;

namespace {
const QString genesis(64, 'a');

void require(bool ok, const char* why)
{
    if (!ok) throw std::runtime_error(why);
}

QString hex(int n, char fill)
{
    auto text = QString::number(n, 16);
    return QString(64 - text.size(), fill) + text;
}

// A Gold chain lists audited reports, newest settlement first.
struct Chain {
    QString tip = hex(1, 'b');
    qint64 height = 163;
    int rows = 103;
    int pending = 0;
    int waiting = 0;

    QJsonObject page(int offset) const
    {
        QJsonArray leases, reports, audits;
        const int total = pending + waiting + rows;
        for (int i = offset; i < std::min(total, offset + 100); ++i) {
            const auto id = hex(i + 1, '0');  // Zero padding keeps ids unique (a 'c' fill would make 0xc and 0xcc equal).
            const qint64 start = 1000000 + qint64((i * 37) % total) * 1000;
            QJsonObject lease{{"request", id}, {"start", QString::number(start)}, {"end", QString::number(start + 1000)},
                              {"ticket_number", QString::number((start - 1000000) / 1000 + 1)}, {"miner_script", "0014abcd"}};
            if (i < pending) {
                lease.insert("source", "gateway_pending");
                leases.append(lease);
                reports.append(QJsonObject{{"request_id", id}, {"report_root", hex(i + 1, 'd')}, {"source", "gateway_pending"},
                                           {"scientific_accepted", false}});
                continue;
            }
            const bool audited = i >= pending + waiting;
            const qint64 settled = 150 - i % 40;
            if (audited) {
                lease.insert("state", "audits_passed");
                lease.insert("settlement_height", settled);
            }
            leases.append(lease);
            QJsonObject report{{"request_id", id}, {"report_root", hex(i + 1, 'd')}, {"block", hex(i + 1, 'e')},
                               {"height", audited ? settled : qint64(100)}};
            if (audited) {
                // As the node says it: the receipt settles with the audits, the deposit came some blocks before. Older rows
                // have no deposit, and their commitment is the registration.
                report.insert("commitment_height", i % 4 ? settled : settled - i % 7);
                if (i % 4) report.insert("deposit_height", settled - i % 7);
                else if (i % 8) report.insert("deposit_height", QJsonValue());
            }
            if (i % 5) report.insert("ticket_request", hex(i + 1, 'a'));  // no Gold: audited under a request of its own
            reports.append(report);
            audits.append(QJsonObject{{"request_id", id}, {"audited", audited},
                                      {"jobs", QJsonArray{QJsonObject{{"slot", 0}, {"state", audited ? "passed" : "committed"}},
                                                          QJsonObject{{"slot", 1}, {"state", audited ? "passed" : "assigned"}}}}});
        }
        QJsonObject state{{"genesis", genesis}, {"bestblockhash", tip}, {"height", height}, {"leases", leases},
                          {"active_lease_count", total}, {"range_origin", "1000000"}, {"range_limit", "9000000"},
                          {"ticket_width", "1000"}};
        return {{"schema", "PGN_WORK_VIEW_V1"}, {"kind", "tickets"}, {"offset", offset}, {"limit", 100},
                {"state", state}, {"reports", reports}, {"audits", audits}};
    }
};

QJsonObject collect(const Chain& chain, QString* error = nullptr)
{
    QJsonObject result;
    QString failure = QStringLiteral("no reply");
    readDisclosedReports(genesis, "full_node", [&chain](int offset, DisclosedPageReply reply) { reply(chain.page(offset), {}); },
                         [&](QJsonObject snapshot, QString why) { result = snapshot; failure = why; });
    if (error) *error = failure;
    return result;
}
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    try {
        // Two pages at one tip: every audited report, in number-line order.
        Chain chain;
        QString error;
        auto snapshot = collect(chain, &error);
        require(error.isEmpty(), "A coherent two-page chain was refused");
        require(snapshot.value("schema") == "PGN_NUMBER_LENS_DISCLOSURES_V1", "Wrong snapshot schema");
        require(snapshot.value("disclosed").toInt() == 103 && snapshot.value("rows").toArray().size() == 103, "Rows were lost across pages");
        require(snapshot.value("height").toInt() == 163 && snapshot.value("bestblockhash") == chain.tip, "Snapshot anchor lost");
        require(snapshot.value("ticket_width") == "1000" && snapshot.value("range_origin") == "1000000", "Domain lost");
        const auto rows = snapshot.value("rows").toArray();
        // A delay runs from the block that received the report, not from the receipt written when the audits settle.
        QHash<QString, qint64> delays;
        for (const auto& value : rows)
            delays.insert(value.toObject().value("request").toString(),
                          value.toObject().value("settled").toInteger() - value.toObject().value("registered").toInteger());
        for (int i = 0; i < 400; ++i)
            if (const auto id = hex(i + 1, '0'); delays.contains(id)) require(delays.value(id) == i % 7, "The delay of a report is not the one of its deposit");
        for (qsizetype i = 1; i < rows.size(); ++i)
            require(disclosed_detail::less(rows[i - 1].toObject().value("start").toString(), rows[i].toObject().value("start").toString()),
                    "Rows are not in number-line order");
        const auto first = rows[0].toObject();
        require(first.value("registered").toInteger() <= first.value("settled").toInteger(), "Registration after settlement");
        require(first.value("audits").toArray() == QJsonArray({"passed", "passed"}), "Audit statements lost");
        require(first.value("owner") == "0014abcd" && first.contains("report_root") && first.contains("ticket_number"), "Row identity lost");

        // The list of a ticket is kept under the ticket's own request, which the page of the Lens does not need.
        int renamed = 0;
        for (const auto& value : rows) {
            const auto row = value.toObject();
            if (!row.contains("ticket_request")) continue;
            ++renamed;
            require(row.value("ticket_request").toString().startsWith("aaaa") && row.value("ticket_request") != row.value("request"), "Ticket request lost");
        }
        require(renamed > 0 && renamed < rows.size(), "The request of a ticket is not told apart from the one of its audit");
        for (const auto& packet : disclosurePackets(snapshot, 1))
            for (const auto& value : packet.value("rows").toArray()) require(!value.toObject().contains("ticket_request"), "The page gets a request it has no use for");

        // Unsettled gateway rows and reports still under audit are never shown as disclosed.
        Chain mixed;
        mixed.pending = 4;
        mixed.waiting = 6;
        mixed.rows = 95;
        snapshot = collect(mixed, &error);
        require(error.isEmpty(), "Pending rows broke the read");
        require(snapshot.value("disclosed").toInt() == 95 && snapshot.value("waiting").toInt() == 6 &&
                    snapshot.value("listed").toInt() == 105,
                "Pending or waiting reports were counted as disclosed");

        // A new block between two pages restarts the read at the new tip.
        int reads = 0;
        Chain moving;
        QJsonObject moved;
        readDisclosedReports(genesis, "full_node",
            [&](int offset, DisclosedPageReply reply) {
                if (++reads == 2) { moving.tip = hex(2, 'b'); moving.height = 164; }
                reply(moving.page(offset), {});
            },
            [&](QJsonObject value, QString why) { moved = value; error = why; });
        require(error.isEmpty() && moved.value("height").toInt() == 164 && moved.value("disclosed").toInt() == 103,
                "A moving tip was not restarted cleanly");

        // A tip that never settles gives up with a clear message.
        reads = 0;
        readDisclosedReports(genesis, "full_node",
            [&](int offset, DisclosedPageReply reply) {
                Chain restless;
                restless.tip = hex(++reads, 'b');
                reply(restless.page(offset), {});
            },
            [&](QJsonObject, QString why) { error = why; });
        require(error == "The chain moved during the read", "An unsettled tip was accepted");

        // Transport errors are passed through unchanged.
        readDisclosedReports(genesis, "light_gateway", [](int, DisclosedPageReply reply) { reply({}, "Gateway unreachable"); },
                             [&](QJsonObject, QString why) { error = why; });
        require(error == "Gateway unreachable", "Transport error was hidden");

        // Another chain, impossible heights and broken intervals are refused.
        {
            DisclosedReportCollector other(QString(64, 'f'));
            require(!other.accept(chain.page(0)).isEmpty(), "Another chain was accepted");
            auto bad = chain.page(0);
            auto state = bad["state"].toObject();
            auto leases = state["leases"].toArray();
            auto lease = leases[0].toObject();
            lease["settlement_height"] = 999;
            leases[0] = lease;
            state["leases"] = leases;
            bad["state"] = state;
            DisclosedReportCollector future(genesis);
            require(!future.accept(bad).isEmpty(), "A settlement above the tip was accepted");
            lease["settlement_height"] = 150;
            lease["end"] = lease["start"];
            leases[0] = lease;
            state["leases"] = leases;
            bad["state"] = state;
            DisclosedReportCollector empty(genesis);
            require(!empty.accept(bad).isEmpty(), "An empty interval was accepted");
            DisclosedReportCollector skipped(genesis);
            require(!skipped.accept(chain.page(100)).isEmpty(), "A page out of order was accepted");
        }

        // The page stops early with a short page that claims more rows.
        {
            auto shortPage = chain.page(0);
            auto state = shortPage["state"].toObject();
            auto leases = state["leases"].toArray();
            while (leases.size() > 50) leases.removeLast();
            state["leases"] = leases;
            shortPage["state"] = state;
            DisclosedReportCollector truncated(genesis);
            require(!truncated.accept(shortPage).isEmpty(), "A short page was taken as complete");
        }

        // Bridge packets stay bounded and carry every row exactly once.
        Chain large;
        large.rows = 1200;
        snapshot = collect(large, &error);
        require(error.isEmpty() && snapshot.value("disclosed").toInt() == 1200, "Large chain refused");
        const auto packets = disclosurePackets(snapshot, 7, 40 * 1024);
        require(packets.size() > 3, "Rows were not split into pages");
        QJsonArray joined;
        for (const auto& packet : packets) {
            require(QJsonDocument(packet).toJson(QJsonDocument::Compact).size() < 48 * 1024, "A packet exceeded its budget");
            require(packet.value("channel") == "disclosures" && packet.value("generation").toInt() == 7 &&
                        packet.value("pages").toInt() == packets.size() && !packet.value("meta").toObject().contains("rows"),
                    "Packet identity is wrong");
            for (const auto& row : packet.value("rows").toArray()) joined.append(row);
        }
        QJsonArray told;  // the page gets each row without the request of its ticket
        for (const auto& value : snapshot.value("rows").toArray()) {
            auto row = value.toObject();
            row.remove("ticket_request");
            told.append(row);
        }
        require(joined == told, "Packets lost or reordered rows");
        // The list and the export have no maximum: 45,000 tickets is past where they used to stop.
        const auto months = collect(Chain{.rows = 45000}, &error);
        require(error.isEmpty() && months.value("disclosed").toInt() == 45000 && months.value("rows").toArray().size() == 45000,
                "A chain of 45,000 tickets was cut");
        const auto none = disclosurePackets(collect(Chain{.rows = 0}), 1);
        require(none.size() == 1 && none[0].value("rows").toArray().isEmpty(), "An empty chain gave no packet");

        // CSV keeps exact decimals as quoted text.
        QBuffer file;
        require(file.open(QIODevice::WriteOnly), "No buffer");
        writeDisclosuresCsv(collect(chain), file);
        const auto csv = QString::fromUtf8(file.data());
        require(csv.startsWith("\"Start (inclusive)\"") && csv.count("\r\n") == 104, "CSV shape is wrong");
        require(csv.contains("\"passed / passed\""), "CSV audits lost");
    } catch (const std::exception& failure) {
        std::cerr << "FAIL disclosed reports: " << failure.what() << "\n";
        return 1;
    }
    std::cout << "PASS disclosed reports: one tip across pages, restart on a new block, pending and waiting excluded, "
                 "impossible rows refused, bounded bridge packets, exact CSV\n";
    return 0;
}
