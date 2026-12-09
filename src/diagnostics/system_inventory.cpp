#include "diagnostics/system_inventory.h"
#include "diagnostics/clock_watch.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSettings>
#include <QStorageInfo>
#include <QSysInfo>
#include <QThread>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <psapi.h>
#include <tlhelp32.h>
#include <winevt.h>
#endif

namespace pgn::diagnostics {
namespace {

#ifdef Q_OS_WIN
qint64 memoryOf(HANDLE process)
{
    PROCESS_MEMORY_COUNTERS counters{};
    counters.cb = sizeof(counters);
    return GetProcessMemoryInfo(process, &counters, sizeof(counters)) ? qint64(counters.WorkingSetSize) : 0;
}

QString registryText(const QSettings& settings, const QString& key)
{
    return settings.value(key).toString().simplified().left(120);
}

QString eventXml(EVT_HANDLE event)
{
    DWORD used = 0, properties = 0;
    EvtRender(nullptr, event, EvtRenderEventXml, 0, nullptr, &used, &properties);
    if (!used || used > 256 * 1024) return {};
    QByteArray buffer(used, 0);
    if (!EvtRender(nullptr, event, EvtRenderEventXml, used, buffer.data(), &used, &properties)) return {};
    return QString::fromWCharArray(reinterpret_cast<const wchar_t*>(buffer.constData()));
}

void readIncidents(const wchar_t* channel, const QString& query, bool onlyPgn, QJsonArray& result)
{
    const auto handle = EvtQuery(nullptr, channel, reinterpret_cast<const wchar_t*>(query.utf16()),
                                 EvtQueryChannelPath | EvtQueryReverseDirection);
    if (!handle) return;
    static const QRegularExpression time("TimeCreated SystemTime=['\"]([^'\"]+)"), provider("Provider Name=['\"]([^'\"]+)"),
        identifier("<EventID[^>]*>(\\d+)<"), data("<Data[^>]*>([^<]{1,200})</Data>");
    for (int read = 0; read < 200 && result.size() < 30; ++read) {
        EVT_HANDLE event = nullptr;
        DWORD count = 0;
        if (!EvtNext(handle, 1, &event, 1000, 0, &count)) break;
        const auto xml = eventXml(event);
        EvtClose(event);
        QStringList details;
        for (auto matches = data.globalMatch(xml); matches.hasNext() && details.size() < 8;)
            details.append(matches.next().captured(1).simplified());
        // The first detail is the program that failed.
        if (onlyPgn && !pgnProgram(details.value(0))) continue;
        result.append(QJsonObject{{"utc", time.match(xml).captured(1).left(19) + "Z"}, {"source", provider.match(xml).captured(1)},
                                  {"id", identifier.match(xml).captured(1).toInt()}, {"detail", details.join(" | ").left(400)}});
    }
    EvtClose(handle);
}
#endif

} // namespace

bool pgnProgram(const QString& fileName)
{
    static const QRegularExpression known(
        "\\A(?:pgn-(?:horizon|core|light-worker|light-key-provider|light-payment-signer|paired-transport|gold-gateway|continuous-gpu|"
        "native-gap-evidence|gap-evidence|count-proof|vanity-session|psp-tail-producer)|"
        "horizon-(?:engine-host|updater|cpu-controller|cpu-inventory|cpu-shared68-worker)|"
        "prime-gap-worker-sm\\d+-k\\d+|riecoind)(?:\\.exe)?\\z", QRegularExpression::CaseInsensitiveOption);
    return known.match(fileName.trimmed()).hasMatch();
}

qint64 ownMemoryBytes()
{
#ifdef Q_OS_WIN
    return memoryOf(GetCurrentProcess());
#else
    QFile file("/proc/self/statm");
    if (!file.open(QIODevice::ReadOnly)) return 0;
    return file.readAll().split(' ').value(1).toLongLong() * 4096;
#endif
}

QJsonObject systemInventory()
{
    const auto clocks = readClocks();
    const auto now = QDateTime::currentDateTime();
    QJsonObject result{{"system", QSysInfo::prettyProductName()}, {"kernel", QSysInfo::kernelVersion()},
                       {"architecture", QSysInfo::currentCpuArchitecture()}, {"processors", QThread::idealThreadCount()},
                       {"utc", now.toUTC().toString(Qt::ISODate)}, {"utc_offset_min", now.offsetFromUtc() / 60},
                       {"started_hours_ago", double(clocks.elapsedMs / 360000) / 10}, {"qt", QString::fromLatin1(qVersion())}};
#ifdef Q_OS_WIN
    const QSettings processor("HKEY_LOCAL_MACHINE\\HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", QSettings::NativeFormat);
    result.insert("processor", registryText(processor, "ProcessorNameString"));
    QJsonArray displays;
    for (int index = 0; index < 8; ++index) {
        const QSettings adapter(QStringLiteral("HKEY_LOCAL_MACHINE\\SYSTEM\\CurrentControlSet\\Control\\Class\\"
                                               "{4d36e968-e325-11ce-bfc1-08002be10318}\\%1").arg(index, 4, 10, QChar('0')),
                                QSettings::NativeFormat);
        const auto name = registryText(adapter, "DriverDesc");
        if (name.isEmpty()) continue;
        displays.append(QJsonObject{{"name", name}, {"driver_version", registryText(adapter, "DriverVersion")},
                                    {"driver_date", registryText(adapter, "DriverDate")}});
    }
    result.insert("displays", displays);
    MEMORYSTATUSEX memory{};
    memory.dwLength = sizeof(memory);
    if (GlobalMemoryStatusEx(&memory))
        result.insert("memory", QJsonObject{{"total_mb", qint64(memory.ullTotalPhys / 1048576)},
            {"free_mb", qint64(memory.ullAvailPhys / 1048576)}, {"commit_free_mb", qint64(memory.ullAvailPageFile / 1048576)}});
    SYSTEM_POWER_STATUS power{};
    if (GetSystemPowerStatus(&power)) {
        result.insert("on_mains", power.ACLineStatus != 0);
        result.insert("power_saver", power.SystemStatusFlag != 0);
    }
#endif
    return result;
}

QJsonArray diskInventory(const QMap<QString, QString>& folders)
{
    QJsonArray result;
    for (auto folder = folders.begin(); folder != folders.end(); ++folder) {
        // A folder that does not exist yet still belongs to a disk.
        QString path = folder.value();
        while (!path.isEmpty() && !QFileInfo::exists(path) && QFileInfo(path).path() != path) path = QFileInfo(path).path();
        const QStorageInfo disk(path);
        if (!disk.isValid()) continue;
        result.append(QJsonObject{{"used_by", folder.key()}, {"free_gb", double(disk.bytesAvailable() / 10000000) / 100},
                                  {"total_gb", double(disk.bytesTotal() / 10000000) / 100},
                                  {"format", QString::fromLatin1(disk.fileSystemType())}});
    }
    return result;
}

QJsonArray processInventory()
{
    QJsonArray result;
#ifdef Q_OS_WIN
    const auto snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return result;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    for (BOOL more = Process32FirstW(snapshot, &entry); more && result.size() < 40; more = Process32NextW(snapshot, &entry)) {
        const auto name = QString::fromWCharArray(entry.szExeFile);
        if (!pgnProgram(name)) continue;
        QJsonObject row{{"name", name}, {"pid", qint64(entry.th32ProcessID)}, {"parent", qint64(entry.th32ParentProcessID)}};
        const auto process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID);
        if (process) {
            const auto memory = memoryOf(process);
            if (memory > 0) row.insert("memory_mb", memory / 1048576);
            FILETIME created{}, ended{}, kernel{}, user{};
            if (GetProcessTimes(process, &created, &ended, &kernel, &user)) {
                const auto ticks = (qint64(created.dwHighDateTime) << 32) | created.dwLowDateTime;
                row.insert("started", QDateTime::fromMSecsSinceEpoch(ticks / 10000 - 11644473600000LL).toUTC()
                                          .toString(Qt::ISODate));
            }
            CloseHandle(process);
        }
        result.append(row);
    }
    CloseHandle(snapshot);
#endif
    return result;
}

