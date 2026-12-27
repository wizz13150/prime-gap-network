#include "diagnostics/clock_watch.h"
#include "diagnostics/event_costs.h"
#include "diagnostics/flight_observer.h"
#include "diagnostics/flight_recorder.h"
#include "diagnostics/miner_inventory.h"
#include "diagnostics/node_probe.h"
#include "diagnostics/redaction.h"
#include "diagnostics/report.h"
#include "diagnostics/summary.h"
#include "diagnostics/checks.h"
#include "diagnostics/discord_report.h"
#include "diagnostics/timeline.h"
#include "diagnostics/system_inventory.h"
#include "diagnostics/zip_archive.h"
#include "diagnostics/summary_reader.h"
#include "app/windows_firewall_peer_rule.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QProcess>
#include <QSslKey>
#include <QSslServer>
#include <QSslSocket>
#include <QTemporaryDir>
#include <QTimer>
#include <cstdio>
#include <stdexcept>

#include <atomic>
#include <iostream>
#include <thread>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

using namespace pgn::diagnostics;

namespace {

int failures = 0;

void check(bool condition, const char* what, int line)
{
    if (condition) return;
    ++failures;
    std::cerr << "FAILED line " << line << ": " << what << '\n';
}
#define CHECK(...) check(bool(__VA_ARGS__), #__VA_ARGS__, __LINE__)

QString json(const QJsonValue& value)
{
    const auto document = value.isArray() ? QJsonDocument(value.toArray()) : QJsonDocument(value.toObject());
    return QString::fromUtf8(document.toJson(QJsonDocument::Compact));
}

bool save(const QString& path, const QByteArray& data)
{
    QDir().mkpath(QFileInfo(path).path());
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
}

QByteArray load(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

int countKind(const QJsonArray& events, const QString& kind)
{
    int count = 0;
    for (const auto& event : events) count += event.toObject().value("kind") == kind;
    return count;
}

QJsonObject lastOf(const QJsonArray& events, const QString& kind)
{
    for (qsizetype index = events.size(); index-- > 0;)
        if (events[index].toObject().value("kind") == kind) return events[index].toObject().value("d").toObject();
    return {};
}

// Everything in these tests is inert: no value below ever protected anything.
const QString hexKey = QString("1f").repeated(32);
const QString wifKey = "L1aW4aubDFB7yfras2S1mN3bqg9nwySY8nkoLmJebSLD5BWv3ENZ";
const QString blob = QString("AQAAANCMnd8BFdERjHoAwE/Cl+sBAAAA7xK3vQ9b").repeated(3);

void redaction()
{
    const Redactor redactor({"Sam Example", "TESTER-PC", "user", "atlas"});
    const auto hides = [&](const QString& text, const QString& secret) {
        const auto result = redactor.text(text);
        if (!result.contains(secret)) return true;
        std::cerr << "  still visible: " << result.toStdString() << '\n';
        return false;
    };
    const auto keeps = [&](const QString& text) {
        const auto result = redactor.text(text);
        if (result == text) return true;
        std::cerr << "  damaged: " << result.toStdString() << '\n';
        return false;
    };
    // Secrets.
    CHECK(hides("imported " + wifKey, wifKey));
    CHECK(hides("key " + hexKey + " loaded", hexKey));
    CHECK(hides("-----BEGIN PRIVATE " "KEY-----\nTESTKEYBODY\n-----END PRIVATE " "KEY-----\nafter", "TESTKEYBODY"));
    CHECK(redactor.text("-----BEGIN X-----\nBODY\n-----END X-----\nafter").contains("after"));
    CHECK(hides("-----BEGIN PRIVATE " "KEY-----\nCUT OFF", "CUT OFF"));
    CHECK(hides("__cookie__:7d8f1a2b3c", "7d8f1a2b3c"));
    CHECK(hides("Cookie: session=abc123; other=def456", "def456"));
    CHECK(hides("Authorization: Basic dXNlcjpwYXNz", "dXNlcjpwYXNz"));
    CHECK(hides("rpcpassword=hunter2 next", "hunter2"));
    CHECK(hides("core.exe -rpcpassword hunter2", "hunter2"));
    CHECK(hides("the passphrase is correct horse battery", "battery"));
    CHECK(hides(R"({"token":"abcDEF123","x":1})", "abcDEF123"));
    CHECK(hides("https://bob:hunter2@example.org/path", "hunter2"));
    CHECK(hides("https://example.org/path?key=K9", "K9"));
    CHECK(hides("blob " + blob, blob.left(40)));
    CHECK(hides("abandon ability able about above absent absorb abstract absurd abuse access accident", "ability"));
    // Ordinary text stays readable.
    CHECK(keeps(QString::fromUtf8("Waiting for Gold Work · relay returned HTTP 503 · retrying automatically")));
    CHECK(keeps("Gold audit answer retained. Waiting to retry delivery."));
    CHECK(keeps("light_work_client.py:46 _exchange_at at 15:12:56"));
    CHECK(keeps("https://wizz.example-net.ts.net:8443/v1/status"));
    CHECK(keeps("127.0.0.1:30330 listening on ::1"));
    CHECK(keeps("/opt/pgn/engine/runtime/native/Worker2/current/version/binary/file"));
    CHECK(keeps("a user of atlas.tail0.ts.net"));
    // People.
    CHECK(redactor.text(R"(C:\Users\Sam Example\AppData\x.log)") == R"(C:\Users\<user>\AppData\x.log)");
    CHECK(redactor.text("C:/Users/rob/x") == "C:/Users/<user>/x");
    CHECK(redactor.text("/home/rob/x") == "/home/<user>/x");
    CHECK(redactor.text("CPU/TESTER-PC/0") == "CPU/<name>/0");
    CHECK(redactor.text("mail rob@example.org now") == "mail <mail> now");
    // Addresses: stable numbers, loopback kept, versions left alone.
    CHECK(redactor.text("peer 203.0.113.7:38333 and 203.0.113.8") == "peer <ip-1>:38333 and <ip-2>");
    CHECK(redactor.text("again 203.0.113.7") == "again <ip-1>");
    CHECK(hides("[2001:db8::17]:38333", "db8"));
    CHECK(hides("mac 00-1A-2B-3C-4D-5E", "1A-2B"));
    CHECK(json(redactor.object({{"driver_version", "1.0.0.13"}})).contains("1.0.0.13"));
    // Public identifiers are shortened, not lost.
    CHECK(redactor.text(hexKey) == hexKey.left(10) + QChar(0x2026));
    const auto address = redactor.text("bc1qw508d6qejxtdg4y5r3zarvary0c5xw7kv8f3t4");
    CHECK(address.startsWith("bc1qw508") && address.endsWith("f3t4") && address.size() < 16);
    // Fields.
    const QJsonObject source{{"private_key", "S1"}, {"nonce", "S2"}, {"early_answers", QJsonArray{"S3"}}, {"cookie_file", "S4"},
                             {"salts", "S5"}, {"message", "fine"}, {"inner", QJsonObject{{"seed", "S6"}, {"ok", true}}}};
    const auto cleaned = json(redactor.object(source));
    for (const auto* secret : {"S1", "S2", "S3", "S4", "S5", "S6"}) CHECK(!cleaned.contains(secret));
    CHECK(cleaned.contains("fine") && cleaned.contains("ok"));
    // Shorter secrets, and the other ways of writing the same ones.
    const auto shortKey = QString("9c").repeated(16);
    CHECK(redactor.text("0x" + hexKey + " x") == "0x" + hexKey.left(10) + QChar(0x2026) + " x");
    CHECK(redactor.text("key=0X" + hexKey.toUpper()) == "key=0X" + hexKey.toUpper().left(10) + QChar(0x2026));
    CHECK(hides("auth " + shortKey + " sent", shortKey));
    CHECK(hides("raw " + hexKey + hexKey, hexKey.left(10)));
    CHECK(keeps("commit 1f979b2 and code 0xc0000005 at 0x00007ff6d1a2b3c4"));
    const QString base64 = "q7Zf3mKx9+Lr2VtPa8/WcY1uNd5HsGbEoJ4iTzQA";
    const QString base64url = "q7Zf-mKx9_Lr2V-Pa8_WcY1-Nd5H_GbEo-4iTz_A";
    CHECK(base64.size() == 40 && base64url.size() == 40);
    CHECK(hides("body " + base64 + " end", base64.left(20)) && hides("body " + base64 + "== end", base64.left(20)));
    CHECK(hides("body " + base64url + " end", base64url.left(20)));
    CHECK(keeps("GPU-5f0c1d2e-3a4b-4c5d-8e6f-7a8b9c0d1e2f is busy"));
    CHECK(keeps("horizon_light_gold_session_public_profile_view.cpp"));
    CHECK(keeps("PGN-Horizon-1.0.40-Windows-x64-Gold-Testnet-Portable-Setup.zip"));
    CHECK(redactor.text("pay BC1QW508D6QEJXTDG4Y5R3ZARVARY0C5XW7KV8F3T4 now") ==
          QString("pay BC1QW508%1F3T4 now").arg(QChar(0x2026)));
    for (const auto& code : {QString("PGN-PROFILE-1-"), QString("pgn-profile-1-")}) {
        CHECK(hides("pasted " + code + "abcdefgh now", "abcdefgh"));
        CHECK(hides("pasted " + code + base64url + "==", base64url.right(6)));
        // Also where identities are otherwise kept whole.
        CHECK(!json(redactor.identities(QJsonObject{{"text", code + "abcdefgh"}})).contains("abcdefgh"));
    }
    // An account name with a space, wherever the path ends; the second one is not known.
    for (const auto* name : {"Sam Example", "Jean Dupont"}) {
        const auto last = QString(name).section(' ', -1);
        for (const auto* pattern : {R"(C:\Users\%1)", R"(C:/Users/%1)", R"(opening C:\Users\%1)", R"("C:\Users\%1")",
                                    R"(C:\Users\%1\AppData\x.log)", R"(c:\\Users\\%1\\AppData)",
                                    R"(C:\Documents and Settings\%1)"}) {
            const auto path = QString(pattern).arg(name);
            CHECK(hides(path, last) && hides(path + "\nnext line", last));
        }
    }
    CHECK(redactor.text("C:\\Users\\Jean Dupont\nnext line") == "C:\\Users\\<user>\nnext line");
    CHECK(redactor.text("Sam Example started it") == "<name> started it");
    CHECK(Redactor({"Jean", "Jean Dupont"}).text("by Jean Dupont") == "by <name>");
    const auto kept = redactor.identities(QJsonObject{{"tip_hash", hexKey}, {"host", "TESTER-PC"}}).toObject();
    CHECK(kept.value("tip_hash") == hexKey && kept.value("host") == "<name>");
}

FlightOptions options(const QString& directory)
{
    FlightOptions result;
    result.directory = directory;
    result.writeDelayMs = 1;
    result.retryMs = 20;
    result.reserveBytes = 0;
    result.eventsPerMinute = 100000;
    return result;
}

void transitions()
{
    QTemporaryDir folder;
    FlightRecorder recorder(options(folder.path()));
    const QJsonObject searching{{"phase", "Searching"}, {"ticket", "288"}}, ready{{"phase", "Report ready"}, {"ticket", "288"}};
    CHECK(recorder.transition("work", searching));
    for (int repeat = 0; repeat < 100; ++repeat) CHECK(!recorder.transition("work", searching));
    CHECK(recorder.transition("work", ready));
    CHECK(recorder.transition("other", ready));
    CHECK(recorder.transition("gpu:1", {{"state", "idle"}}, "gpu"));
    CHECK(!recorder.transition("gpu:1", {{"state", "idle"}}, "gpu"));
    const auto history = recorder.history();
    CHECK(countKind(history.events, "work") == 2 && countKind(history.events, "other") == 1 && countKind(history.events, "gpu") == 1);
    CHECK(lastOf(history.events, "work").contains("previous_lasted_s"));
    CHECK(history.unreadableLines == 0);
    // The recorder cleans what it stores.
    recorder.record("secret", {{"password", "hunter2"}, {"text", "rpcpassword=hunter2"}});
    recorder.flush();
    QByteArray all;
    for (const auto& file : QDir(folder.path()).entryInfoList(QDir::Files)) all += load(file.filePath());
    CHECK(all.contains("\"secret\"") && !all.contains("hunter2"));
}

void rateLimit()
{
    QTemporaryDir folder;
    auto setup = options(folder.path());
    qint64 now = 60000000;
    setup.eventsPerMinute = 10;
    setup.now = [&now] { return now; };
    FlightRecorder recorder(setup);
    for (int index = 0; index < 500; ++index) recorder.record("noise", {{"index", index}});
    recorder.record("important");
    recorder.flush();
    now += 60000;
    recorder.record("noise", {{"index", 500}});
    const auto history = recorder.history();
    CHECK(countKind(history.events, "noise") == 11 && countKind(history.events, "important") == 1);
    CHECK(lastOf(history.events, "noise").value("suppressed").toInt() == 490);
}

void rotation()
{
    QTemporaryDir folder;
    const auto keep = folder.filePath("flight-notes.jsonl");
    CHECK(save(keep, "not ours\n"));
    auto setup = options(folder.path());
    setup.segmentBytes = 8 * 1024;
    setup.totalBytes = 40 * 1024;
    {
        FlightRecorder recorder(setup);
        for (int index = 0; index < 3000; ++index) {
            recorder.record("event", {{"index", index}, {"text", "some detail to fill the file"}});
            if (index % 20 == 19) recorder.flush();
        }
        const auto history = recorder.history();
        CHECK(!history.events.isEmpty() && history.unreadableLines == 0);
        CHECK(history.bytesOnDisk <= setup.totalBytes);
        // The newest are kept, in order.
        CHECK(lastOf(history.events, "event").value("index").toInt() == 2999);
        CHECK(history.events.first().toObject().value("n").toInteger() > 1);
    }
    qint64 total = 0;
    int segments = 0;
    for (const auto& file : QDir(folder.path()).entryInfoList({"flight-0*.jsonl"}, QDir::Files)) {
        total += file.size();
        ++segments;
        CHECK(file.size() <= setup.segmentBytes);
    }
    CHECK(segments > 1 && total <= setup.totalBytes);
    CHECK(load(keep) == "not ours\n");
    // A burst is bounded too.
    QTemporaryDir burst;
    auto bursting = options(burst.path());
    bursting.segmentBytes = 16 * 1024;
    bursting.totalBytes = 64 * 1024;
    bursting.writeDelayMs = 200;
    {
        FlightRecorder recorder(bursting);
        for (int index = 0; index < 20000; ++index) recorder.record("burst", {{"index", index}});
    }
    total = 0;
    for (const auto& file : QDir(burst.path()).entryInfoList(QDir::Files)) total += file.size();
    CHECK(total > 0 && total <= bursting.totalBytes + 65 * 1024);
    // Old segments leave by age as well.
    QTemporaryDir aged;
    auto later = options(aged.path());
    CHECK(save(aged.filePath("flight-000001.jsonl"), "{\"t\":\"2026-01-01T00:00:00.000Z\",\"kind\":\"old\"}\n"));
    later.segmentBytes = 10;
    later.keepMs = 1000;
    later.now = [] { return QDateTime::currentMSecsSinceEpoch() + 3600000; };
    FlightRecorder recorder(later);
    recorder.record("new");
    recorder.flush();
    CHECK(!QFile::exists(aged.filePath("flight-000001.jsonl")));
}

void damagedFiles()
{
    QTemporaryDir folder;
    // A good line, binary rubbish, a wrong document, then a line cut by a power loss.
    CHECK(save(folder.filePath("flight-000001.jsonl"),
               QByteArray("{\"t\":\"2026-12-06T10:00:00.000Z\",\"n\":1,\"kind\":\"good\"}\n") + QByteArray(300, '\0') +
                   "\n{\"kind\":5}\n{\"t\":\"2026-12-06T10:00:01.000Z\",\"n\":2,\"kind\":\"cut"));
    {
        FlightRecorder recorder(options(folder.path()));
        recorder.record("after");
        const auto history = recorder.history();
        CHECK(countKind(history.events, "good") == 1 && countKind(history.events, "after") == 1);
        CHECK(history.unreadableLines == 3);
        CHECK(lastOf(history.events, "previous_session_not_closed").value("last_kind") == "good");
    }
    {
        // Closed normally this time.
        FlightRecorder recorder(options(folder.path()));
        recorder.record("third");
        const auto history = recorder.history();
        CHECK(countKind(history.events, "previous_session_not_closed") == 1 && countKind(history.events, "session_end") == 1);
    }
    CHECK(save(folder.filePath("crash.txt"), "exception code 0xc0000005 in x.dll at +0x10"));
    FlightRecorder recorder(options(folder.path()));
    recorder.record("fourth");
    CHECK(lastOf(recorder.history().events, "previous_session_crashed").value("detail").toString().contains("c0000005"));
    CHECK(!QFile::exists(folder.filePath("crash.txt")));
}

void crashMarker()
{
#ifdef Q_OS_WIN
    QTemporaryDir folder;
    const auto marker = folder.filePath("crash.txt");
    QProcess child;
    child.start(QCoreApplication::applicationFilePath(), {"--crash", marker});
    CHECK(child.waitForFinished(20000));
    CHECK(load(marker).startsWith("exception code 0xc0000005 in "));
    // An error nobody caught says what it was and where it came from.
    child.start(QCoreApplication::applicationFilePath(), {"--throw", marker});
    CHECK(child.waitForFinished(20000));
    const auto thrown = load(marker);
    CHECK(thrown.startsWith("unhandled C++ error code 0x00000000 in unknown at +0x0 "));
    CHECK(thrown.contains("runtime_error") && thrown.contains(" says nobody catches this one") && thrown.contains(" from +0x"));
    std::printf("marker: %s\n", QByteArray(thrown).constData());
#endif
}

void fullDisk()
{
    QTemporaryDir folder;
    auto setup = options(folder.path());
    std::atomic<qint64> available{10};
    setup.reserveBytes = 1000;
    setup.freeBytes = [&available](const QString&) { return available.load(); };
    FlightRecorder recorder(setup);
    for (int index = 0; index < 50; ++index) recorder.record("kept", {{"index", index}});
    recorder.flush();
    CHECK(recorder.status().value("write_failures").toInteger() > 0);
    CHECK(QDir(folder.path()).entryList({"flight-*"}, QDir::Files).isEmpty());
    available = 1000000;
    CHECK(countKind(recorder.history().events, "kept") == 50);
    // A folder that cannot exist must not block or crash anything.
    CHECK(save(folder.filePath("blocker"), "x"));
    QElapsedTimer elapsed;
    elapsed.start();
    {
        FlightRecorder impossible(options(folder.filePath("blocker/inside")));
        impossible.record("lost");
        impossible.flush();
    }
    CHECK(elapsed.elapsed() < 2000);
}

void clocks()
{
    ClockWatch watch(5000);
    CHECK(watch.observe({1000000, 50000, 50000}).isEmpty());
    CHECK(watch.observe({1005000, 55000, 55000}).isEmpty());
    const auto slept = watch.observe({1605000, 655000, 60000});
    CHECK(slept.size() == 1 && slept[0].first == "resumed_from_sleep" && slept[0].second.value("slept_s").toInt() == 595);
    const auto jumped = watch.observe({1000000, 660000, 65000});
    CHECK(jumped.size() == 1 && jumped[0].first == "clock_changed" && jumped[0].second.value("by_s").toInt() == -610);
    const auto frozen = watch.observe({1030000, 690000, 95000});
    CHECK(frozen.size() == 1 && frozen[0].first == "interface_frozen");

    // A window that does not answer for a second or more, long before the eight seconds above.
    InterfaceWaits waits(500);
    CHECK(waits.observe(1000).isEmpty());
    CHECK(waits.observe(1500).isEmpty());
    CHECK(waits.observe(2900).isEmpty());  // 0.9 s late: not felt as a freeze
    const auto first = waits.observe(5400);
    CHECK(first.value("longest_ms").toInt() == 2000 && first.value("times").toInt() == 1 && first.value("after_open_s").toInt() == 1);
    // Two more within ten seconds: one line, the longest, once the ten seconds are over.
    CHECK(waits.observe(7400).isEmpty());
    CHECK(waits.observe(12000).isEmpty());
    CHECK(waits.observe(12500).isEmpty());
    qint64 at = 12500;
    QJsonObject second;
    while (second.isEmpty() && at < 30000) second = waits.observe(at += 500);
    CHECK(at == 15500 && second.value("longest_ms").toInt() == 4100 && second.value("times").toInt() == 2);
    while (at < 60000) CHECK(waits.observe(at += 500).isEmpty());

    // What the window was doing: the longest event of the longest wait, and the object that received it.
    CHECK(waits.observe(at += 3500, "QTimer pgn-card-reading (Timer), 3000 ms").value("during").toString().contains("pgn-card-reading"));
    EventCosts costs;
    QObject window, clock(&window), quick(&window);
    window.setObjectName("pgn-window");
    clock.setObjectName("pgn-card-reading");
    const auto busy = [](int ms) { QElapsedTimer t; t.start(); while (t.elapsed() < ms) {} };
    CHECK(costs.measure(&quick, QEvent::Timer, [&] { return true; }));
    CHECK(costs.look().isEmpty());  // nothing long: nothing said
    costs.measure(&window, QEvent::Show, [&] {
        costs.measure(&clock, QEvent::Timer, [&] { busy(620); return true; });
        costs.measure(&quick, QEvent::Timer, [&] { busy(5); return true; });
        return true;
    });
    const auto said = costs.look();
    CHECK(said.startsWith("QObject pgn-card-reading (Timer), "));  // the event inside, not the one around it
    CHECK(costs.look().isEmpty());
    auto* gone = new QObject(&window);
    costs.measure(gone, QEvent::DeferredDelete, [&] { delete gone; busy(520); return true; });
    CHECK(costs.look().startsWith("QObject pgn-window (DeferredDelete), "));  // named by its parent, safely after its end

    // What it worked on in all: each object with its own time, the most costly first, then from zero again.
    const auto work = costs.work(3);
    CHECK(work.size() == 4);  // the three asked for, then the sum of all of them
    CHECK(work[0].toArray()[0].toString() == "QObject pgn-card-reading (Timer)" && work[0].toArray()[1].toInteger() >= 620 &&
          work[0].toArray()[2].toInteger() == 1);
    CHECK(work[1].toArray()[0].toString() == "QObject pgn-window (DeferredDelete)");
    CHECK(work[2].toArray()[0].toString() == "QObject pgn-window (Timer)" && work[2].toArray()[2].toInteger() == 2);
    CHECK(work[3].toArray()[0].toString() == "everything" && work[3].toArray()[1].toInteger() >= 1145 && work[3].toArray()[2].toInteger() == 5);
    CHECK(costs.work().isEmpty());

    // The number of a computer in the name of a box is not for the history.
    quick.setObjectName("pgn-computers-see-d2bd222f00aa11bb22cc33dd44ee55ff");
    costs.measure(&quick, QEvent::Paint, [&] { return true; });
    CHECK(costs.work()[0].toArray()[0].toString() == QStringLiteral("QObject pgn-computers-see-… (Paint)"));
}

// The last sample of a real tester report (RTX 5070 Ti, Light Miner), with its
// computer and device names replaced.
const char* const testerCapture = R"json({
 "sample": {
  "cpu": [
   {
    "active_workers": 0,
    "buffered_closed_pieces": 0,
    "completed_positions": "0",
    "controller_connected": true,
    "device_id": "CPU/TESTER-PC/0",
    "enabled": false,
    "error": null,
    "host": "TESTER-PC",
    "inflight_pieces": 0,
    "machine_load_percent": 3.645833333333337,
    "positions_per_second": 0,
    "rate_positions_per_second": 0,
    "requested_threads": 1,
    "resident_workers": 0,
    "state": "IDLE",
    "threads_active": 0,
    "total_positions": "0",
    "wall_active_seconds": 0
   }
  ],
  "hardware": {
   "devices": [
    {
     "core_clock_mhz": 195,
     "id": "GPU-00000000-0000-0000-0000-000000000001",
     "kind": "GPU",
     "memory_clock_mhz": 405,
     "memory_total_bytes": "17094934528",
     "memory_used_bytes": "11070865408",
     "name": "NVIDIA GeForce RTX 5070 Ti",
     "power_limit_watts": 300,
     "power_watts": 25.59,
     "temperature_c": 38,
     "throttle_authoritative": false,
     "throttle_class": "UNKNOWN",
     "utilization_percent": 0
    }
   ],
   "observed_utc": "2026-12-06T15:19:35.005Z",
   "stale": false
  },
  "mining_control": {
   "desired_on": true,
   "detail": "ON requested; waiting for network controller",
   "events": [],
   "gpu_live_data_notices": [],
   "gpu_profiles": 0,
   "process": {},
   "reconnect_attempts": 0,
   "reconnect_delay_ms": 0,
   "schema": "PGN_MINING_STARTUP_STATUS_V1",
   "stage": "ready",
   "stream_error": "",
   "stream_notice": "",
   "stream_packets": 0,
   "stream_phase": "Report ready",
   "stream_state": 0,
   "unsupported_devices": []
  },
  "network": {
   "core_state": "",
   "status": "GOLD TESTNET · CHAIN HEIGHT 78 · UP TO DATE"
  },
  "observed_utc": "2026-12-06T15:19:35.074Z",
  "software": {
   "available": true,
   "components": [
    {
     "id": "ui",
     "primary_bound": true,
     "state": "matched_local_manifest",
     "version": "1.0.40"
    },
    {
     "id": "core",
     "primary_bound": true,
     "state": "matched_local_manifest",
     "version": "1.0.13"
    },
    {
     "id": "gpu",
     "primary_bound": true,
     "state": "matched_local_manifest",
     "version": "1.0.30"
    },
    {
     "id": "cpu",
     "primary_bound": true,
     "state": "matched_local_manifest",
     "version": "1.0.0"
    }
   ],
   "schema": "PGN_DIAGNOSTIC_COMPONENTS_V1"
  },
  "ticket": {
   "bits": 68,
   "end": "150071967500000000000",
   "minimum_gap": 976,
   "phase": "Report ready",
   "positions": "10000000000000",
   "positions_total": "10000000000000",
   "start": "150071750000000000000",
   "ticket_id": "9083857dd6e1e8256246d03db0279631c0a723283859d0e3125b5a09965b42c1",
   "ticket_number": "288",
   "work_role": "audit"
  }
 },
 "context": {
  "startup": [
   {
    "elapsed_ms": 0,
    "message": "Reading configuration",
    "observed_utc": "2026-12-06T15:12:56.913Z",
    "stage": 1
   }
  ],
  "last_light_worker_failure": {
   "frames": [
    {
     "file": "light_work_client.py",
     "function": "_exchange_at",
     "line": 46
    }
   ],
   "recorded_utc": "2026-12-06T11:51:14.923Z",
   "type": "_RetryableWorkResponse"
  },
  "selector_outcome": "portable_preferred"
 }
})json";

