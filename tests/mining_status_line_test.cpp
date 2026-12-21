// Walks through every mining state that can stop or delay the work and checks the
// one line that the ticket rail shows for it.
#include "ui/mining_attention_status.h"
#include "ui/mining_startup_status.h"
#include "ui/mining_ticket_progress.h"

#include <QApplication>
#include <QImage>
#include <iostream>

using namespace pgn::ui;

static int failed = 0;
static void check(bool condition, const QString& what)
{
    if (condition) return;
    ++failed;
    std::cout << "FAIL " << what.toStdString() << std::endl;
}

struct Case {
    const char* phase;
    const char* message;
    const char* stage;
    const char* startup;
    const char* line; // Empty: an ordinary state with its ordinary caption.
};

static const Case cases[] = {
    // Ordinary states.
    {"Searching", "Light Miner calculating the ticket", "ready", "", ""},
    {"Searching", "Gold audit needs attention", "gpu_unavailable", "Local runtime discovery/preparation timed out", ""},
    {"Paused", "Light Miner stopped", "ready", "", ""},
    {"Paused", "Light Miner ready to start", "monitor_only", "GPU telemetry from WIZZ · monitor only", ""},
    {"Starting", "Starting Light Miner", "ready", "", ""},
    {"Starting", "Light Miner preparing the ticket", "ready", "", ""},
    {"Report ready", "Light Miner report received by the full node", "ready", "", ""},
    {"Stopping", "Finishing the current Light Miner step", "ready", "", ""},
    {"Paused", "", "preparing", "Checking the local mining controller and GPU files", "Checking the GPU"},
    // The miner or its link stopped and starts again by itself.
    {"Restarting", "GPU engine crashed · retrying in 2 s", "ready", "", "GPU engine crashed · retrying in 2 s"},
    {"Restarting", "GPU engine crashed · retrying in 4 s (2)", "ready", "", "GPU engine crashed · retrying in 4 s (2)"},
    {"Restarting", "WIZZ link lost · retrying in 2 s", "ready", "", "WIZZ link lost · retrying in 2 s"},
    {"Restarting", "WIZZ link lost · retrying in 2 s", "gpu_unavailable", "WIZZ not responding", "WIZZ link lost · retrying in 2 s"},
    {"Reconnecting", "WIZZ not responding · retrying in 8 s", "ready", "", "WIZZ not responding · retrying in 8 s"},
    {"Restarting", "Out of memory · retrying in 60 s (9)", "ready", "", "Out of memory · retrying in 60 s (9)"},
    {"Restarting", "Miner crashed (0xC0000005) · retrying in 2 s", "ready", "", "Miner crashed (0xC0000005) · retrying in 2 s"},
    {"Restarting", "Miner stopped (code 7) · retrying in 2 s", "ready", "", "Miner stopped (code 7) · retrying in 2 s"},
    {"Restarting", "Miner file missing · retrying in 2 s", "ready", "", "Miner file missing · retrying in 2 s"},
    {"Restarting", "Gateway refused the request · retrying in 2 s", "ready", "", "Gateway refused the request · retrying in 2 s"},
    {"Disconnected", "Computing", "ready", "", "Miner link lost · retrying"},
    {"Reconnecting", "Reconnecting · saved ticket retained", "ready", "", "Miner link lost · retrying"},
    {"Needs attention", "Light Miner needs attention · WIZZ refused the key", "ready", "", "WIZZ refused the key"},
    // Every failure that the worker can report.
    {"Needs attention", "Light Miner needs attention", "ready", "", "Miner stopped without giving a reason"},
    {"Needs attention", "", "ready", "", "Miner stopped without giving a reason"},
    {"Needs attention", "unavailable", "ready", "", "Miner stopped without giving a reason"},
    {"Needs attention", "Light Miner needs attention · CalledProcessError", "ready", "", "GPU engine crashed"},
    {"Needs attention", "Light Miner needs attention · TimeoutExpired", "ready", "", "GPU engine not responding"},
    {"Needs attention", "Light Miner needs attention · WorkConnectionError", "ready", "", "Gateway refused the request"},
    {"Needs attention", "Light Miner needs attention · WorkServiceUnavailable", "ready", "", "Work request failed · see Diagnostics"},
    {"Needs attention", "Light Miner needs attention · Check this computer's clock · ticket starts later", "ready", "", "Check this computer's clock · ticket starts later"},
    {"Needs attention", "Light Miner needs attention · Saved ticket not confirmed · checking again", "ready", "", "Saved ticket not confirmed · checking again"},
    {"Starting", "Waiting for Gold Work · Node is syncing · waiting · retrying automatically", "ready", "", "Node is syncing · waiting"},
    {"Starting", "Waiting for Gold Work · Gateway not reachable · retrying automatically", "ready", "", "Gateway not reachable"},
    {"Needs attention", "Light Miner needs attention · WorkHeadChanged", "ready", "", "New block · updating work"},
    {"Needs attention", "Light Miner needs attention · WorkPlanInactive", "ready", "", "No ticket plan at this block"},
    {"Needs attention", "Light Miner needs attention · WorkConfirmedReportMismatch", "ready", "", "Gateway confirmed another report"},
    {"Needs attention", "Light Miner needs attention · WorkReceiptRejected", "ready", "", "Gateway refused the audit receipt"},
    {"Needs attention", "Light Miner needs attention · WorkAuditPoolUnavailable", "ready", "", "Gateway refused the audit request"},
    {"Needs attention", "Light Miner needs attention · WorkRoundAlreadyAudited", "ready", "", "Ticket already audited"},
    {"Needs attention", "Light Miner needs attention · The Gold plan has no assignment for this wallet and round", "ready", "", "No ticket for this wallet yet"},
    {"Needs attention", "Light Miner needs attention · SessionControllerBusy", "ready", "", "Another miner is already running"},
    {"Needs attention", "Light Miner needs attention · PermissionError", "ready", "", "File access refused"},
    {"Needs attention", "Light Miner needs attention · FileNotFoundError", "ready", "", "A miner file is missing"},
    {"Needs attention", "Light Miner needs attention · OSError", "ready", "", "File or disk error"},
    {"Needs attention", "Light Miner needs attention · OperationalError", "ready", "", "Local database error"},
    {"Needs attention", "Light Miner needs attention · KeyError", "ready", "", "Miner error: KeyError"},
    {"Needs attention", "Light Miner needs attention · ValueError", "ready", "", "Miner error: ValueError"},
    {"Needs attention", "Light Miner needs attention · TypeError", "ready", "", "Miner error: TypeError"},
    {"Needs attention", "Light Miner needs attention · MemoryError", "ready", "", "Out of memory"},
    {"Needs attention", "Light Miner needs attention · The Gold gateway is not configured", "ready", "", "No gateway configured"},
    {"Needs attention", "Light Miner needs attention · Set up the protected wallet from Horizon's Wallet tab", "ready", "", "No wallet: open the Wallet tab"},
    {"Needs attention", "Mining needs attention · Light Miner needs attention", "ready", "", "Miner stopped without giving a reason"},
    {"Needs attention", "Light Miner could not record the stop request", "ready", "", "Stop request could not be saved"},
    {"Needs attention", "Gold audit needs attention", "ready", "", "Audit could not be prepared"},
    {"Needs attention", "Report staged. Gold proof needs attention.", "ready", "", "Gold proof could not be built"},
    {"Needs attention", "Gold follow-up needs attention. The original report is retained.", "ready", "", "Gold follow-up could not be sent"},
    {"Needs attention", "Gold report opening needs attention", "ready", "", "Report details could not be sent"},
    {"Needs attention", "Audit 2: Active parent changed after submission", "ready", "", "Network changed during the audit"},
    {"Needs attention", "Session index WAL budget reached", "ready", "", "Local results storage is full"},
    {"Needs attention", "[Errno 28] No space left on device", "ready", "", "Disk full"},
    {"Needs attention", "CUDA_ERROR_OUT_OF_MEMORY while allocating 11 GB", "ready", "", "GPU out of memory"},
    // Waiting for the network, whatever the phase was before.
    {"Starting", "Waiting for Gold Work · relay unavailable · retrying automatically", "ready", "", "Gateway not reachable"},
    {"Starting", "Waiting for Gold Work · relay is not ready · retrying automatically", "ready", "", "Gateway is syncing"},
    {"Starting", "Waiting for Gold Work · relay head changed · retrying automatically", "ready", "", "New block · updating work"},
    {"Starting", "Waiting for Gold Work · relay returned HTTP 503 · retrying automatically", "ready", "", "Gateway 503: not ready"},
    {"Starting", "Waiting for Gold Work · relay returned HTTP 502 · retrying automatically", "ready", "", "Gateway 502: its node is down"},
    {"Starting", "Waiting for Gold Work · relay returned HTTP 429 · retrying automatically", "ready", "", "Gateway 429: too many requests"},
    {"Report ready", "Waiting for a Gold ticket · HTTP 503", "ready", "", "Gateway 503: no ticket available"},
    {"Report ready", "Waiting for a Gold ticket · HTTP 504", "ready", "", "Gateway 504: answer too slow"},
    {"Report ready", "Waiting for a Gold ticket · HTTP 400", "ready", "", "Gateway 400: request refused"},
    {"Report ready", "Waiting for a Gold ticket · HTTP 403", "ready", "", "Gateway 403: access refused"},
    {"Report ready", "Waiting for a Gold ticket · HTTP 500", "ready", "", "Gateway 500: internal error"},
    {"Report ready", "Waiting for a Gold ticket · WorkServiceUnavailable", "ready", "", "Work request failed · see Diagnostics"},
    {"Report ready", "Waiting for a Gold ticket · Work-service connection ended during the response", "ready", "", "Incomplete reply · retrying"},
    {"Report ready", "Waiting for a Gold ticket · The Gold plan has no assignment for this wallet and round", "ready", "", "No ticket for this wallet yet"},
    {"Report ready", "Waiting for a Gold ticket · All 512 rounds are finished. Waiting for the next Gold plan", "ready", "", "All tickets done · waiting for a block"},
    {"Report ready", "Waiting for a Gold ticket · The selected Work issuer is unavailable at the current chain tip", "ready", "", "Ticket issuer not reachable"},
    {"Report ready", "Waiting for a Gold ticket · No independent Work issuer could be reached for a new ticket", "ready", "", "No ticket issuer reachable"},
    {"Report ready", "Waiting for a Gold ticket · The issuer retired an unissued Work route", "ready", "", "Ticket issuer changed"},
    {"Report ready", "Waiting for a Gold ticket · The signed Gold ticket lease expired before calculation", "ready", "", "Ticket expired · asking for a new one"},
    {"Report ready", "Waiting for a Gold ticket · Invalid native Work clock for the signed ticket", "ready", "", "Gateway clock is wrong"},
    {"Report ready", "Waiting for a Gold ticket · The pinned gateways are synchronizing", "ready", "", "Gateway is syncing"},
    {"Report ready", "Waiting for a Gold ticket · The active Gold ticket plan is unavailable", "ready", "", "No ticket plan at this block"},
    {"Report ready", "Waiting for a Gold ticket · Work-service connection failed", "ready", "", "Gateway not reachable"},
    {"Report ready", "Waiting for a Gold ticket · Work-service public-key pin differs", "ready", "", "Gateway identity changed"},
    {"Report ready", "Waiting for a Gold ticket · Malformed work-service response", "ready", "", "Gateway sent a bad answer"},
    {"Report ready", "Waiting for a Gold ticket · Unexpected work-service observation", "ready", "", "Gateway sent a bad answer"},
    {"Report ready", "Waiting for a Gold ticket · Work service returned HTTP 400 (invalid_scope)", "ready", "", "Gateway 400: request refused"},
    {"Waiting for a ticket", "Waiting for the previous Gold session to close", "ready", "", "Previous miner is still closing"},
    {"Report ready", "Gold report retained. Waiting to retry publication.", "ready", "", "Report kept · gateway not answering"},
    {"Report ready", "Gold audit answer retained. Waiting to retry delivery.", "ready", "", "Audit kept · gateway not answering"},
    {"Report ready", "Audit offer waiting for the relay", "ready", "", "Audit request waiting for the gateway"},
    {"Report ready", "A report could not be delivered. Mining continues with the next ticket.", "ready", "", "Report not delivered · next ticket"},
    // What used to appear in orange under the ticket.
    {"Paused", "Light Miner stopped", "gpu_unavailable", "Local runtime discovery/preparation timed out", "Local GPU check timed out"},
    {"Starting", "Starting Light Miner", "gpu_unavailable", "Installed local runtime could not start", "Local GPU check could not start"},
    {"Paused", "", "gpu_unavailable", "Installed local runtime returned an invalid response", "Local GPU check gave a bad answer"},
    {"Paused", "", "gpu_unavailable", "Mining controller: NVIDIA-SMI has failed because it couldn't communicate with the NVIDIA driver", "NVIDIA driver not responding"},
    {"Paused", "", "gpu_unavailable", "NVIDIA driver utility not found", "NVIDIA driver not found"},
    {"Paused", "", "gpu_unavailable", "NVIDIA hardware query failed", "NVIDIA driver not responding"},
    {"Paused", "", "gpu_unavailable", "No compatible NVIDIA GPU", "No compatible NVIDIA GPU"},
    {"Paused", "", "gpu_unavailable", "Configured GPU not detected", "Configured GPU not detected"},
    {"Paused", "", "gpu_unavailable", "WIZZ GPU not detected", "WIZZ GPU not detected"},
    {"Paused", "", "gpu_unavailable", "WIZZ not responding", "WIZZ not responding"},
    {"Paused", "", "gpu_unavailable", "Remote GPU settings missing", "Remote GPU settings missing"},
    {"Paused", "", "gpu_unavailable", "No GPU answer from the engine", "No GPU answer from the engine"},
    {"Paused", "", "host_missing", "GPU engine file missing", "GPU engine file missing"},
    {"Paused", "", "host_missing", "The mining controller is missing from the extracted application folder", "GPU engine file missing"},
    {"Paused", "", "light_unavailable", "Miner file missing", "Miner file missing"},
    {"Paused", "", "waiting_wallet", "Complete wallet setup to enable mining", "No wallet: open the Wallet tab"},
    {"Paused", "", "identity_unverified", "Verified network identity is required", "Network identity not verified"},
    {"Paused", "", "prepare_failed", "Local preparation was refused", "Local GPU setup was refused"},
    {"Paused", "", "miner_failed", "", "Miner stopped without giving a reason"},
};

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    QWidget canvas;
    MiningTicketProgress rail;
    rail.bindSourceCanvas(&canvas);
    rail.resize(1366, 120);
    const auto show = [&](const Case& item, bool offline = false) {
        presentMiningStartup(&canvas, &rail, item.stage, item.startup);
        rail.present({{"schema", "PGN_HORIZON_MINING_VIEW_V1"}, {"ticket_id", QString(64, 'a')}, {"title", "Ticket 330"}, {"bits", 68},
                      {"phase", item.phase}, {"message", QString::fromUtf8(item.message)}, {"work_role", "search"},
                      {"positions_total", "10000000000000"}, {"positions", "5000000000000"}, {"computer_offline", offline}});
        QImage image(rail.size(), QImage::Format_ARGB32_Premultiplied);
        image.fill(QColor("#03151b"));
        rail.render(&image);
        const auto folder = qEnvironmentVariable("PGN_STATUS_CAPTURES");
        static int number = 0;
        if (!folder.isEmpty()) image.save(QString("%1/%2.png").arg(folder).arg(++number, 3, 10, QChar('0')));
        return rail.property("pgn_ticket_work_presentation").toJsonObject();
    };
    for (const auto& item : cases) {
        const auto name = QString("%1 / %2 / %3").arg(item.phase, QString::fromUtf8(item.message), item.startup);
        const auto shown = show(item);
        const auto text = shown.value("status").toString();
        const auto expected = QString::fromUtf8(item.line);
        if (expected.isEmpty()) check(!shown.value("problem").toBool() && text.startsWith(item.phase), name + " -> " + text);
        else check(text == expected && shown.value("problem").toBool() == (QString(item.stage) != "preparing"), name + " -> " + text);
        for (const auto* vague : {"needs attention", "Light Miner", "Full Node", "\n"})
            check(!text.contains(QLatin1String(vague), Qt::CaseInsensitive), name + " says " + text);
        check(text.trimmed().compare("unavailable", Qt::CaseInsensitive) && text.size() <= 80, name + " is vague or long: " + text);
        if (!expected.isEmpty()) check(miningProblem(text) == text || QString(item.stage) == "preparing", name + " changes when read again: " + miningProblem(text));
        check(shown.value("remaining").toString().isEmpty() || !shown.value("problem").toBool(), name + " keeps an estimate beside a problem");
    }
    check(show({"Starting", "Waiting for Gold Work · relay unavailable · retrying automatically", "ready", "", ""}, true)
              .value("status") == "No network", "An offline computer blames the gateway");
    // The link to WIZZ crashed at 00:28: a name while it lasts, nothing left afterwards.
    check(show({"Restarting", "WIZZ link lost · retrying in 2 s", "gpu_unavailable", "WIZZ not responding", ""}).value("status") ==
              "WIZZ link lost · retrying in 2 s", "The crashed link is not named");
    const auto back = show({"Searching", "Light Miner calculating the ticket", "ready", "", ""});
    check(back.value("status").toString().startsWith("Searching") && !back.value("problem").toBool(), "The problem stays after the recovery");
    const struct { const char* error; const char* line; } links[] = {
        {"", "WIZZ link lost"},
        {"Local runtime discovery/preparation timed out", "WIZZ not responding"},
        {"Mining controller: timed out", "WIZZ not responding"},
        {"[WinError 10061] No connection could be made because the target machine actively refused it", "WIZZ refused the connection"},
        {"[Errno 11001] getaddrinfo failed", "WIZZ not reachable"},
        {"Permission denied (publickey).", "WIZZ refused the key"},
        {"Installed local runtime could not start", "WIZZ miner could not start"},
        {"Traceback (most recent call last):\nMemoryError", "Out of memory"},
        {"C3 engine identity mismatch", "WIZZ GPU engine changed"},
    };
    for (const auto& item : links)
        check(miningLinkProblem("WIZZ", item.error) == item.line, QString("%1 -> %2").arg(item.error, miningLinkProblem("WIZZ", item.error)));
    const QString unknown = miningProblem(QString("A very long explanation that no rule knows. ").repeated(20));
    check(unknown.size() <= 72 && unknown.endsWith(QChar(0x2026)), "An unknown reason does not fit on one line");
    // No NVIDIA GPU here: the rail says this computer does not mine; a driver that does not answer is not that case.
    const auto noGpu = [](const char* startup) { return miningNoLocalGpu(miningStatusLine(QJsonObject{{"phase", "Paused"}}, "gpu_unavailable", startup)); };
    check(noGpu("NVIDIA driver utility not found") && noGpu("No compatible NVIDIA GPU"), "No NVIDIA GPU: this computer does not mine");
    check(!noGpu("NVIDIA hardware query failed") && !noGpu("Installed local runtime returned an invalid response"), "A GPU that fails is not 'no GPU'");
    std::cout << (failed ? "FAILED mining status line" : "PASS mining status line") << " · " << std::size(cases) << " states" << std::endl;
    return failed ? 1 : 0;
}