QJsonArray fileInventory(const QMap<QString, QString>& files)
{
    QJsonArray result;
    qint64 budget = 1024LL * 1024 * 1024;
    for (auto item = files.begin(); item != files.end(); ++item) {
        const QFileInfo info(item.value());
        QJsonObject row{{"file", item.key()}, {"present", info.isFile()}};
        if (info.isFile()) {
            row.insert("bytes", info.size());
            row.insert("modified", info.lastModified().toUTC().toString(Qt::ISODate));
            budget -= info.size();
            QFile file(item.value());
            QCryptographicHash hash(QCryptographicHash::Sha256);
            if (budget >= 0 && file.open(QIODevice::ReadOnly) && hash.addData(&file))
                // Sixteen digits identify a build and survive the redaction of long values.
                row.insert("sha256_start", QString::fromLatin1(hash.result().toHex().left(16)));
        }
        result.append(row);
    }
    return result;
}

QJsonObject defenderDetection(const QString& xml)
{
    static const QRegularExpression time("TimeCreated SystemTime=['\"]([^'\"]+)"), identifier("<EventID[^>]*>(\\d+)<"),
        threat("<Data Name=['\"]Threat Name['\"]>([^<]{1,200})</Data>"), path("<Data Name=['\"]Path['\"]>([^<]{1,4000})</Data>");
    const auto id = identifier.match(xml).captured(1).toInt();
    if (id != 1116 && id != 1117) return {};
    // "file:_C:\...\pgn-light-worker.exe; process:_pid:42,ProcessStart:..." : each item, its last component.
    QString program;
    for (const auto& item : path.match(xml).captured(1).split(';')) {
        auto name = item.trimmed();
        const auto cut = name.lastIndexOf(QRegularExpression("[\\\\/_:]"));
        name = name.mid(cut + 1).trimmed();
        if (pgnProgram(name)) {
            program = name;
            break;
        }
    }
    if (program.isEmpty()) return {};
    return {{"utc", time.match(xml).captured(1).left(19) + "Z"}, {"id", id}, {"program", program},
            {"threat", threat.match(xml).captured(1).simplified().left(120)}};
}