QJsonObject testerReport()
{
    const auto capture = QJsonDocument::fromJson(testerCapture).object();
    // Exactly what the old tool gave: one state, no history and no node test.
    return {{"generated", capture.value("sample").toObject().value("observed_utc")}, {"sample", capture.value("sample")},
            {"context", capture.value("context")}, {"role", "Light Miner"}};
}

QJsonObject node(const QString& host, const QJsonObject& extra = {})
{
    QJsonObject result{{"node", "main"}, {"host", host}, {"ok", true}, {"http_status", 200}, {"ready", true}, {"height", 78},
                       {"work_issuer_ready", true}, {"identity_matches", true}, {"same_network", true}, {"latency_ms", 90}};
    for (auto item = extra.begin(); item != extra.end(); ++item) result.insert(item.key(), item.value());
    return result;
}

void setGpuLoad(QJsonObject& sample, double percent)
{
    auto hardware = sample.value("hardware").toObject();
    auto gpu = hardware.value("devices").toArray()[0].toObject();
    gpu["utilization_percent"] = percent;
    hardware["devices"] = QJsonArray{gpu};
    sample["hardware"] = hardware;
}

void setGpuLimit(QJsonObject& sample, const QString& limit)
{
    auto hardware = sample.value("hardware").toObject();
    auto gpu = hardware.value("devices").toArray()[0].toObject();
    gpu["throttle_authoritative"] = true;
    gpu["throttle_class"] = limit;
    hardware["devices"] = QJsonArray{gpu};
    sample["hardware"] = hardware;
}

