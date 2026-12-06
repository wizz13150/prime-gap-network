#include "diagnostics/report.h"
#include "diagnostics/miner_inventory.h"
#include "diagnostics/redaction.h"
#include "diagnostics/summary.h"
#include "diagnostics/system_inventory.h"

#include <QDateTime>
#include <QJsonDocument>

namespace pgn::diagnostics {

QString reportReadme()
{
    return QStringLiteral(
        "PGN Horizon diagnostic\r\n"
        "\r\n"
        "Start with SUMMARY.txt. This file was created on this computer because someone pressed \"Save ZIP\" in\r\n"
        "Horizon. Horizon does not send it anywhere.\r\n"
        "\r\n"
        "WHAT IS INSIDE\r\n"
        "  SUMMARY.txt       What looks wrong, the current state and the last events.\r\n"
        "  history.jsonl     The last two days at most (5 MB): mining turned on or off and by what, the mining program\r\n"
        "                    starting and stopping, tickets and audits worked on, GPU idle or busy, speed, chain\r\n"
        "                    height, state of the nodes and of PGN Core, sleep, clock changes, crashes.\r\n"
        "  status.json       Windows version, processor, graphics cards and drivers, memory, free disk space, running\r\n"
        "                    PGN programs, versions and fingerprints of the installed programs, graphics driver\r\n"
        "                    and PGN crash reports from the Windows event log (two days), a fresh test of each\r\n"
        "                    configured node, this miner's unfinished reports, the saved history of updates.\r\n"
        "  diagnostics.json  The samples recorded in the Diagnostics page (or samples.json).\r\n"
        "  logs/             The end of the logs of the mining program and of PGN Core.\r\n"
        "\r\n"
        "Every two minutes (every thirty seconds when mining is ON but the GPU is idle) Horizon asks each configured node\r\n"
        "for its public status. When saving this file it also asks for the public list of tickets.\r\n"
        "\r\n"
        "WHAT IS NEVER INSIDE\r\n"
        "  Wallet files, private keys, recovery phrases, passwords, cookies, access tokens, protected Windows data,\r\n"
        "  audit answers and their secret numbers, gap tables, chat messages, wallet lines of the Core log.\r\n"
        "\r\n"
        "WHAT IS HIDDEN\r\n"
        "  The Windows account name, the name of the computer, e-mail addresses and IP addresses are replaced by\r\n"
        "  words such as <user>, <name> and <ip-1>. Long identifiers are cut. The public mining address is cut to its\r\n"
        "  first and last characters so that the report can be matched with the network.\r\n"
        "  The names of the configured public nodes are kept.\r\n"
        "\r\n"
        "The cleaning of the logs is automatic. They are plain text: you can read them before sending this file.\r\n");
}

QByteArray buildReport(const ReportInput& input, FlightRecorder& recorder)
{
    const auto& redactor = sharedRedactor();
    const auto history = recorder.history();
    const auto samples = input.capture.value("samples").toArray();
    const auto json = [](const QJsonObject& value) { return QJsonDocument(value).toJson(QJsonDocument::Indented); };

    QJsonObject status = input.parts;
    status.insert("schema", "PGN_DIAGNOSTIC_REPORT_V1");
    status.insert("generated", QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
    if (!input.role.isEmpty()) status.insert("role", input.role);
    if (!input.minerAddress.isEmpty()) status.insert("miner_address", input.minerAddress);
    if (!status.contains("sample")) status.insert("sample", samples.isEmpty() ? QJsonValue(QJsonObject{}) : samples.last());
    status.insert("context", input.capture.value("context"));
    status.insert("observer", input.observer);
    status.insert("nodes", input.nodes);
    status.insert("miner", input.miner);
    status.insert("system", systemInventory());
    status.insert("disks", diskInventory(input.disks));
    status.insert("processes", processInventory());
    status.insert("programs", fileInventory(input.programs));
    status.insert("incidents", systemIncidents(48));
    auto recording = recorder.status();
    recording.insert("events", qint64(history.events.size()));
    recording.insert("bytes", history.bytesOnDisk);
    recording.insert("unreadable_lines", history.unreadableLines);
    status.insert("recorder", recording);
    if (!input.engineError.isEmpty()) status.insert("samples_error", input.engineError);
    status = redactor.object(status);

    QByteArray lines;
    for (const auto& event : history.events) lines += QJsonDocument(event.toObject()).toJson(QJsonDocument::Compact) + '\n';

    QList<ZipEntry> entries{{"SUMMARY.txt", summaryText(status, history.events).toUtf8()}, {"README.txt", reportReadme().toUtf8()},
                            {"status.json", json(status)}, {"history.jsonl", lines}};
    const auto engine = readZipArchive(input.engineArchive);
    for (const auto& entry : engine) {
        const auto name = entry.name.startsWith("README", Qt::CaseInsensitive) ? "samples-" + entry.name : entry.name;
        // The exporter checked its own fields; names of people are ours to hide.
        const auto document = QJsonDocument::fromJson(entry.data);
        entries.append({name, document.isObject() ? json(redactor.identities(document.object()).toObject())
                                                  : redactor.text(QString::fromUtf8(entry.data)).toUtf8()});
    }
    if (engine.isEmpty()) entries.append({"samples.json", json(redactor.object(input.capture))});
    for (auto log = input.logs.begin(); log != input.logs.end(); ++log) {
        const auto tail = logTail(log.value(), 192 * 1024, log.key().startsWith("core"));
        if (!tail.isEmpty()) entries.append({"logs/" + log.key(), tail});
    }
    return zipArchive(entries);
}

} // namespace pgn::diagnostics