QJsonObject antivirusDetections(int hours)
{
#ifdef Q_OS_WIN
    const auto query = QStringLiteral("*[System[(EventID=1116 or EventID=1117) and TimeCreated[timediff(@SystemTime) <= %1]]]")
                           .arg(qint64(hours) * 3600000);
    const auto handle = EvtQuery(nullptr, L"Microsoft-Windows-Windows Defender/Operational",
                                 reinterpret_cast<const wchar_t*>(query.utf16()), EvtQueryChannelPath | EvtQueryReverseDirection);
    if (!handle) return {{"read", false}};
    QJsonArray detections;
    for (int read = 0; read < 200 && detections.size() < 10; ++read) {
        EVT_HANDLE event = nullptr;
        DWORD count = 0;
        if (!EvtNext(handle, 1, &event, 1000, 0, &count)) break;
        const auto found = defenderDetection(eventXml(event));
        EvtClose(event);
        if (!found.isEmpty()) detections.append(found);
    }
    EvtClose(handle);
    return {{"read", true}, {"hours", hours}, {"detections", detections}};
#else
    Q_UNUSED(hours)
    return {};
#endif
}

QJsonArray systemIncidents(int hours)
{
    QJsonArray result;
#ifdef Q_OS_WIN
    const auto within = QStringLiteral("TimeCreated[timediff(@SystemTime) <= %1]").arg(qint64(hours) * 3600000);
    readIncidents(L"System", "*[System[(Provider[@Name='Display'] or Provider[@Name='nvlddmkm'] or "
                             "Provider[@Name='Microsoft-Windows-WHEA-Logger'] or "
                             "(Provider[@Name='Microsoft-Windows-Kernel-Power'] and EventID=41)) and " + within + "]]",
                  false, result);
    readIncidents(L"Application", "*[System[(Provider[@Name='Application Error'] or Provider[@Name='Application Hang']) and " +
                                      within + "]]", true, result);
#else
    Q_UNUSED(hours)
#endif
    return result;
}

} // namespace pgn::diagnostics