void setTicket(QJsonObject& sample, const QString& phase, const QString& role, const QString& number)
{
    auto ticket = sample.value("ticket").toObject();
    ticket["phase"] = phase;
    ticket["work_role"] = role;
    ticket["ticket_number"] = number;
    sample["ticket"] = ticket;
}

void observing()
{
    QTemporaryDir folder;
    FlightRecorder recorder(options(folder.path()));
    FlightObserver observer(recorder);
    auto sample = testerReport().value("sample").toObject();
    qint64 now = 1796569000000;
    // A finished audit, mining requested, GPU at 0 %: an hour of it is a few events.
    for (int index = 0; index < 720; ++index) observer.observe(sample, now += 5000);
    auto history = recorder.history().events;
    CHECK(countKind(history, "mining") == 1 && countKind(history, "work") == 1 && countKind(history, "gpu") == 1);
    CHECK(lastOf(history, "gpu").value("state") == "idle" && lastOf(history, "work").value("ticket_number") == "288");
    CHECK(countKind(history, "chain_height") == 1 && countKind(history, "chain_not_moving") == 1);
    CHECK(lastOf(history, "network").value("state") == QString::fromUtf8("GOLD TESTNET · UP TO DATE"));
    CHECK(history.size() < 30 && observer.idleWhileRequested());
    CHECK(observer.snapshot(now).value("gpu_idle_s").toInteger() > 3000);
    // Work again: every change is seen once.
    setTicket(sample, "Searching", "search", "301");
    setGpuLoad(sample, 99);
    auto network = sample.value("network").toObject();
    network["status"] = QString::fromUtf8("GOLD TESTNET · CHAIN HEIGHT 79 · UP TO DATE");
    sample["network"] = network;
    for (int index = 0; index < 60; ++index) observer.observe(sample, now += 5000);
    history = recorder.history().events;
    CHECK(countKind(history, "gpu") == 2 && lastOf(history, "gpu").value("state") == "busy");
    CHECK(lastOf(history, "work").value("role") == "search" && lastOf(history, "chain_height").value("height").toInt() == 79);
    // Its positions never moved meanwhile.
    CHECK(countKind(history, "progress_stalled") == 1 && !observer.idleWhileRequested());
    // A short dip between two pieces of work is not an event.
    setGpuLoad(sample, 0);
    observer.observe(sample, now += 5000);
    setGpuLoad(sample, 99);
    observer.observe(sample, now += 5000);
    CHECK(countKind(recorder.history().events, "gpu") == 2);
    // A working card touches its power limit all day: one line, and heat still shows.
    for (int index = 0; index < 60; ++index) {
        setGpuLimit(sample, index % 2 ? "NONE" : "POWER/CURRENT");
        observer.observe(sample, now += 5000);
    }
    CHECK(countKind(recorder.history().events, "gpu_limit") == 1);
    setGpuLimit(sample, "THERMAL");
    observer.observe(sample, now += 5000);
    CHECK(countKind(recorder.history().events, "gpu_limit") == 2 && lastOf(recorder.history().events, "gpu_limit").value("limit") == "THERMAL");
    // A hot card goes in and out of its limit several times a minute: still one line, until it stays out.
    for (int index = 0; index < 60; ++index) {
        setGpuLimit(sample, index % 4 ? "NONE" : "THERMAL");
        observer.observe(sample, now += 5000);
    }
    CHECK(countKind(recorder.history().events, "gpu_limit") == 2);
    setGpuLimit(sample, "NONE");
    for (int index = 0; index < 30; ++index) observer.observe(sample, now += 5000);
    CHECK(countKind(recorder.history().events, "gpu_limit") == 3 && lastOf(recorder.history().events, "gpu_limit").value("limit") == "NONE");
    // The miner's own packets and process, then the nodes.
    const QJsonObject packet{{"phase", "computing"}, {"message", "Computing"}, {"result_scope", QJsonObject{{"best", "GAPS"}}}};
    for (int index = 0; index < 10; ++index) observer.miner("packet", packet, now);
    observer.miner("exited", {{"code", 3}, {"stderr", "password: hunter2\nImportError"}}, now);
    const auto broken = node("b.example", {{"ok", false}, {"http_status", 503}, {"height", 70}});
    observer.nodes({node("a.example", {{"latency_ms", 80}}), broken});
    observer.nodes({node("a.example", {{"latency_ms", 120}}), broken});
    history = recorder.history().events;
    CHECK(countKind(history, "miner_report") == 1 && countKind(history, "miner_process") == 1 && countKind(history, "node") == 2);
    CHECK(lastOf(history, "nodes_agree").value("same_height") == QJsonValue(false));
    CHECK(!json(history).contains("hunter2") && !json(history).contains("GAPS"));
    // The same height with another block is another chain.
    observer.nodes({node("a.example", {{"head", "1111111111"}}), node("b.example", {{"head", "1111111111"}})});
    CHECK(lastOf(recorder.history().events, "nodes_agree").value("same_chain") == QJsonValue(true));
    observer.nodes({node("a.example", {{"head", "1111111111"}}), node("b.example", {{"head", "2222222222"}})});
    const auto agreement = lastOf(recorder.history().events, "nodes_agree");
    CHECK(agreement.value("same_height") == QJsonValue(true) && agreement.value("same_chain") == QJsonValue(false));
    observer.nodes({node("a.example", {{"head", "1111111111"}}), node("b.example", {{"head", "2222222222"}, {"height", 77}})});
    CHECK(lastOf(recorder.history().events, "nodes_agree").value("same_chain") == QJsonValue(true));
    // Its folder: each new failure and each change of a report file.
    QJsonObject failed{{"type", "_RetryableWorkResponse"}, {"recorded", "2026-12-06T11:51:14Z"}, {"age_min", 1}};
    QJsonObject row{{"file", "abababab.json"}, {"changed", "2026-12-06T11:40:00Z"}};
    for (int age = 0; age < 5; ++age) {
        failed["age_min"] = age;
        observer.minerFolder({{"last_failure", failed}, {"report_files", QJsonArray{row}}, {"audits_to_deliver", 0}});
    }
    row["changed"] = "2026-12-06T11:50:00Z";
    observer.minerFolder({{"last_failure", failed}, {"report_files", QJsonArray{row}}, {"audits_to_deliver", 0}});
    history = recorder.history().events;
    CHECK(countKind(history, "miner_failure") == 1 && countKind(history, "miner_pending") == 2);
    CHECK(summaryText(testerReport(), history).contains("reports=abababab.json of 2026-12-06T11:50:00Z"));
}

void summaries()
{
    // A tester's exact case, as the old tool recorded it.
    auto found = findings(testerReport(), {});
    CHECK(found.problems.size() == 1 && found.notes.size() == 1);
    const auto first = found.problems.value(0);
    CHECK(first.contains("Mining is ON but the GPU is idle (0 %)"));
    CHECK(first.contains("finished audit of ticket 288; no new ticket or audit has started since"));
    CHECK(first.contains("nodes were not tested"));
    CHECK(found.notes.value(0).contains("_RetryableWorkResponse"));
    CHECK(found.notes.value(0).contains("3 h 28 min earlier, before Horizon was started"));

    // The same case with what the new tool collects.
    const QJsonArray history{QJsonObject{{"t", "2026-12-06T15:07:35.000Z"}, {"kind", "gpu"}, {"d", QJsonObject{{"state", "idle"}}}}};
    auto report = testerReport();
    report["nodes"] = QJsonArray{node("a.example", {{"ok", false}, {"http_status", 503}, {"node_error", "work_unavailable"}})};
    found = findings(report, history);
    CHECK(found.problems.value(0).contains("idle (0 %) for 12 min"));
    CHECK(found.problems.value(0).contains("a.example (main) answers HTTP 503 (work_unavailable)"));
    const auto text = summaryText(report, history);
    CHECK(text.startsWith("PGN HORIZON DIAGNOSTIC - 2026-12-06 15:19 UTC\r\nLight Miner | ui 1.0.40"));
    CHECK(text.indexOf("LIKELY PROBLEM") > 0 && text.indexOf("LIKELY PROBLEM") < text.indexOf("Mining is ON but"));
    CHECK(text.contains("Mining is ON, Report ready, audit of ticket 288"));

    const QJsonObject justIdle{{"t", "2026-12-06T15:19:10.000Z"}, {"kind", "gpu"}, {"d", QJsonObject{{"state", "idle"}}}};
    CHECK(findings(report, {justIdle}).problems.isEmpty());

    // What is blamed, and what the reader is told to do.
    const auto verdict = [&](const QJsonArray& nodes) {
        report["nodes"] = nodes;
        return findings(report, history).problems.join('\n');
    };
    const auto silent = [](const QString& host, const QString& error) {
        return QJsonObject{{"host", host}, {"node", "main"}, {"ok", false}, {"error", error}};
    };
    const auto refusing = [](const QString& host, int http) {
        return node(host, {{"ok", false}, {"http_status", http}, {"error", QStringLiteral("HTTP %1").arg(http)}});
    };
    const QString notHere = "nothing to change on this computer", online = "check the Internet connection", update = "Horizon is up to date";
    CHECK(text.contains(notHere) && !text.contains(online, Qt::CaseInsensitive));
    auto said = verdict({node("a.example", {{"work_issuer_ready", false}}), node("b.example")});
    CHECK(said.contains("a.example (main) cannot issue tickets at the moment; node b.example (main) answers its status"));
    // A status that answers proves nothing about the tickets.
    said = verdict({node("a.example")});
    CHECK(said.contains("Node a.example (main) answers its status, but the issuing of tickets was not tested: the cause is not known."));
    CHECK(!said.contains("stuck") && !said.contains(notHere));
    said = verdict({node("a.example"), node("b.example")});
    CHECK(said.contains("Nodes a.example (main), b.example (main) answer their status, but the issuing of tickets was not tested"));
    CHECK(summaryText(report, history).contains("says it can issue tickets (not tested)"));
    // No answer: a stopped node and a computer that is offline look the same.
    said = verdict({silent("a.example", "timed out")});
    CHECK(said.contains("No node answers.") && said.contains("Either the node is stopped, or this computer is offline"));
    CHECK(!said.contains(online) && !said.contains(notHere));
    said = verdict({silent("a.example", "name not found")});
    CHECK(said.contains(online) && !said.contains(notHere));
    said = verdict({silent("a.example", "name not found"), silent("b.example", "refused")});
    CHECK(said.contains("No node answers.") && !said.contains(online));
    {
        const auto before = report;
        auto connected = report.value("sample").toObject();
        auto network = connected.value("network").toObject();
        network["peers"] = 3;
        connected["network"] = network;
        report["sample"] = connected;
        said = verdict({silent("a.example", "timed out")});
        CHECK(said.contains("the Internet connection works: the node itself seems stopped") && !said.contains(online));
        report = before;
    }
    // A version that the network refuses is for this computer to change.
    said = verdict({refusing("a.example", 403)});
    CHECK(said.contains("answers HTTP 403") && said.contains(update) && !said.contains(notHere) && !said.contains(online));
    said = verdict({node("a.example", {{"same_network", false}})});
    CHECK(said.contains("belongs to another network") && said.contains(update) && !said.contains(notHere));
    said = verdict({refusing("a.example", 403), refusing("b.example", 503)});
    CHECK(said.contains(update) && !said.contains(notHere));
    said = verdict({node("a.example", {{"ready", false}})});
    CHECK(said.contains("is still synchronising") && said.contains(notHere));
    // A wrong date here makes every certificate look wrong.
    auto expired = silent("a.example", "SSL handshake failed");
    expired["certificate_errors"] = QJsonArray{"The certificate has expired"};
    said = verdict({expired});
    CHECK(said.contains("(The certificate has expired)") && said.contains("Check the date and time of this computer"));
    CHECK(!said.contains(online) && !said.contains(notHere));
    // Another key is neither the connection nor the version.
    said = verdict({node("a.example", {{"ok", false}, {"identity_matches", false}})});
    CHECK(said.contains("different key") && !said.contains(online) && !said.contains(notHere));
    // Two chains, also while everything computes.
    const QJsonArray split{node("a.example", {{"head", "1111111111"}}), node("b.example", {{"head", "2222222222"}})};
    const QString fork = "The nodes are on different chains (fork): at height 78, node a.example (main) has block 1111111111 "
                         "and node b.example (main) has block 2222222222.";
    said = verdict(split);
    CHECK(said.count("different chains") == 1 && said.contains(fork) && !said.contains(notHere));
    said = verdict({node("a.example", {{"head", "1111111111"}}), node("b.example", {{"head", "2222222222"}, {"height", 79}})});
    CHECK(!said.contains("fork"));
    said = verdict({node("a.example", {{"head", "1111111111"}}), node("b.example", {{"head", "1111111111"}})});
    CHECK(!said.contains("fork"));
    said = verdict({node("a.example", {{"head", "1111111111"}}), node("b.example", {{"head", "2222222222"}, {"same_network", false}})});
    CHECK(!said.contains("fork"));

    // The node answers its status and refuses every ticket: what the miner saw decides.
    const auto refused = [&](const QJsonObject& seen, const QString& type = "_RetryableWorkResponse",
                             const QString& at = "2026-12-06T15:18:00Z") {
        report["miner"] = QJsonObject{{"last_failure", QJsonObject{{"type", type}, {"recorded", at}, {"node_request", seen}}}};
    };
    const QJsonObject planned{{"node", "a.example"}, {"http_status", 503}, {"request", "/v1/planned-work"}};
    refused(planned);
    report["nodes"] = QJsonArray{node("a.example")};
    said = findings(report, history).problems.value(0);
    CHECK(said.contains("Node a.example (main) answers its status, but node a.example refuses the miner's requests for work (HTTP 503, /v1/planned-work)."));
    CHECK(said.contains("The problem is the issuing of tickets by the node") && said.contains(notHere) && !said.contains("stuck"));
    said = verdict(split);
    CHECK(said.contains(fork) && said.contains("The miner also says that node a.example refuses"));
    report.remove("nodes");
    CHECK(findings(report, history).problems.value(0).contains("The miner says that node a.example refuses the miner's requests"));
    auto forbidden = planned;
    forbidden["http_status"] = 403;
    refused(forbidden);
    said = verdict({node("a.example")});
    CHECK(said.contains("(HTTP 403, /v1/planned-work)") && said.contains(update) && !said.contains(notHere));
    refused({}, "WorkNotAssigned");
    CHECK(verdict({node("a.example")}).contains("but a node refuses the miner's requests for work. The problem is the issuing"));
    // An error that is no refusal, an old one, or one from before this start accuses nobody.
    refused({}, "FileNotFoundError");
    CHECK(verdict({node("a.example")}).contains("the cause is not known"));
    refused(planned, "_RetryableWorkResponse", "2026-12-06T14:00:00Z");
    CHECK(verdict({node("a.example")}).contains("the cause is not known"));
    refused(planned, "_RetryableWorkResponse", "2026-12-06T15:10:00Z");
    CHECK(verdict({node("a.example")}).contains("the cause is not known"));
    report.remove("miner");

    // The GPU works while the display says otherwise: never "no work".
    auto working = report.value("sample").toObject();
    setGpuLoad(working, 97);
    report["sample"] = working;
    report["nodes"] = QJsonArray{node("a.example")};
    found = findings(report, {});
    CHECK(found.problems.isEmpty() && found.notes.value(0).contains("The GPU is busy (97 %) while Horizon shows: Report ready."));
    CHECK(!summaryText(report, {}).contains("no work is being computed"));
    // Unless the miner says that it gets none.
    refused(planned);
    said = findings(report, {}).problems.value(0);
    CHECK(said.contains("the miner receives no work (the GPU is busy at 97 %, maybe with another program)") && said.contains("HTTP 503"));
    report.remove("miner");
    setGpuLoad(working, 9);
    report["sample"] = working;
    CHECK(findings(report, {}).problems.value(0).contains("the GPU is almost idle (9 %)"));

    // Mining is ON but no ticket is received.
    report = testerReport();
    auto sample = report.value("sample").toObject();
    setTicket(sample, "Waiting for a ticket", "search", "");
    sample["live"] = QJsonObject{{"miner_message", "relay returned HTTP 503"}};
    report["sample"] = sample;
    const QJsonObject request{{"node", "a.example"}, {"http_status", 503}, {"request", "/v1/planned-work"}};
    const QJsonObject failure{{"type", "_RetryableWorkResponse"}, {"recorded", "2026-12-06T15:18:00Z"}, {"node_request", request}};
    const QJsonObject pending{{"ticket", "271"}, {"age_min", 95}, {"stage", "waiting for audits"}, {"missing", "1 of 2 audits"}};
    report["miner"] = QJsonObject{{"last_failure", failure}, {"pending_reports", QJsonArray{pending}}};
    found = findings(report, {});
    CHECK(found.problems.value(0).contains("waiting for a ticket") && found.problems.value(0).contains("HTTP 503"));
    CHECK(found.problems.value(1).contains("a.example answered HTTP 503 to /v1/planned-work"));
    CHECK(found.notes.value(0).contains("ticket 271 is 1 h 35 min old") && found.notes.value(0).contains("1 of 2 audits"));

    // Working normally.
    setTicket(sample, "Searching", "search", "301");
    setGpuLoad(sample, 99);
    QJsonObject healthy{{"generated", "2026-12-06T15:19:35Z"}, {"sample", sample}, {"nodes", QJsonArray{node("a.example")}}};
    found = findings(healthy, {});
    CHECK(found.problems.isEmpty() && found.notes.isEmpty());
    CHECK(summaryText(healthy, {}).contains("No known problem was recognised."));
    // The computer itself.
    healthy["nodes"] = QJsonArray{node("a.example", {{"node_clock_ahead_s", 400}})};
    healthy["disks"] = QJsonArray{QJsonObject{{"free_gb", 0.4}}};
    found = findings(healthy, {});
    CHECK(found.problems.size() == 2 && found.problems.value(0).contains("6 min late") && found.problems.value(1).contains("0.4 GB"));

    healthy.remove("nodes");
    healthy.remove("disks");
    healthy["incidents"] = QJsonArray{QJsonObject{{"utc", "2026-12-06T03:28:52Z"}, {"source", "Application Error"}, {"id", 1000},
                                                  {"detail", "pgn-light-worker.exe | ntdll.dll | c0000006"}}};
    found = findings(healthy, {});
    CHECK(found.notes.value(0).contains("1 crash(es) of PGN programs") && found.notes.value(0).contains("pgn-light-worker.exe at 2026-12-06T03:28:52Z"));
    CHECK(found.notes.value(0).contains("the disk holding the program stopped answering"));
    // A game is not a PGN program.
    healthy["incidents"] = QJsonArray{QJsonObject{{"utc", "2026-12-06T03:28:52Z"}, {"source", "Application Error"}, {"id", 1000},
                                                  {"detail", "ForzaHorizon5.exe | ntdll.dll | c0000005 | C:\\PGN-Horizon.exe"}}};
    CHECK(findings(healthy, {}).notes.isEmpty());
    for (const auto* name : {"PGN-Horizon.exe", "pgn-horizon", "pgn-light-worker.exe", "PGN-Core.exe", "pgn-continuous-gpu.exe",
                             "horizon-updater.exe", "prime-gap-worker-sm120-k12.exe"}) CHECK(pgnProgram(name));
    for (const auto* name : {"ForzaHorizon5.exe", "HorizonZeroDawn.exe", "horizon.exe", "pgn-horizon.exe.bak", "xpgn-horizon.exe",
                             "pgnviewer.exe", "core.exe", ""}) CHECK(!pgnProgram(name));

    // Turned off by the user, or stopped by itself.
    auto control = sample.value("mining_control").toObject();
    control["desired_on"] = false;
    sample["mining_control"] = control;
    const QJsonObject off{{"generated", "2026-12-06T15:19:35Z"}, {"sample", sample}};
    const QJsonObject pressed{{"t", "2026-12-06T15:00:00.000Z"}, {"kind", "mining_request"},
                              {"d", QJsonObject{{"on", false}, {"by", "device card"}}}};
    found = findings(off, {pressed});
    CHECK(found.problems.isEmpty());
    CHECK(found.notes.value(0).contains("Mining is OFF since 2026-12-06 15:00 UTC (requested by: device card)"));
    const QJsonObject exited{{"t", "2026-12-06T15:10:00.000Z"}, {"kind", "miner_process"},
        {"d", QJsonObject{{"event", "exited"}, {"code", 3}, {"crashed", false}, {"stderr", "Traceback\nImportError: x"}}}};
    found = findings(off, {pressed, exited});
    CHECK(found.problems.value(0).contains("stopped by itself at 2026-12-06 15:10 UTC (exit code 3). Its last line: ImportError: x."));
    // Windows ends the program with an error code when OFF stops it.
    auto stopped = exited;
    auto detail = stopped.value("d").toObject();
    detail["asked_to_stop"] = true;
    stopped["d"] = detail;
    found = findings(off, {pressed, stopped});
    CHECK(found.problems.isEmpty() && found.notes.value(0).contains("Mining is OFF since 2026-12-06 15:00 UTC"));
    // An empty report must not invent anything.
    CHECK(findings({}, {}).problems.isEmpty());
}

void archives()
{
    QByteArray large;
    for (int index = 0; index < 20000; ++index) large += "line " + QByteArray::number(index) + '\n';
    const auto archive = zipArchive({{"SUMMARY.txt", "hello"}, {"logs/a.txt", large}, {"empty.txt", {}}});
    CHECK(archive.startsWith("PK") && archive.size() < large.size());
    const auto entries = readZipArchive(archive);
    CHECK(entries.size() == 3);
    CHECK(entries.value(0).name == "SUMMARY.txt" && entries.value(0).data == "hello" && entries.value(1).data == large);
    CHECK(readZipArchive(archive.left(archive.size() / 2)).isEmpty() && readZipArchive("PK").isEmpty() && readZipArchive({}).isEmpty());
    auto damaged = archive;
    damaged[archive.size() / 2] = char(damaged[archive.size() / 2] ^ 0x55);
    CHECK(readZipArchive(damaged).isEmpty());
}

void minerFolder()
{
    QTemporaryDir folder;
    const auto request = QString("ab").repeated(32);
    const QJsonObject report{{"range", 270}, {"round", 5}, {"owner", "0014" + QString("cd").repeated(20)}, {"staged_parent", hexKey},
        {"early_pledge", QJsonObject{{"anchor", hexKey}, {"seal", "SECRETSEAL"}}}, {"early_opening", QJsonObject{{"x", "SECRETOPENING"}}},
        {"early_proof", "SECRETPROOF"}, {"salts", QJsonArray{"SECRETSALT"}}, {"early_answers", QJsonArray{"SECRETANSWER", QJsonValue{}}}};
    const QJsonObject delivery{{"gateway", "https://a.example:8443"}, {"payload", "SECRETPAYLOAD"}};
    const QJsonObject seen{{"host", "a.example"}, {"port", 8443}, {"route", "/v1/planned-work"}, {"http_status", 503}};
    const QJsonObject frame{{"file", "light_work_client.py"}, {"function", "_exchange_at"}, {"line", 46}};
    const QJsonObject failed{{"type", "_RetryableWorkResponse"}, {"retrying", true}, {"arguments", "SECRETARGUMENT"},
                             {"work_observation", seen}, {"frames", QJsonArray{frame}}};
    const QDir state(folder.path());
    CHECK(save(state.filePath("compact-audits/" + request + ".json"), QJsonDocument(report).toJson()));
    CHECK(save(state.filePath("compact-audits/" + QString("ef").repeated(32) + ".json"), "{broken"));
    CHECK(save(state.filePath("compact-audit-answers/x.json"), QJsonDocument(delivery).toJson()));
    CHECK(save(state.filePath("work-key.dpapi"), "SECRETKEY"));
    CHECK(save(state.filePath("supervisor/last-worker-failure.json"), QJsonDocument(failed).toJson()));
    const auto result = minerInventory(folder.path(), QDateTime::currentMSecsSinceEpoch());
    CHECK(!json(result.description).contains("SECRET"));
    const auto rows = result.description.value("pending_reports").toArray();
    QJsonObject row;
    for (const auto& value : rows)
        if (value.toObject().contains("ticket")) row = value.toObject();
    CHECK(rows.size() == 2);
    CHECK(row.value("ticket") == "271" && row.value("stage") == "waiting for audits" && row.value("missing") == "1 of 2 audits");
    CHECK(result.description.value("audits_waiting_for_delivery").toArray().at(0).toObject().value("node") == "a.example");
    const auto failure = result.description.value("last_failure").toObject();
    CHECK(failure.value("node_request").toObject().value("http_status").toInt() == 503 && failure.value("retrying").toBool());
    CHECK(failure.value("where").toArray().at(0) == "light_work_client.py:46 _exchange_at");
    CHECK(result.identity.requests == QStringList{request} && result.identity.script.startsWith("0014"));
    CHECK(!minerInventory(folder.filePath("absent"), 0).description.value("available").toBool());

    // Every minute: names and dates only, whatever the files hold.
    const auto list = [&] { return minerListing(folder.path(), QDateTime::currentMSecsSinceEpoch()); };
    const auto listing = list();
    QStringList names;
    for (const auto& value : listing.value("report_files").toArray()) {
        const auto entry = value.toObject();
        names.append(entry.value("file").toString());
        CHECK(entry.size() == 2 && QDateTime::fromString(entry.value("changed").toString(), Qt::ISODate).isValid());
    }
    names.sort();
    CHECK(names == QStringList{"ababababab.json", "efefefefef.json"});
    CHECK(listing.value("audits_to_deliver").toInt() == 1 && !json(listing).contains("SECRET") && !json(listing).contains("271"));
    CHECK(listing.value("last_failure").toObject().value("type") == "_RetryableWorkResponse");
    CHECK(!minerListing(folder.filePath("absent"), 0).value("available").toBool());
#ifdef Q_OS_WIN
    {
        // A file that cannot be opened is listed all the same.
        const auto path = state.filePath("compact-audits/" + request + ".json");
        const auto native = QDir::toNativeSeparators(path).toStdWString();
        const auto locked = CreateFileW(native.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        CHECK(locked != INVALID_HANDLE_VALUE);
        CHECK(list().value("report_files").toArray().size() == 2);
        CloseHandle(locked);
        // The miner replaces its file meanwhile: an open file would refuse it, and stop the miner.
        std::atomic<bool> stop{false};
        std::atomic<int> lists{0};
        std::thread reader([&] {
            while (!stop) {
                minerListing(folder.path(), 0);
                ++lists;
            }
        });
        const auto fresh = state.filePath("compact-audits/new.tmp");
        const auto freshNative = QDir::toNativeSeparators(fresh).toStdWString();
        while (lists == 0) std::this_thread::yield();
        int refusedReplacements = 0;
        for (int index = 0; index < 300; ++index) {
            CHECK(save(fresh, "{}"));
            refusedReplacements += !MoveFileExW(freshNative.c_str(), native.c_str(), MOVEFILE_REPLACE_EXISTING);
        }
        stop = true;
        reader.join();
        CHECK(refusedReplacements == 0 && lists > 1);
        CHECK(save(path, QJsonDocument(report).toJson()));
    }
#endif

    // The network's own view of these reports.
    const QJsonObject mine{{"request", request}, {"ticket_number", "271"}, {"state", "submitted_pending_audits"}, {"miner_script", "x"}};
    const QJsonObject other{{"request", hexKey}, {"ticket_number", "9"}, {"state", "open"}, {"miner_script", "someone else"}};
    const QJsonObject job{{"state", "assigned"}, {"actor", "someone"}, {"deadline_time", 7200}};
    const QJsonObject audits{{"request_id", request}, {"jobs", QJsonArray{job}}};
    const QJsonObject view{{"state", QJsonObject{{"leases", QJsonArray{mine, other}}}}, {"audits", QJsonArray{audits}}};
    const auto own = ownReports({{"schema", "PGN_LIGHT_WORK_VIEW_V1"}, {"view", view}}, result.identity, 0);
    CHECK(own.size() == 1 && own.at(0).toObject().value("ticket") == "271" && !json(own).contains("someone"));
    CHECK(own.at(0).toObject().value("audits").toArray().at(0).toObject().value("deadline_in_min").toInt() == 120);
    CHECK(witnessScript("bc1qw508d6qejxtdg4y5r3zarvary0c5xw7kv8f3t4") == "0014751e76e8199196d454941c45d1b3a323f1433bd6");
    CHECK(witnessScript("not an address").isEmpty());
}

const QByteArray testCertificate = "-----BEGIN CERTIFICATE-----\n"
    "MIIBhjCCASugAwIBAgIUCbrfjJjV/a+njh2ilUqKq8f2hBowCgYIKoZIzj0EAwIw\n"
    "HzEdMBsGA1UEAwwUUEdOIGRpYWdub3N0aWNzIHRlc3QwIBcNMjYxMjA2MjE1NzA0\n"
    "WhgPMjEyNjExMTIyMTU3MDRaMB8xHTAbBgNVBAMMFFBHTiBkaWFnbm9zdGljcyB0\n"
    "ZXN0MFkwEwYHKoZIzj0CAQYIKoZIzj0DAQcDQgAE4+CjDX/D/j8RJoZAaN26gSdo\n"
    "G9pWgxP4ZbQ4s51pPKi9QBACPl2luNnNH0KJhzkfUz2EMY8njcu5LQOAiS81k6ND\n"
    "MEEwDwYDVR0RBAgwBocEfwAAATAPBgNVHRMBAf8EBTADAQH/MB0GA1UdDgQWBBSm\n"
    "C5tJWIM5AjpjUuvYW5K5KiVcmDAKBggqhkjOPQQDAgNJADBGAiEA+rQFandzRQ/I\n"
    "oHEGC9kjLIR2AscLoIZlqMxrAwY0xiwCIQC1pNPZnsRWeImFe3sT3g8Xx+Kkfcmj\n"
    "hOyYnRfjjbzAQg==\n"
    "-----END CERTIFICATE-----\n";
// Generated for this test and used nowhere else.
const QByteArray testKey = "-----BEGIN PRIVATE " "KEY-----\n"
    "MIGHAgEAMBMGByqGSM49AgEGCCqGSM49AwEHBG0wawIBAQQgfSyhtVnBQTaIjq30\n"
    "FKpkvLNGt7A0uwF4rbYXjGOQIZGhRANCAATj4KMNf8P+PxEmhkBo3bqBJ2gb2laD\n"
    "E/hltDiznWk8qL1AEAI+XaW42c0fQomHOR9TPYQxjyeNy7ktA4CJLzWT\n"
    "-----END PRIVATE " "KEY-----\n";

void nodeTests()
{
    const QSslCertificate certificate(testCertificate);
    const QSslKey key(testKey, QSsl::Ec);
    CHECK(!certificate.isNull() && !key.isNull());
    QSslServer server;
    auto tls = QSslConfiguration::defaultConfiguration();
    tls.setLocalCertificate(certificate);
    tls.setPrivateKey(key);
    tls.setPeerVerifyMode(QSslSocket::VerifyNone);
    server.setSslConfiguration(tls);
    QByteArray statusLine = "200 OK", body;
    QStringList asked;
    QObject::connect(&server, &QTcpServer::pendingConnectionAvailable, &server, [&] {
        while (auto* socket = server.nextPendingConnection()) {
            QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            const auto serve = [&, socket] {
                if (!socket->peek(65536).contains("\r\n\r\n")) return;
                asked.append(QString::fromLatin1(socket->readAll().split('\r').first()));
                socket->write("HTTP/1.1 " + statusLine + "\r\nContent-Type: application/json\r\n"
                              "Date: Sun, 06 Dec 2026 15:19:35 GMT\r\nConnection: close\r\nContent-Length: " +
                              QByteArray::number(body.size()) + "\r\n\r\n" + body);
                socket->disconnectFromHost();
            };
            QObject::connect(socket, &QTcpSocket::readyRead, socket, serve);
            serve();
        }
    });
    CHECK(server.listen(QHostAddress::LocalHost));
    const auto pin = QCryptographicHash::hash(certificate.publicKey().toDer(), QCryptographicHash::Sha256).toHex();
    const auto ask = [&](const QList<Node>& nodes, const MinerIdentity& miner = {}) {
        NodeProbe probe;
        QJsonArray result;
        bool done = false;
        probe.probe(nodes, "genesis", miner, [&](const QJsonArray& value) {
            result = value;
            done = true;
        }, 4000);
        QElapsedTimer wait;
        wait.start();
        while (!done && wait.elapsed() < 10000) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        CHECK(done);
        return result;
    };
    const Node good{"main", QUrl(QStringLiteral("https://127.0.0.1:%1").arg(server.serverPort())), pin, {certificate}};
    const QJsonObject status{{"schema", "PGN_LIGHT_STATUS_V1"}, {"genesis", "genesis"}, {"head_height", 86}, {"head_hash", hexKey},
                             {"ready", true}, {"work_issuer_ready", false}};
    body = QJsonDocument(status).toJson();
    auto result = ask({good}).at(0).toObject();
    CHECK(result.value("ok").toBool() && result.value("height").toInt() == 86 && result.value("http_status").toInt() == 200);
    CHECK(result.value("identity_matches").toBool() && result.value("same_network").toBool());
    CHECK(result.value("work_issuer_ready") == QJsonValue(false) && result.contains("node_clock_ahead_s"));
    CHECK(result.value("certificate").toObject().value("days_left").toInteger() > 1000);
    CHECK(asked == QStringList{"GET /v1/status HTTP/1.1"});

    statusLine = "503 Service Unavailable";
    body = R"({"schema":"PGN_LIGHT_ERROR_V1","error":"core_unavailable"})";
    result = ask({good}).at(0).toObject();
    CHECK(!result.value("ok").toBool() && result.value("http_status").toInt() == 503 && result.value("node_error") == "core_unavailable");
    CHECK(result.value("error") == "HTTP 503");

    // Another key, an unknown certificate, a closed port: told apart, and nothing is sent to a stranger.
    asked.clear();
    auto stranger = good, unknown = good, closed = good;
    stranger.pin = QByteArray(64, 'a');
    unknown.authorities.clear();
    QTcpServer unused;
    CHECK(unused.listen(QHostAddress::LocalHost));
    closed.origin.setPort(unused.serverPort());
    unused.close();
    CHECK(ask({stranger}).at(0).toObject().value("error").toString().contains("not the configured node"));
    // A stranger's self-signed certificate is still refused when no authority is given.
    auto unknownStranger = unknown;
    unknownStranger.pin = QByteArray(64, 'a');
    result = ask({unknownStranger}).at(0).toObject();
    CHECK(!result.value("ok").toBool() && !result.value("certificate_errors").toArray().isEmpty());
    CHECK(asked.isEmpty());
    // The node's own self-signed certificate, without its authority (CO review, 7 Dec: "this computer"
    // failed 44 times out of 46): its pinned key recognises it, and its trust errors stay recorded,
    // apart from the refusals: NET-02 must not call this certificate "not accepted" (9 Dec).
    // The same holds for the reports read after the status.
    statusLine = "200 OK";
    body = QJsonDocument(status).toJson();
    result = ask({unknown}, MinerIdentity{{}, "0014aa"}).at(0).toObject();
    CHECK(!result.value("certificate_pinned_trust_errors").toArray().isEmpty());
    CHECK(!result.contains("certificate_errors"));
    CHECK(detail::Reader::nodeTrouble(result).cause != detail::Reader::Cause::Certificate);
    CHECK(result.value("ok").toBool() && result.value("identity_matches").toBool() && !result.contains("identity"));
    CHECK(result.contains("own_reports") && !result.contains("own_reports_error"));
    CHECK(asked == (QStringList{"GET /v1/status HTTP/1.1", "POST /v1/work-view HTTP/1.1"}));
    asked.clear();
    const auto both = ask({closed, stranger});
    CHECK(both.size() == 2 && !both.at(0).toObject().value("ok").toBool() && both.at(0).toObject().contains("error"));
    CHECK(asked.isEmpty());
    CHECK(ask({}).isEmpty());
}

void completeReport()
{
    QTemporaryDir folder;
    // The GPU went idle five minutes ago: a real idle GPU, not a short pause, whatever second the report is
    // built in (the report's time has no milliseconds; an event of this second made the test flaky).
    auto flight = options(folder.filePath("flight"));
    const auto idleAt = QDateTime::currentMSecsSinceEpoch() - 5 * 60000;
    flight.now = [idleAt] { return idleAt; };
    FlightRecorder recorder(flight);
    recorder.record("gpu", {{"state", "idle"}});
    CHECK(save(folder.filePath("debug.log"),
               "2026-12-06 peer 203.0.113.99 connected\n[my wallet] keypool added\n__cookie__:SECRETCOOKIE\n"));
    CHECK(save(folder.filePath("native-worker.log"), QByteArray("noise line\n").repeated(40000) +
               "{\"gpu_seconds\":19,\"counts\":[1,2],\"best\":\"SECRETGAP\"}\n{\"nonce\":\"SECRETNONCE\nfound gap 1030 at 150071750000000000001\n"
               "12 34 56 78 90 11 22 33 44 55\nTraceback: last line\n"));
    ReportInput input;
    input.capture = {{"samples", QJsonArray{testerReport().value("sample")}}, {"context", testerReport().value("context")}};
    input.engineError = "Diagnostic export was refused";
    input.role = "Light Miner";
    input.logs = {{"core-debug.txt", folder.filePath("debug.log")}, {"miner-engine.txt", folder.filePath("native-worker.log")},
                  {"absent.txt", folder.filePath("absent")}};
    input.disks = {{"data", folder.filePath("not/yet/there")}};
    input.programs = {{"this test", QCoreApplication::applicationFilePath()}, {"absent", folder.filePath("absent.exe")}};
    const auto entries = readZipArchive(buildReport(input, recorder));
    QHash<QString, QByteArray> files;
    for (const auto& entry : entries) files.insert(entry.name, entry.data);
    CHECK(entries.value(0).name == "SUMMARY.txt" && files.value("SUMMARY.txt").contains("Mining is ON but the GPU is idle"));
    CHECK(files.contains("README.txt") && files.contains("samples.json") && files.value("history.jsonl").contains("\"idle\""));
    const auto status = QJsonDocument::fromJson(files.value("status.json")).object();
    CHECK(status.value("samples_error") == "Diagnostic export was refused");
    CHECK(status.value("programs").toArray().size() == 2 && !status.value("system").toObject().value("system").toString().isEmpty());
    CHECK(!status.value("disks").toArray().isEmpty());
    const auto core = files.value("logs/core-debug.txt"), miner = files.value("logs/miner-engine.txt");
    CHECK(core.contains("connected") && !core.contains("203.0.113.99") && !core.contains("SECRETCOOKIE") && !core.contains("keypool"));
    CHECK(miner.startsWith("noise line\n") && miner.endsWith("Traceback: last line\n") && miner.size() <= 192 * 1024);
    CHECK(miner.contains("gpu_seconds") && !miner.contains("SECRET") && !miner.contains("15007175") && !miner.contains("56 78"));
    CHECK(!files.contains("logs/absent.txt"));
    // With the bundled exporter's own archive.
    const QJsonObject exported{{"tip_hash", hexKey}, {"path", "C:/Users/rob/x"}};
    input.engineArchive = zipArchive({{"diagnostics.json", QJsonDocument(exported).toJson()}, {"README.txt", "x"}});
    files.clear();
    for (const auto& entry : readZipArchive(buildReport(input, recorder))) files.insert(entry.name, entry.data);
    CHECK(files.contains("samples-README.txt") && !files.contains("samples.json"));
    CHECK(files.value("diagnostics.json").contains(hexKey.toUtf8()) && !files.value("diagnostics.json").contains("rob"));
    CHECK(files.value("README.txt").contains("WHAT IS NEVER INSIDE"));
}

// The checks of the Diagnostic tab (study of 9 Dec 2026, step 1): one data set per failure on Alex's list.
Check checkOf(const QList<Check>& list, const QString& id)
{
    for (const auto& c : list)
        if (c.id == id) return c;
    return {};
}

int problems(const QList<Check>& list) { return countChecks(list).problem; }

QJsonObject computing(QJsonObject report)
{
    auto sample = report.value("sample").toObject();
    setTicket(sample, "Searching", "search", "301");
    setGpuLoad(sample, 99);
    report["sample"] = sample;
    return report;
}

QJsonObject fullNode(QJsonObject report, const QJsonObject& network)
{
    report["role"] = "Full Node";
    auto sample = report.value("sample").toObject();
    auto net = sample.value("network").toObject();
    for (auto item = network.begin(); item != network.end(); ++item) net.insert(item.key(), item.value());
    sample["network"] = net;
    report["sample"] = sample;
    return report;
}

QJsonObject withControl(QJsonObject report, const QString& stage, const QString& detail)
{
    auto sample = report.value("sample").toObject();
    auto control = sample.value("mining_control").toObject();
    control["stage"] = stage;
    control["detail"] = detail;
    sample["mining_control"] = control;
    report["sample"] = sample;
    return report;
}

void settledReportDiagnostics()
{
    QTemporaryDir folder;
    const auto now = QDateTime::currentMSecsSinceEpoch();
    const auto reportPath = [&](int number) {
        return folder.filePath(QStringLiteral("compact-audits/%1.json").arg(number, 64, 16, QLatin1Char('0')));
    };
    const auto writeReport = [&](int number, bool paid, qint64 pendingSince = 0) {
        QJsonObject report{{"range", number - 1}, {"round", 1}};
        if (paid) {
            QJsonObject payment{{"first_seen_height", 42}};
            if (number % 3 == 0) payment.insert("block", QString(64, 'a'));
            else if (number % 3 == 1) payment.insert("settlement_block", QString(64, 'a'));
            else payment.insert("settlement_block", QJsonValue::Null);
            report.insert("retained_payment", payment);
        }
        if (pendingSince) report.insert("pending_since_ms", pendingSince);
        return save(reportPath(number), QJsonDocument(report).toJson(QJsonDocument::Compact));
    };
    const auto readReport = [&] {
        auto report = testerReport();
        report["miner"] = minerInventory(folder.path(), now).description;
        return report;
    };

    CHECK(writeReport(1, false, now - 45 * 60000));
    CHECK(writeReport(2, false) && writeReport(3, false));
    for (int number = 4; number <= 71; ++number) CHECK(writeReport(number, true));

    auto report = readReport();
    const auto miner = report.value("miner").toObject();
    CHECK(miner.value("pending_reports").toArray().size() == 3);
    CHECK(miner.value("retained_paid_reports").toArray().size() < 68);
    const auto watch = checkOf(runChecks(report, {}), "TIX-03");
    CHECK(watch.state == CheckState::Watch && watch.evidence.contains("3 report(s) waiting, the oldest 45 min old"));
    CHECK(watch.evidence.contains("68 paid report(s) kept"));
    auto summary = summaryText(report, {});
    CHECK(summary.contains("Reports waiting: 3 (oldest 45 min old). Paid and kept in case the chain reorganizes: 68"));
    CHECK(summary.contains("Pending report: ticket 1,") && !summary.contains("Pending report: ticket 71,"));

    CHECK(writeReport(71, false, now - 60 * 60000)); // The worker has reopened the report.
    CHECK(save(reportPath(70), "{\"retained_payment\":"));
    report = readReport();
    summary = summaryText(report, {});
    CHECK(summary.contains("Reports waiting: 4 (oldest 1 h 0 min old). Paid and kept in case the chain reorganizes: 66"));
    const auto reopened = checkOf(runChecks(report, {}), "TIX-03");
    CHECK(reopened.state == CheckState::Watch && reopened.evidence.contains("1 unreadable report(s)"));

    for (const int number : {1, 2, 3, 71}) CHECK(writeReport(number, true));
    CHECK(save(reportPath(69), "{\"range\":\"9223372036854775807\"}"));
    report = readReport();
    CHECK(summaryText(report, {}).contains("Reports waiting: count unavailable"));
    CHECK(checkOf(runChecks(report, {}), "TIX-03").state == CheckState::NotMeasured);
}

void checks()
{
    // Never green without a measurement.
    const auto empty = runChecks({}, {});
    CHECK(!empty.isEmpty() && countChecks(empty).ok == 0 && countChecks(empty).problem == 0);
    for (const auto& c : empty) CHECK(c.action.isEmpty() && (c.state != CheckState::NotMeasured || c.measuredAt == 0));

    // The tester's case: a Light Miner, ON, its GPU idle, nodes not tested.
    auto list = runChecks(testerReport(), {});
    CHECK(checkOf(list, "ENG-03").state == CheckState::Problem && checkOf(list, "ENG-03").evidence.contains("Mining is ON but the GPU is idle (0 %)"));
    CHECK(checkOf(list, "ENG-03").evidence.contains("nodes were not tested"));
    CHECK(checkOf(list, "NET-01").state == CheckState::NotMeasured && checkOf(list, "CHN-01").state == CheckState::NotApplicable);
    CHECK(checkOf(list, "UPD-01").state == CheckState::Ok && checkOf(list, "UPD-01").evidence.contains("ui 1.0.40"));
    CHECK(problems(list) == 1);
    for (const auto& c : list) CHECK(c.state != CheckState::NotMeasured || c.action.isEmpty());

    // PGN Core stopped: one red line, the rest waits for it.
    auto report = fullNode(testerReport(), {{"core_state", "stopped"}, {"peers", 0}});
    list = runChecks(report, {});
    CHECK(problems(list) == 1 && checkOf(list, "CHN-01").state == CheckState::Problem && checkOf(list, "CHN-01").action == "start_core");
    CHECK(checkOf(list, "NET-03").state == CheckState::Waiting && checkOf(list, "NET-03").dependsOn == "CHN-01");
    CHECK(checkOf(list, "ENG-03").state == CheckState::Waiting && checkOf(list, "ENG-03").dependsOn == "CHN-01");
    CHECK(checkOf(list, "NET-03").action.isEmpty());

    // The wrong chain (finding G): not called a silent Core any more, here or in SUMMARY.txt.
    report = computing(fullNode(testerReport(), {{"core_state", "rejected"}, {"peers", 4}, {"synchronizing", false}}));
    list = runChecks(report, {});
    CHECK(checkOf(list, "CHN-02").state == CheckState::Problem && checkOf(list, "CHN-02").evidence.contains("another chain"));
    CHECK(checkOf(list, "CHN-01").state == CheckState::Ok && checkOf(list, "CHN-03").dependsOn == "CHN-02" && problems(list) == 1);
    CHECK(findings(report, {}).problems.join('\n').contains("follows another chain"));
    CHECK(!findings(report, {}).problems.join('\n').contains("does not answer Horizon"));

    // No peers.
    list = runChecks(computing(fullNode(testerReport(), {{"core_state", "ready"}, {"peers", 0}, {"synchronizing", false}})), {});
    CHECK(checkOf(list, "NET-03").state == CheckState::Problem && checkOf(list, "NET-03").action == "reconnect_seed" && problems(list) == 1);

    // Not synchronised: waiting, not a problem.
    list = runChecks(computing(fullNode(testerReport(), {{"core_state", "ready"}, {"peers", 8}, {"synchronizing", true}})), {});
    CHECK(checkOf(list, "CHN-03").state == CheckState::Waiting && checkOf(list, "CHN-03").dependsOn.isEmpty() && problems(list) == 0);
    CHECK(checkOf(list, "ENG-03").state == CheckState::Ok && checkOf(list, "ENG-03").evidence.contains("ticket 301"));

    // The wallet: no mining identity.
    list = runChecks(withControl(testerReport(), "wallet_unavailable", "No receiving address"), {});
    CHECK(checkOf(list, "WAL-03").state == CheckState::Problem && checkOf(list, "WAL-03").action == "open_wallet" && problems(list) == 1);
    CHECK(checkOf(list, "ENG-02").dependsOn == "WAL-03" && checkOf(list, "ENG-03").dependsOn == "WAL-03");

    // The engine cannot start.
    list = runChecks(withControl(testerReport(), "prepare_failed", "Missing module"), {});
    CHECK(checkOf(list, "ENG-02").state == CheckState::Problem && checkOf(list, "ENG-02").evidence.contains("Mining cannot start"));
    CHECK(checkOf(list, "ENG-03").dependsOn == "ENG-02" && problems(list) == 1);

    // No graphics card.
    report = testerReport();
    auto sample = report.value("sample").toObject();
    sample["hardware"] = QJsonObject{{"devices", QJsonArray{}}, {"stale", false}};
    report["sample"] = sample;
    list = runChecks(report, {});
    CHECK(checkOf(list, "GPU-01").state == CheckState::Problem && checkOf(list, "GPU-01").action == "detect_gpu");

    // A ticket refused with HTTP 503: the network's side, nothing to change here; the idle GPU waits for it.
    report = testerReport();
    report["nodes"] = QJsonArray{node("a.example")};
    report["miner"] = QJsonObject{{"last_failure", QJsonObject{{"type", "WorkNotAssigned"}, {"recorded", "2026-12-06T15:17:00Z"},
                                                                {"node_request", QJsonObject{{"node", "a.example"}, {"http_status", 503}, {"request", "work"}}}}}};
    list = runChecks(report, {});
    CHECK(checkOf(list, "TIX-01").state == CheckState::Problem && checkOf(list, "TIX-01").cause == "the network");
    CHECK(checkOf(list, "TIX-01").evidence.contains("HTTP 503") && checkOf(list, "TIX-01").evidence.contains("nothing to change"));
    CHECK(checkOf(list, "ENG-03").state == CheckState::Waiting && checkOf(list, "ENG-03").dependsOn == "TIX-01" && problems(list) == 1);
    // The same refusal with HTTP 403: the version.
    auto refusal = report.value("miner").toObject();
    auto failure = refusal.value("last_failure").toObject();
    failure["node_request"] = QJsonObject{{"node", "a.example"}, {"http_status", 403}, {"request", "work"}};
    refusal["last_failure"] = failure;
    report["miner"] = refusal;
    list = runChecks(report, {});
    CHECK(checkOf(list, "TIX-01").cause == "the version" && checkOf(list, "TIX-01").action == "check_updates");
    // The live report knows the last failure only: the reports themselves are not measured, never green.
    CHECK(checkOf(list, "TIX-03").state == CheckState::NotMeasured && checkOf(list, "TIX-04").state == CheckState::NotMeasured);

    // An update left a component unidentified.
    report = computing(testerReport());
    sample = report.value("sample").toObject();
    auto software = sample.value("software").toObject();
    auto components = software.value("components").toArray();
    auto cpu = components[3].toObject();
    cpu["state"] = "unidentified";
    components[3] = cpu;
    software["components"] = components;
    sample["software"] = software;
    report["sample"] = sample;
    list = runChecks(report, {});
    CHECK(checkOf(list, "UPD-01").state == CheckState::Watch && checkOf(list, "UPD-01").evidence.contains("cpu"));

    // The clock, against the nodes.
    report = computing(testerReport());
    report["nodes"] = QJsonArray{node("a.example", {{"node_clock_ahead_s", 200}}), node("b.example", {{"node_clock_ahead_s", 210}})};
    list = runChecks(report, {});
    CHECK(checkOf(list, "SYS-01").state == CheckState::Problem && checkOf(list, "SYS-01").action == "open_date_time");
    report["nodes"] = QJsonArray{node("a.example", {{"node_clock_ahead_s", 20}}), node("b.example", {{"node_clock_ahead_s", 20}})};
    CHECK(checkOf(runChecks(report, {}), "SYS-01").state == CheckState::Watch);
    CHECK(checkOf(runChecks(report, {}), "NET-05").state == CheckState::Ok && checkOf(runChecks(report, {}), "TIX-01").state == CheckState::Ok);

    // A full disk.
    report = computing(testerReport());
    report["disks"] = QJsonArray{QJsonObject{{"free_gb", 0.4}}, QJsonObject{{"free_gb", 120.0}}};
    list = runChecks(report, {});
    CHECK(checkOf(list, "SYS-02").state == CheckState::Problem && checkOf(list, "SYS-02").evidence.contains("0.4 GB"));
    CHECK(checkOf(list, "SYS-02").action == "analyze_storage" && problems(list) == 1);

    // Every check carries its id, group and title; a wait names what it waits for, except a Core still starting.
    for (const auto& c : runChecks(fullNode(testerReport(), {{"core_state", "stopped"}}), {})) {
        CHECK(!c.id.isEmpty() && !c.title.isEmpty() && !QString(checkGroupName(c.group)).isEmpty());
        CHECK(c.state != CheckState::Waiting || !c.dependsOn.isEmpty());
    }
}

// The text for Discord (study of 9 Dec 2026, step 5): one message, nothing private.
void discordText()
{
    auto report = testerReport();
    report["nodes"] = QJsonArray{node("a.example"), node("b.example", {{"ok", false}, {"http_status", 503}})};
    const QJsonArray history{QJsonObject{{"t", "2026-12-06T15:07:35.000Z"}, {"kind", "gpu"}, {"d", QJsonObject{{"state", "idle"}}}},
                             QJsonObject{{"t", "2026-12-06T15:08:00.000Z"}, {"kind", "heartbeat"}}};
    const auto checks = runChecks(report, history);
    const auto text = discordReport(checks, report, history);
    CHECK(text.startsWith("**PGN Horizon health** · ref ") && text.size() < DiscordLimit);
    CHECK(text.contains("Light Miner · ui 1.0.40") && text.contains("✕ ENG-03"));
    CHECK(text.contains("a.example 90 ms h78") && text.contains("b.example HTTP 503"));
    CHECK(text.contains("15:07 gpu state=idle") && !text.contains("heartbeat"));
    CHECK(QRegularExpression("ref [0-9A-F]{4}-[0-9A-F]{4}").match(text).hasMatch());
    CHECK(reportReference(report) == reportReference(report));

    // 33 failing checks, each with private things in a long evidence: still one message, and nothing private.
    QList<Check> failing;
    for (int i = 0; i < 33; ++i) {
        Check c;
        c.id = QStringLiteral("TST-%1").arg(i, 2, 10, QLatin1Char('0'));
        c.state = CheckState::Problem;
        c.title = "A check that failed";
        c.evidence = QStringLiteral("Could not open D:\\Minage\\pgn\\data\\file%1.dat nor C:\\Users\\someone\\AppData\\x.log; peer 192.168.1.20 "
                                    "and 10.0.0.5 refused; card GPU-9b4a9af7-c0e9-a061-212b-9d31188a24ac; ").arg(i).repeated(3);
        failing << c;
    }
    const auto crowded = discordReport(failing, report, history);
    CHECK(crowded.size() < DiscordLimit);
    CHECK(crowded.contains("✕ TST-00") && crowded.contains("more line(s)"));
    CHECK(!QRegularExpression("\\b\\d{1,3}(\\.\\d{1,3}){3}\\b").match(crowded).hasMatch());
    CHECK(!crowded.contains(":\\") && !crowded.contains("someone") && !crowded.contains("Minage") && !crowded.contains("9b4a9af7"));
    CHECK(publicText("data in D:\\Minage\\pgn\\x.dat.") == "data in <local folder>.");
    CHECK(publicText("card GPU-9b4a9af7-c0e9-a061-212b-9d31188a24ac") == "card <gpu>");

    // Both failures have scrolled out of the six events by the time the miner asks for help.
    const QJsonObject crash{{"t", "2026-12-06T15:04:00Z"}, {"kind", "previous_session_crashed"},
        {"d", QJsonObject{{"crash_utc", "2026-12-06T15:03:00Z"},
                          {"detail", "exception code 0xc0000005 in PGN-Horizon.exe at +0x1234"}}}};
    const QJsonObject failure{{"type", "CalledProcessError"}, {"recorded", "2026-12-06T15:05:00Z"}, {"returncode", 1},
        {"where", QJsonArray{"desktop_light_worker.py:403 run_jobs", "desktop_light_worker.py:61 wait_for_engine_result"}},
        {"stderr", "private-worker-output"}};
    QJsonArray incidents{crash, QJsonObject{{"t", "2026-12-06T15:05:01Z"}, {"kind", "miner_failure"}, {"d", failure}}};
    for (int i = 0; i < 7; ++i)
        incidents.append(QJsonObject{{"t", "2026-12-06T15:06:00Z"}, {"kind", "chain_height"}, {"d", QJsonObject{{"height", 665 + i}}}});
    for (const auto& copy : {discordReport(checks, report, incidents), discordReport(failing, report, incidents)}) {
        CHECK(copy.size() < DiscordLimit);
        CHECK(copy.contains("15:03") && copy.contains("0xc0000005") && copy.contains("PGN-Horizon.exe") && copy.contains("+0x1234"));
        CHECK(copy.contains("15:05") && copy.contains("CalledProcessError") && copy.contains("returncode=1"));
        CHECK(copy.contains("desktop_light_worker.py:61") && !copy.contains("private-worker-output"));
    }

    // The failure file can outlive the history. Neither source may supply arbitrary text to the public copy.
    report["miner"] = QJsonObject{{"last_failure", failure}};
    CHECK(discordReport(checks, report, history).contains("desktop_light_worker.py:61"));
    QJsonArray later = incidents;
    later.append(QJsonObject{{"kind", "miner_failure"}, {"d", QJsonObject{{"type", "WorkServiceUnavailable"},
        {"recorded", "2026-12-06T16:07:00+01:00"}, {"retrying", true}, {"node_request", QJsonObject{{"http_status", 503}}}}}});
    later.append(QJsonObject{{"kind", "previous_session_crashed"}, {"d", QJsonObject{{"crash_utc", "2026-12-06T15:08:00.123Z"},
        {"detail", "unhandled C++ error code 0x00000000 in unknown at +0x0"}}}});
    const auto latest = discordReport(checks, report, later);
    CHECK(latest.contains("15:07") && latest.contains("HTTP 503") && latest.contains("retrying") && !latest.contains("CalledProcessError"));
    CHECK(latest.contains("15:08") && latest.contains("unhandled C++ error") && !latest.contains("0xc0000005"));
    const QJsonObject unsafe{{"type", "private-type"}, {"where", QJsonArray{"C:\\Users\\someone\\private-path.py:21 run"}},
        {"recorded", "2026-12-06T15:05:00Z"}, {"stderr", "private-worker-output"}};
    report["miner"] = QJsonObject{{"last_failure", unsafe}};
    const QJsonArray recent{QJsonObject{{"kind", "previous_session_crashed"}, {"d", QJsonObject{{"detail", "private-crash-text"}}}},
                            QJsonObject{{"kind", "miner_failure"}, {"d", unsafe}}};
    const auto safe = discordReport(checks, report, recent);
    CHECK(!safe.contains("private-") && !safe.contains("someone") && !safe.contains(":\\"));
    const QJsonArray unknown{QJsonObject{{"kind", "previous_session_crashed"}, {"d", QJsonObject{
        {"crash_utc", "2026-12-06T15:09:00Z"}, {"detail", "exception code 0xc0000005 in private-name.dll at +0x5678"}}}}};
    const auto withheld = discordReport(checks, report, unknown);
    CHECK(withheld.contains("0xc0000005") && withheld.contains("+0x5678") && !withheld.contains("private-"));
}

// The timeline (study of 9 Dec 2026, step 4): one sentence per kind, the tracks over two hours.
void timelineText()
{
    const auto at = [](const char* t, const char* kind, const QJsonObject& d = {}) {
        return QJsonObject{{"t", QString::fromLatin1(t)}, {"kind", QString::fromLatin1(kind)}, {"d", d}};
    };
    auto e = timelineEntry(at("2026-12-09T05:00:00.000Z", "mining_request_refused", {{"by", "device card"}, {"reason", "no receiving address"}}));
    CHECK(e.sentence == "Mining ON was refused · by device card · reason: no receiving address");
    CHECK(e.tone == TimelineTone::Problem && e.group == CheckGroup::Engine && e.detail.contains("no receiving address"));
    e = timelineEntry(at("2026-12-09T05:00:00.000Z", "resumed_from_sleep", {{"slept_s", 1320}}));
    CHECK(e.sentence == "The computer woke up after sleeping 22 min" && e.group == CheckGroup::System);
    // Who commanded a card is written in plain words, and no event shows the name a program gives it.
    e = timelineEntry(at("2026-12-26T05:00:00.000Z", "remote_order", {{"device", "GPU-9b4a9af7-c0e9"}, {"from", "Office"}, {"action", "stop after the ticket"}, {"done", true}}));
    CHECK(e.sentence == "Office asked card 9b4a9af7 to stop after the ticket: done" && e.tone == TimelineTone::Normal);
    e = timelineEntry(at("2026-12-26T05:00:00.000Z", "remote_order", {{"device", "GPU-9b4a9af7-c0e9"}, {"from", "Office"}, {"action", "start"}, {"done", false}, {"reason", "Remote access is off on that computer."}}));
    CHECK(e.sentence == "Office asked card 9b4a9af7 to start: not done \u00b7 Remote access is off on that computer." && e.tone == TimelineTone::Watch);
    CHECK(timelineEntry(at("2026-12-26T05:00:00.000Z", "public_name", {{"state", "unnamed"}})).sentence == "No public name chosen yet");
    CHECK(timelineEntry(at("2026-12-26T05:00:00.000Z", "some_new_event", {})).sentence == "Some new event");
    e = timelineEntry(at("2026-12-09T05:00:00.000Z", "chain_height", {{"height", 18430}, {"went_back_from", 18432}}));
    CHECK(e.sentence == "The chain went back from 18 432 to 18 430" && e.tone == TimelineTone::Watch);
    e = timelineEntry(at("2026-12-09T05:00:00.000Z", "chain_height", {{"height", 18433}, {"after_s", 150}}));
    CHECK(e.sentence == "Chain height 18 433 (after 3 min)" && e.tone == TimelineTone::Normal);
    e = timelineEntry(at("2026-12-09T05:00:00.000Z", "node", {{"host", "b.example"}, {"ok", false}, {"http_status", 503}}));
    CHECK(e.sentence == "Node b.example does not answer · HTTP 503" && e.tone == TimelineTone::Problem && e.group == CheckGroup::Network);
    e = timelineEntry(at("2026-12-09T05:00:00.000Z", "gpu", {{"device", "RTX 3080"}, {"state", "idle"}, {"percent", 2}}));
    CHECK(e.sentence == "RTX 3080 went idle (2 %) while mining was ON" && e.group == CheckGroup::Gpu);
    e = timelineEntry(at("2026-12-09T05:00:00.000Z", "nodes_agree", {{"same_height", true}, {"same_chain", false}}));
    CHECK(e.sentence == "The nodes follow different chains" && e.tone == TimelineTone::Problem);
    e = timelineEntry(at("2026-12-09T05:00:00.000Z", "checks", {{"problem", 1}, {"watch", 2}, {"ok", 20}}));
    CHECK(e.sentence == "Checks: 1 problem(s), 2 to watch, 20 OK" && e.tone == TimelineTone::Problem);
    CHECK(timelineEntry(at("2026-12-09T05:00:00.000Z", "miner_pending",
                          {{"reports", QJsonArray{"fixture.json of 2026-12-09T05:00:00Z"}}, {"audits_to_deliver", 2}}))
              .sentence == QStringLiteral("Report and receipt files seen: 1 · audits to deliver: 2"));
    const auto paid = QStringLiteral("Gold report paid in a block · kept in case the chain reorganizes");
    e = timelineEntry(at("2026-12-09T05:00:00.000Z", "miner_report", {{"message", paid}}));
    CHECK(e.group == CheckGroup::Tickets && e.tone == TimelineTone::Normal && e.sentence == paid);
    const auto reopened = QStringLiteral("Gold payment left the active chain · report waiting again");
    e = timelineEntry(at("2026-12-09T05:00:00.000Z", "miner_message", {{"message", reopened}}));
    CHECK(e.group == CheckGroup::Tickets && e.tone == TimelineTone::Watch && e.sentence == reopened);
    // An unknown kind is shown as it is, cleaned.
    e = timelineEntry(at("2026-12-09T05:00:00.000Z", "something_new", {{"peer", "203.0.113.99"}, {"cookie", "SECRET"}}));
    CHECK(e.sentence == "Something new" && !e.detail.contains("203.0.113.99") && !e.detail.contains("SECRET"));
    CHECK(timelineEntry(at("2026-12-09T05:00:00.000Z", "miner_message", {{"message", "peer 192.168.1.4 failed"}})).sentence.indexOf("192.168") < 0);

    const QJsonArray history{at("2026-12-09T05:00:00.000Z", "session_start"), at("2026-12-09T05:01:00.000Z", "heartbeat"), at("2026-12-09T05:01:30.000Z", "interface_work"),
                             at("2026-12-09T05:02:00.000Z", "disk_space", {{"free_gb", 3.2}})};
    const auto list = timeline(history);
    CHECK(list.size() == 2 && list[0].kind == "disk_space" && list[0].tone == TimelineTone::Watch && list[1].sentence == "Horizon started");
    CHECK(timeline(history, 1).size() == 1);

    // Tracks over 2 h in 48 slices of 2.5 min. Node a fails at 04:10 and stays failed while node b answers.
    const auto now = QDateTime::fromString("2026-12-09T06:00:00.000Z", Qt::ISODateWithMs).toMSecsSinceEpoch();
    QJsonArray events{at("2026-12-09T03:00:00.000Z", "core", {{"core_state", "ready"}, {"peers", 3}})};
    for (int minute = 0; minute < 120; ++minute) {
        if (minute >= 30 && minute < 40) continue;  // Horizon was not running.
        const auto time = QDateTime::fromMSecsSinceEpoch(now - (120 - minute) * 60000).toUTC().toString(Qt::ISODateWithMs).toLatin1();
        events.append(at(time.constData(), "heartbeat"));
        if (minute == 10) events.append(at(time.constData(), "node", {{"host", "a.example"}, {"ok", false}}));
        if (minute == 11) events.append(at(time.constData(), "node", {{"host", "b.example"}, {"ok", true}}));
        if (minute == 60) events.append(at(time.constData(), "node", {{"host", "a.example"}, {"ok", true}}));
        if (minute == 90) events.append(at(time.constData(), "mining_request_refused", {{"by", "test"}}));
    }
    const auto tracks = timelineTracks(events, now);
    CHECK(tracks.core.size() == 48 && tracks.nodes.size() == 48);
    CHECK(tracks.nodes[2] == 0 && tracks.nodes[4] == 2 && tracks.nodes[10] == 2);  // a.example failing, b answering
    CHECK(tracks.nodes[12] == -1 && tracks.core[13] == -1);                              // not observing 04:30-04:40
    CHECK(tracks.nodes[25] == 0 && tracks.core[25] == 0);                                // a.example back at 05:00
    CHECK(tracks.mining[36] == 2 && tracks.mining[37] == 0);                             // a one-off refusal
}

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    if (argc == 3 && QByteArray(argv[1]) == "--crash") {
        // A deliberate crash of this test program, to check the marker it leaves.
#ifdef Q_OS_WIN
        SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
#endif
        installCrashMarker(QString::fromLocal8Bit(argv[2]));
        *reinterpret_cast<volatile int*>(quintptr(16)) = 1;
    }
    if (argc == 3 && QByteArray(argv[1]) == "--throw") {
#ifdef Q_OS_WIN
        SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
#endif
        installCrashMarker(QString::fromLocal8Bit(argv[2]));
        QTimer::singleShot(0, &app, [] { throw std::runtime_error("nobody catches this one"); });
        return app.exec();
    }
    redaction();
    transitions();
    rateLimit();
    rotation();
    damagedFiles();
    crashMarker();
    fullDisk();
    clocks();
    observing();
    summaries();
    checks();
    discordText();
    {
        // Step 7d: Windows Defender's events, read as a pure function; the path never leaves, the program name does.
        const auto event = [](int id, const QString& path) {
            return QStringLiteral("<Event><System><EventID>%1</EventID><TimeCreated SystemTime='2026-12-09T04:12:33.1234567Z'/></System>"
                                  "<EventData><Data Name='Threat Name'>Trojan:Win32/Wacatac.B!ml</Data><Data Name='Path'>%2</Data>"
                                  "</EventData></Event>").arg(id).arg(path);
        };
        auto found = defenderDetection(event(1116, "file:_C:\\Users\\someone\\PGN\\bundle\\light\\pgn-light-worker.exe; process:_pid:42"));
        CHECK(found.value("program") == "pgn-light-worker.exe" && found.value("id") == 1116 && found.value("utc") == "2026-12-09T04:12:33Z");
        CHECK(found.value("threat") == "Trojan:Win32/Wacatac.B!ml" && !QJsonDocument(found).toJson().contains("someone"));
        CHECK(defenderDetection(event(1116, "file:_C:\\Games\\other.exe")).isEmpty());
        CHECK(defenderDetection(event(5007, "file:_C:\\PGN\\pgn-core.exe")).isEmpty());
        auto report = testerReport();
        CHECK(checkOf(runChecks(report, {}), "SYS-04").state == CheckState::NotMeasured);
        report["antivirus"] = QJsonObject{{"read", false}};
        CHECK(checkOf(runChecks(report, {}), "SYS-04").evidence.startsWith("The Windows Defender log could not be read"));
        report["antivirus"] = QJsonObject{{"read", true}, {"hours", 48}, {"detections", QJsonArray{}}};
        CHECK(checkOf(runChecks(report, {}), "SYS-04").state == CheckState::Ok);
        report["antivirus"] = QJsonObject{{"read", true}, {"hours", 48}, {"detections", QJsonArray{found}}};
        const auto sys = checkOf(runChecks(report, {}), "SYS-04");
        CHECK(sys.state == CheckState::Problem && sys.evidence.startsWith("Windows Defender detected pgn-light-worker.exe at 04:12 UTC"));
        CHECK(sys.action.isEmpty());
        // An old detection never hides a healthy engine.
        CHECK(checkOf(runChecks(report, {}), "ENG-01").state != CheckState::Waiting);
    }
    {
        // Step 7a: the wallets in counts and yes/no; the missing identity waits for the unloaded wallet.
        auto report = computing(fullNode(testerReport(), {{"core_state", "ready"}, {"peers", 5}, {"synchronizing", false}}));
        CHECK(checkOf(runChecks(report, {}), "WAL-01").state == CheckState::NotMeasured);
        report["wallets"] = QJsonObject{{"ready", true}, {"listed", 2}, {"loaded", 1}, {"service_named", true}, {"service_loaded", true},
                                        {"service_listed", true}, {"folder_exists", true}};
        auto list = runChecks(report, {});
        CHECK(checkOf(list, "WAL-01").state == CheckState::Ok && checkOf(list, "WAL-02").state == CheckState::Ok);
        CHECK(checkOf(list, "WAL-02").evidence == "The folder exists and lists 2 wallet(s), the service wallet among them.");
        auto unloaded = withControl(report, "waiting_wallet", "no receiving address");
        auto wallets = unloaded.value("wallets").toObject();
        wallets["service_loaded"] = false;
        wallets["loaded"] = 0;
        unloaded["wallets"] = wallets;
        list = runChecks(unloaded, {});
        CHECK(checkOf(list, "WAL-01").state == CheckState::Problem && checkOf(list, "WAL-01").action == "open_wallet");
        CHECK(checkOf(list, "WAL-03").state == CheckState::Waiting && checkOf(list, "WAL-03").dependsOn == "WAL-01");
        wallets["service_loaded"] = true;
        wallets["service_listed"] = false;
        wallets["folder_exists"] = false;
        report["wallets"] = wallets;
        CHECK(checkOf(runChecks(report, {}), "WAL-02").state == CheckState::Problem);
        report["wallets"] = QJsonObject{{"ready", false}};
        CHECK(checkOf(runChecks(report, {}), "WAL-02").evidence == "PGN Core has not listed its wallets yet.");
    }
    {
        // Step 7b: the listening port and the Core's view of the clock, from the getpeerinfo PGN Core already answers.
        auto report = computing(fullNode(testerReport(), {{"core_state", "ready"}, {"peers", 5}, {"synchronizing", false}}));
        report["nodes"] = QJsonArray{node("a.example", {{"node_clock_ahead_s", 2}})};
        auto list = runChecks(report, {});
        CHECK(checkOf(list, "NET-04").state == CheckState::NotMeasured);
        const auto withPeers = [&](int inbound, const QJsonValue& offset) {
            QJsonObject call{{"method", "getpeerinfo"}, {"outcome", "ok"}, {"peers", 5}, {"peers_inbound", inbound}};
            if (!offset.isNull()) call["peer_time_offset_s"] = offset;
            auto context = report.value("context").toObject();
            context["core_rpc_history"] = QJsonArray{QJsonObject{{"method", "getblockchaininfo"}}, call};
            auto copy = report;
            copy["context"] = context;
            return copy;
        };
        list = runChecks(withPeers(2, 3), {});
        CHECK(checkOf(list, "NET-04").state == CheckState::Ok && checkOf(list, "NET-04").evidence.startsWith("2 incoming connection(s)"));
        CHECK(checkOf(list, "SYS-01").evidence.contains(", 3 s for PGN Core's peers"));
        list = runChecks(withPeers(0, QJsonValue{}), {});
        CHECK(checkOf(list, "NET-04").state == CheckState::Watch && checkOf(list, "NET-04").evidence.contains("does not help new nodes join"));
#ifdef Q_OS_WIN
        CHECK(checkOf(list, "NET-04").action == "allow_peer_port");
#else
        CHECK(checkOf(list, "NET-04").action.isEmpty());
#endif
        {
            // The elevated firewall command: cmd strips the first and last quote of the line, so it must be
            // /s /c "<line>" (Fable, 9 Dec: the /c form lost netsh's quote and ran nothing).
            const auto command = pgn::app::peerPortFirewallCommand(31569, "C:\\Windows\\System32");
            CHECK(command.startsWith("/s /c \"\"C:\\Windows\\System32\\netsh.exe\" advfirewall"));
            CHECK(command.endsWith("localport=31569 profile=any\""));
#ifdef Q_OS_WIN
            // Run for real with a harmless stand-in for netsh: "<system>\cmd.exe" /c echo, by its quoted full path.
            wchar_t system[MAX_PATH]{};
            const auto length = GetSystemDirectoryW(system, MAX_PATH);
            const auto folder = QString::fromWCharArray(system, int(length));
            auto line = pgn::app::peerPortFirewallCommand(31569, folder);
            line.replace(QStringLiteral("\"%1\\netsh.exe\"").arg(folder), QStringLiteral("\"%1\\cmd.exe\" /c echo").arg(folder));
            QProcess shell;
            shell.setProgram(folder + "\\cmd.exe");
            shell.setNativeArguments(line);
            shell.setWorkingDirectory(folder);
            shell.start();
            CHECK(shell.waitForFinished(10000) && shell.exitCode() == 0);
            CHECK(QString::fromLocal8Bit(shell.readAllStandardOutput()).contains(
                "advfirewall firewall add rule name=\"PGN Horizon peers (TCP 31569)\" dir=in action=allow protocol=TCP localport=31569 profile=any"));
#endif
        }
        // No PGN node measured the clock: the Core's peers did.
        auto alone = withPeers(1, 200);
        alone.remove("nodes");
        list = runChecks(alone, {});
        CHECK(checkOf(list, "SYS-01").state == CheckState::Problem && checkOf(list, "SYS-01").evidence.startsWith("200 s late as PGN Core's peers see it"));
        // Light Miner: not concerned.
        CHECK(checkOf(runChecks(testerReport(), {}), "NET-04").state == CheckState::NotApplicable);
    }
    {
        // Step 7e: several volumes; the line names the fullest by what it holds.
        auto report = testerReport();
        report["disks"] = QJsonArray{QJsonObject{{"label", "Horizon data + Horizon programs"}, {"free_gb", 120.0}},
                                     QJsonObject{{"label", "Mining engine"}, {"free_gb", 3.2}}};
        const auto disk = checkOf(runChecks(report, {}), "SYS-02");
        CHECK(disk.state == CheckState::Watch && disk.evidence.startsWith("Lowest free space: 3.2 GB (Mining engine) on 2 disk(s)"));
    }
    timelineText();
    archives();
    minerFolder();
    settledReportDiagnostics();
    nodeTests();
    completeReport();
    if (!failures) std::cout << "diagnostics: all checks passed\n";
    return failures ? 1 : 0;
}
