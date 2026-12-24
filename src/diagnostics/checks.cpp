#include "diagnostics/checks.h"
#include "diagnostics/summary_reader.h"

#include <QHash>
#include <QStringList>

#include <algorithm>
#include <limits>

namespace pgn::diagnostics {
using namespace detail;
namespace {

using State = CheckState;
using Group = CheckGroup;
using Cause = Reader::Cause;

const QString here = QStringLiteral("this computer"), network = QStringLiteral("the network"),
              version = QStringLiteral("the version");

class Checker {
public:
    Checker(const QJsonObject& report, const QJsonArray& history) : r(report, history), report(report), history(history)
    {
        fullNode = report.value("role") == "Full Node";
        light = report.value("role") == "Light Miner";
        const auto net = r.sample.value("network").toObject();
        coreState = net.value("core_state").toString();
        verdict = r.miningVerdict();
        for (const auto& value : r.nodes) {
            const auto node = value.toObject();
            troubles.append(Reader::nodeTrouble(node).cause);
        }
    }

    QList<Check> run()
    {
        system();
        networkChecks();
        chain();
        wallet();
        engine();
        tickets();
        gpu();
        updater();
        resolve();
        return checks;
    }

private:
    Reader r;
    const QJsonObject report;
    const QJsonArray history;
    bool fullNode = false, light = false;
    QString coreState;
    Reader::MiningVerdict verdict;
    QList<Cause> troubles;
    QList<Check> checks;
    QHash<QString, QStringList> upstream;

    Check& add(const char* id, Group group, const char* title, State state, const QString& evidence,
               const QString& cause = {}, const QString& action = {})
    {
        Check c;
        c.id = QString::fromLatin1(id);
        c.group = group;
        c.title = QString::fromUtf8(title);
        c.state = state;
        c.evidence = evidence;
        c.cause = state == State::Ok || state == State::NotMeasured || state == State::NotApplicable ? QString{} : cause;
        // An action only on a measured cause.
        c.action = state == State::Problem || state == State::Watch ? action : QString{};
        c.measuredAt = state == State::NotMeasured ? 0 : r.now;
        checks.append(c);
        return checks.last();
    }
    void after(const char* id, QStringList ids) { upstream.insert(QString::fromLatin1(id), ids); }
    static QString notYet() { return QStringLiteral("Not measured by this version of Horizon yet."); }

    bool coreAnswers() const
    {
        return !coreState.isEmpty() && coreState != "stopped" && coreState != "rpc_unavailable" && coreState != "starting" &&
               coreState != "warming_up";
    }
    // Without a role, the checks of the Core are not measured (rather than "not applicable").
    QString noCore() const { return light ? QStringLiteral("Light Miner: no PGN Core on this computer.") : QStringLiteral("The role of this installation is not known."); }
    State noCoreState() const { return light ? State::NotApplicable : State::NotMeasured; }

    int answering() const
    {
        int n = 0;
        for (const auto& value : r.nodes) n += value.toObject().value("ok").toBool();
        return n;
    }
    bool every(std::initializer_list<Cause> causes) const
    {
        return !troubles.isEmpty() && std::all_of(troubles.cbegin(), troubles.cend(), [&](Cause c) {
            return std::find(causes.begin(), causes.end(), c) != causes.end();
        });
    }

    // The last answer of PGN Core to getpeerinfo that counted its incoming peers (step 7b).
    QJsonObject peerInfo() const
    {
        const auto history = report.value("context").toObject().value("core_rpc_history").toArray();
        for (qsizetype i = history.size(); i-- > 0;) {
            const auto call = history[i].toObject();
            if (call.value("method") == "getpeerinfo" && call.contains("peers_inbound")) return call;
        }
        return {};
    }

    void system()
    {
        QList<qint64> offsets;
        for (const auto& value : r.nodes)
            if (value.toObject().value("node_clock_ahead_s").isDouble()) offsets.append(value.toObject().value("node_clock_ahead_s").toInteger());
        const auto core = peerInfo();
        const bool coreSees = core.value("peer_time_offset_s").isDouble();
        if (offsets.isEmpty() && coreSees) {
            // No PGN node measured it yet: the Core's peers did.
            const auto offset = core.value("peer_time_offset_s").toInteger();
            const auto size = qAbs(offset);
            const auto state = size >= clockProblemSeconds ? State::Problem : size >= clockWatchSeconds ? State::Watch : State::Ok;
            add("SYS-01", Group::System, "Clock", state,
                QStringLiteral("%1 s %2 as PGN Core's peers see it (median); watch from %3 s, problem from %4 s.")
                    .arg(size).arg(offset > 0 ? "late" : offset < 0 ? "early" : "off").arg(clockWatchSeconds).arg(clockProblemSeconds),
                here, "open_date_time");
        } else if (offsets.isEmpty()) {
            add("SYS-01", Group::System, "Clock", State::NotMeasured, "No node has measured the clock of this computer yet.");
        } else {
            std::sort(offsets.begin(), offsets.end());
            const auto offset = offsets[offsets.size() / 2];
            const auto size = qAbs(offset);
            const auto state = size >= clockProblemSeconds ? State::Problem : size >= clockWatchSeconds ? State::Watch : State::Ok;
            add("SYS-01", Group::System, "Clock", state,
                QStringLiteral("%1 s %2 compared with the nodes (median of %3)%4; watch from %5 s, problem from %6 s.")
                    .arg(size).arg(offset > 0 ? "late" : offset < 0 ? "early" : "off").arg(offsets.size())
                    .arg(coreSees ? QStringLiteral(", %1 s for PGN Core's peers").arg(core.value("peer_time_offset_s").toInteger()) : QString{})
                    .arg(clockWatchSeconds).arg(clockProblemSeconds),
                here, "open_date_time");
        }

        const auto disks = report.value("disks").toArray();
        if (disks.isEmpty()) {
            add("SYS-02", Group::System, "Disk space", State::NotMeasured, "No disk was measured.");
        } else {
            double lowest = 1e9;
            QString fullest;  // what the fullest volume holds ("Mining engine"), never its path
            for (const auto& value : disks) {
                const auto free = value.toObject().value("free_gb").toDouble(1e9);
                if (free < lowest) {
                    lowest = free;
                    fullest = value.toObject().value("label").toString();
                }
            }
            const auto state = lowest < diskProblemGb ? State::Problem : lowest < diskWatchGb ? State::Watch : State::Ok;
            add("SYS-02", Group::System, "Disk space", state,
                QStringLiteral("Lowest free space: %1 GB%2 on %3 disk(s); watch under %4 GB, problem under %5 GB.")
                    .arg(lowest, 0, 'f', 1).arg(fullest.isEmpty() || disks.size() < 2 ? QString{} : " (" + fullest + ')')
                    .arg(disks.size()).arg(diskWatchGb).arg(diskProblemGb),
                here, "analyze_storage");
        }

        const auto memory = report.value("system").toObject().value("memory").toObject();
        if (!memory.contains("commit_free_mb")) {
            add("SYS-03", Group::System, "Memory", State::NotMeasured, "Memory was not measured.");
        } else {
            const auto free = memory.value("commit_free_mb").toInteger();
            add("SYS-03", Group::System, "Memory", free < memoryWatchMb ? State::Watch : State::Ok,
                QStringLiteral("%1 MB left before the computer runs out of memory; watch under %2 MB.").arg(free).arg(memoryWatchMb), here);
        }

        // Step 7d: Windows Defender's own log; another antivirus or a policy keeps it closed: not measured, never green.
        const auto antivirus = report.value("antivirus").toObject();
        if (!antivirus.value("read").toBool()) {
            add("SYS-04", Group::System, "Antivirus", State::NotMeasured,
                antivirus.isEmpty() ? QStringLiteral("Not read yet (Windows only).")
                                    : QStringLiteral("The Windows Defender log could not be read (another antivirus, or a policy)."));
        } else if (const auto found = antivirus.value("detections").toArray(); found.isEmpty()) {
            add("SYS-04", Group::System, "Antivirus", State::Ok,
                QStringLiteral("Windows Defender reported no PGN program in the last %1 h.").arg(antivirus.value("hours").toInt(48)));
        } else {
            const auto last = found.first().toObject();
            // Horizon never turns anything off: the person decides, with the folder to allow shown in the help.
            add("SYS-04", Group::System, "Antivirus", State::Problem,
                QStringLiteral("Windows Defender %1 %2 at %3 UTC (%4); %5 report(s) in %6 h. PGN programs then go missing.")
                    .arg(last.value("id").toInt() == 1117 ? "acted on" : "detected", last.value("program").toString(),
                         last.value("utc").toString().mid(11, 5), last.value("threat").toString())
                    .arg(found.size()).arg(antivirus.value("hours").toInt(48)),
                here);
        }

        if (history.isEmpty()) {
            add("SYS-05", Group::System, "Sleep and abrupt stops", State::NotMeasured, "No history recorded yet.");
        } else {
            int crashes = 0, abrupt = 0, sleeps = 0, frozen = 0;
            for (const auto& value : history) {
                const auto event = value.toObject();
                if (r.now - timeOf(event.value("t")) > 24 * hour) continue;
                const auto kind = event.value("kind").toString();
                crashes += kind == "previous_session_crashed";
                abrupt += kind == "previous_session_not_closed";
                sleeps += kind == "resumed_from_sleep";
                frozen += kind == "interface_frozen";
            }
            const auto state = crashes || abrupt || frozen ? State::Watch : State::Ok;
            add("SYS-05", Group::System, "Sleep and abrupt stops", state,
                QStringLiteral("In 24 h: %1 Horizon crash(es), %2 abrupt stop(s), %3 freeze(s), %4 wake-up(s) from sleep.")
                    .arg(crashes).arg(abrupt).arg(frozen).arg(sleeps),
                here);
        }

        const auto recorder = report.value("recorder").toObject();
        if (!recorder.contains("write_failures")) {
            add("SYS-06", Group::System, "History is saved", State::NotMeasured, "The recorder did not report.");
        } else {
            const auto failures = recorder.value("write_failures").toInteger();
            add("SYS-06", Group::System, "History is saved", failures > 0 ? State::Watch : State::Ok,
                failures > 0 ? QStringLiteral("%1 write failure(s): %2").arg(failures).arg(sentence(recorder.value("last_error").toString()))
                             : QStringLiteral("Every event was saved."),
                here);
        }
    }

    void networkChecks()
    {
        const auto total = r.nodes.size();
        if (!total) {
            add("NET-01", Group::Network, "Internet and node names", State::NotMeasured, "The nodes were not tested yet.");
            add("NET-02", Group::Network, "The nodes answer and are the right servers", State::NotMeasured, "The nodes were not tested yet.");
        } else {
            const auto unnamed = std::count(troubles.cbegin(), troubles.cend(), Cause::NameNotFound);
            add("NET-01", Group::Network, "Internet and node names", unnamed == total ? State::Problem : State::Ok,
                unnamed == total ? QStringLiteral("No node can be found by its name: check the Internet connection.")
                                 : QStringLiteral("%1 of %2 node name(s) found.").arg(total - unnamed).arg(total),
                here);
            QStringList wrong, late, silent;
            const QString lead = QStringLiteral("Node ");
            for (int i = 0; i < r.nodes.size(); ++i) {
                const auto node = r.nodes[i].toObject();
                const auto trouble = Reader::nodeTrouble(node);
                if (trouble.cause == Cause::OtherServer || trouble.cause == Cause::Certificate)
                    wrong << lead + Reader::nodeName(node) + ' ' + trouble.text;
                if (trouble.cause == Cause::Unreachable || trouble.cause == Cause::NameNotFound)
                    silent << lead + Reader::nodeName(node) + ' ' + trouble.text;
                const auto certificate = node.value("certificate").toObject();
                if (certificate.value("valid_now").toBool() && certificate.value("days_left").toInt(99) < certificateWatchDays)
                    late << QStringLiteral("the certificate of node %1 expires in %2 days").arg(Reader::nodeName(node)).arg(certificate.value("days_left").toInt());
            }
            const bool certificate = std::count(troubles.cbegin(), troubles.cend(), Cause::Certificate) > 0;
            if (!wrong.isEmpty())
                add("NET-02", Group::Network, "The nodes answer and are the right servers", State::Problem, sentence(wrong.join("; ")),
                    certificate ? here : network, certificate ? "open_date_time" : QString{});
            else if (silent.size() == total)
                add("NET-02", Group::Network, "The nodes answer and are the right servers", State::Problem,
                    "No node answers. " + sentence(silent.join("; ")), network);
            else if (!silent.isEmpty() || !late.isEmpty())
                add("NET-02", Group::Network, "The nodes answer and are the right servers", State::Watch,
                    sentence((silent + late).join("; ")), network);
            else
                add("NET-02", Group::Network, "The nodes answer and are the right servers", State::Ok,
                    QStringLiteral("%1 node(s) answer with the expected key and certificate.").arg(answering()));
            after("NET-02", {"NET-01"});
        }

        const auto net = r.sample.value("network").toObject();
        if (!fullNode) {
            add("NET-03", Group::Network, "PGN Core has peers", noCoreState(), noCore());
        } else if (!net.value("peers").isDouble()) {
            add("NET-03", Group::Network, "PGN Core has peers", State::NotMeasured, "PGN Core did not report its peers.");
        } else {
            const auto peers = net.value("peers").toInt();
            add("NET-03", Group::Network, "PGN Core has peers", peers == 0 ? State::Problem : State::Ok,
                peers == 0 ? QStringLiteral("No other computer is connected. Blocks and tickets cannot arrive until one is.")
                : peers == 1 ? QStringLiteral("1 other computer is connected.")
                             : QStringLiteral("%1 other computers are connected.").arg(peers), here, "reconnect_seed");
        }
        after("NET-03", {"CHN-01"});
        if (!fullNode) {
            add("NET-04", Group::Network, "Listening port 31569", noCoreState(), noCore());
        } else if (const auto core = peerInfo(); core.isEmpty()) {
            add("NET-04", Group::Network, "Listening port 31569", State::NotMeasured, "PGN Core has not listed its peers yet.");
        } else if (const auto in = core.value("peers_inbound").toInt(); in > 0) {
            add("NET-04", Group::Network, "Listening port 31569", State::Ok,
                QStringLiteral("%1 incoming connection(s): other computers reach this one on port 31569.").arg(in));
        } else {
            // Not a problem for this computer: outgoing connections are enough to mine. But a node nobody can
            // reach does not help others join: all nodes are equal only if they are reachable.
            // A closed port cannot be proven from here. On Windows, the button adds one firewall rule for the
            // port, valid across updates, through Windows' own elevation prompt.
#ifdef Q_OS_WIN
            const QString firewall = QStringLiteral("by the Windows Firewall (each update asks again; the button below adds one "
                                                    "rule for port 31569 on every network, valid across updates) or ");
            const QString action = QStringLiteral("allow_peer_port");
#else
            const QString firewall = QStringLiteral("by this computer's firewall or ");
            const QString action;
#endif
            add("NET-04", Group::Network, "Listening port 31569", State::Watch,
                QStringLiteral("No incoming connection among %1 peer(s): other nodes cannot reach this one, so it does not "
                               "help new nodes join. The port may be closed %2by the router: open TCP port 31569 towards this "
                               "computer in the router settings (port forwarding), or turn on NAT-PMP / PCP there. "
                               "A phone connection usually cannot be opened. Mining still works.")
                    .arg(core.value("peers").toInt()).arg(firewall),
                here, action);
        }
        after("NET-04", {"CHN-01"});

        if (answering() < 2) {
            add("NET-05", Group::Network, "The nodes agree with each other", State::NotMeasured, "Fewer than two nodes answered.");
        } else {
            const auto split = r.fork();
            add("NET-05", Group::Network, "The nodes agree with each other", split.isEmpty() ? State::Ok : State::Problem,
                split.isEmpty() ? QStringLiteral("%1 nodes answer on the same chain.").arg(answering()) : split, network);
        }
        after("NET-05", {"NET-02"});
    }

    void chain()
    {
        const auto net = r.sample.value("network").toObject();
        if (!fullNode) {
            add("CHN-01", Group::Chain, "PGN Core runs and answers", noCoreState(), noCore());
        } else if (coreState.isEmpty()) {
            add("CHN-01", Group::Chain, "PGN Core runs and answers", State::NotMeasured, "PGN Core did not report its state.");
        } else if (coreState == "stopped") {
            add("CHN-01", Group::Chain, "PGN Core runs and answers", State::Problem, "PGN Core is not running on this computer.", here, "start_core");
        } else if (coreState == "rpc_unavailable") {
            add("CHN-01", Group::Chain, "PGN Core runs and answers", State::Problem, "PGN Core on this computer does not answer Horizon.", here);
        } else if (coreState == "starting" || coreState == "warming_up") {
            add("CHN-01", Group::Chain, "PGN Core runs and answers", State::Waiting, "PGN Core is " + QString(coreState).replace('_', ' ') + '.');
        } else {
            add("CHN-01", Group::Chain, "PGN Core runs and answers", State::Ok, "PGN Core answers (" + coreState + ").");
        }

        const bool otherNetwork = std::count(troubles.cbegin(), troubles.cend(), Cause::Version) > 0 &&
            std::any_of(r.nodes.cbegin(), r.nodes.cend(), [](const QJsonValue& v) { return v.toObject().value("same_network") == QJsonValue(false); });
        if (fullNode && coreState == "rejected")
            add("CHN-02", Group::Chain, "The right network (genesis)", State::Problem, coreOnAnotherChain, here, "open_danger_zone");
        else if (otherNetwork)
            add("CHN-02", Group::Chain, "The right network (genesis)", State::Problem,
                "A node belongs to another network: this version of Horizon may not match it.", version, "check_updates");
        else if ((fullNode && coreAnswers()) || (!fullNode && answering()))
            add("CHN-02", Group::Chain, "The right network (genesis)", State::Ok,
                fullNode ? QStringLiteral("PGN Core follows the expected chain.") : QStringLiteral("The nodes are on the expected network."));
        else
            add("CHN-02", Group::Chain, "The right network (genesis)", State::NotMeasured, "Neither PGN Core nor a node reported its network.");
        after("CHN-02", {"CHN-01"});

        if (!fullNode)
            add("CHN-03", Group::Chain, "Synchronised", noCoreState(), light ? QStringLiteral("Light Miner: the nodes keep the chain.") : noCore());
        else if (!net.contains("synchronizing"))
            add("CHN-03", Group::Chain, "Synchronised", State::NotMeasured, "PGN Core did not say whether it is synchronised.");
        else
            add("CHN-03", Group::Chain, "Synchronised", net.value("synchronizing").toBool() ? State::Waiting : State::Ok,
                net.value("synchronizing").toBool() ? "PGN Core is still synchronising. " + net.value("status").toString()
                                                    : QStringLiteral("PGN Core is up to date."));
        after("CHN-03", {"CHN-01", "CHN-02"});

        const auto since = timeOf(r.observer.value("chain_height_since"));
        if (!since)
            add("CHN-04", Group::Chain, "The chain moves", State::NotMeasured, "No block height was observed yet.");
        else
            add("CHN-04", Group::Chain, "The chain moves", r.now - since >= chainStillMinutes * minute ? State::Watch : State::Ok,
                QStringLiteral("Height %1, unchanged for %2; watch from %3 min.")
                    .arg(r.observer.value("chain_height").toInteger()).arg(duration(r.now - since)).arg(chainStillMinutes),
                network);
        after("CHN-04", {"CHN-01", "CHN-02"});

        qint64 highest = -1;
        for (const auto& value : r.nodes) highest = qMax(highest, value.toObject().value("height").toInteger(-1));
        QStringList behind;
        for (const auto& value : r.nodes) {
            const auto node = value.toObject();
            const auto height = node.value("height").toInteger(-1);
            if (height >= 0 && highest - height > behindBlocks)
                behind << QStringLiteral("node %1 is %2 blocks behind").arg(Reader::nodeName(node)).arg(highest - height);
        }
        if (answering() < 2)
            add("CHN-05", Group::Chain, "The same height everywhere", State::NotMeasured, "Fewer than two nodes answered.");
        else
            add("CHN-05", Group::Chain, "The same height everywhere", behind.isEmpty() ? State::Ok : State::Watch,
                behind.isEmpty() ? QStringLiteral("Highest height %1; no node more than %2 blocks behind.").arg(highest).arg(behindBlocks)
                                 : sentence(behind.join("; ")),
                network);
        after("CHN-05", {"NET-05"});
    }

    static bool walletStage(const QString& stage)
    {
        return stage == "waiting_wallet" || stage == "wallet_unavailable" || stage == "identity_unverified";
    }

    void wallet()
    {
        // Step 7a: counts and yes/no from the wallet manager, never a name or a path.
        const auto w = report.value("wallets").toObject();
        if (light) {
            add("WAL-01", Group::Wallet, "Service wallet loaded", State::NotApplicable, QStringLiteral("Light Miner: the key stays in its protected file."));
            add("WAL-02", Group::Wallet, "Wallet folder consistent", State::NotApplicable, QStringLiteral("Light Miner: no wallet folder."));
        } else if (w.isEmpty() || !w.value("ready").toBool()) {
            const auto why = w.isEmpty() ? notYet() : QStringLiteral("PGN Core has not listed its wallets yet.");
            add("WAL-01", Group::Wallet, "Service wallet loaded", State::NotMeasured, why);
            add("WAL-02", Group::Wallet, "Wallet folder consistent", State::NotMeasured, why);
        } else {
            const auto loaded = w.value("loaded").toInt(), listed = w.value("listed").toInt();
            if (!w.value("service_named").toBool())
                add("WAL-01", Group::Wallet, "Service wallet loaded", State::Problem,
                    QStringLiteral("No service wallet is chosen; %1 wallet(s) loaded.").arg(loaded), here, "open_wallet");
            else if (!w.value("service_loaded").toBool())
                add("WAL-01", Group::Wallet, "Service wallet loaded", State::Problem,
                    QStringLiteral("The service wallet is not loaded in PGN Core; %1 other wallet(s) loaded.").arg(loaded), here, "open_wallet");
            else
                add("WAL-01", Group::Wallet, "Service wallet loaded", State::Ok, QStringLiteral("Loaded; %1 wallet(s) loaded in all.").arg(loaded));
            if (!w.value("folder_exists").toBool())
                add("WAL-02", Group::Wallet, "Wallet folder consistent", State::Problem,
                    QStringLiteral("The wallet folder PGN Core uses does not exist on this computer."), here, "open_wallet");
            else if (w.value("service_named").toBool() && !w.value("service_listed").toBool())
                add("WAL-02", Group::Wallet, "Wallet folder consistent", State::Watch,
                    QStringLiteral("The service wallet is not in the wallet folder PGN Core lists (%1 wallet(s) there).").arg(listed), here, "open_wallet");
            else
                add("WAL-02", Group::Wallet, "Wallet folder consistent", State::Ok,
                    QStringLiteral("The folder exists and lists %1 wallet(s), the service wallet among them.").arg(listed));
        }
        after("WAL-01", {"CHN-01"});
        after("WAL-02", {"CHN-01"});
        const auto stage = r.control.value("stage").toString();
        if (stage.isEmpty())
            add("WAL-03", Group::Wallet, "Mining identity available", State::NotMeasured, "Mining did not report its identity.");
        else if (walletStage(stage))
            add("WAL-03", Group::Wallet, "Mining identity available", State::Problem,
                "The mining identity is not available: " + sentence(r.control.value("detail").toString()), here, "open_wallet");
        else
            add("WAL-03", Group::Wallet, "Mining identity available", State::Ok, QStringLiteral("Mining has its identity."));
        // A service wallet that is not loaded is the cause; the missing identity is its consequence.
        if (!light && checks.last().state == State::Problem) after("WAL-03", {"WAL-01"});
    }

    void engine()
    {
        const auto stage = r.control.value("stage").toString();
        if (stage.isEmpty())
            add("ENG-01", Group::Engine, "Engine programs present", State::NotMeasured, "Mining did not report its state.");
        else if (stage == "host_missing")
            add("ENG-01", Group::Engine, "Engine programs present", State::Problem,
                "A program of the engine is missing: " + sentence(r.control.value("detail").toString()) +
                    " An antivirus may have removed it.", here, "check_updates");
        else
            add("ENG-01", Group::Engine, "Engine programs present", State::Ok, QStringLiteral("The engine was prepared (%1).").arg(stage));
        // An antivirus that removed a PGN program is the cause; the missing engine is its consequence.
        if (checks.last().state == State::Problem) after("ENG-01", {"SYS-04"});

        switch (verdict.kind) {
        case Reader::MiningVerdict::CannotStart:
            add("ENG-02", Group::Engine, "The engine can start", walletStage(stage) ? State::Waiting : State::Problem, verdict.text, here,
                "restart_engine");
            if (walletStage(stage)) checks.last().dependsOn = "WAL-03";
            break;
        case Reader::MiningVerdict::StoppedByItself:
            add("ENG-02", Group::Engine, "The engine can start", State::Problem, verdict.text, here, "restart_engine");
            break;
        default:
            if (stage.isEmpty()) add("ENG-02", Group::Engine, "The engine can start", State::NotMeasured, "Mining did not report its state.");
            else add("ENG-02", Group::Engine, "The engine can start", State::Ok, QStringLiteral("The engine started (%1).").arg(stage));
        }
        after("ENG-02", {"ENG-01", "CHN-01", "CHN-02"});

        switch (verdict.kind) {
        case Reader::MiningVerdict::Off:
            add("ENG-03", Group::Engine, "Mining computes", State::NotApplicable, verdict.text);
            break;
        case Reader::MiningVerdict::Computing:
            add("ENG-03", Group::Engine, "Mining computes", State::Ok,
                QStringLiteral("Computing %1 %2%3.").arg(r.ticket.value("work_role") == "audit" ? "the audit of ticket" : "ticket",
                    r.ticket.value("ticket_number").toString(),
                    r.gpuLoad >= 0 ? QStringLiteral(", GPU at %1 %").arg(qRound(r.gpuLoad)) : QString{}));
            break;
        case Reader::MiningVerdict::ShortPause:
            add("ENG-03", Group::Engine, "Mining computes", State::Ok, verdict.text);
            break;
        case Reader::MiningVerdict::Busy:
            add("ENG-03", Group::Engine, "Mining computes", State::Waiting, verdict.text);
            checks.last().dependsOn = "GPU-05";
            break;
        case Reader::MiningVerdict::Idle:
            add("ENG-03", Group::Engine, "Mining computes", State::Problem, verdict.text, QString{});
            break;
        case Reader::MiningVerdict::CannotStart:
        case Reader::MiningVerdict::StoppedByItself:
            add("ENG-03", Group::Engine, "Mining computes", State::Waiting, "The engine is not running.");
            checks.last().dependsOn = "ENG-02";
            break;
        default:
            add("ENG-03", Group::Engine, "Mining computes", State::NotMeasured, "Mining did not report its state.");
        }
        after("ENG-03", {"ENG-02", "NET-02", "NET-05", "CHN-01", "CHN-02", "GPU-01", "TIX-01"});

        int exits = 0, lastHour = 0;
        bool seen = !history.isEmpty();
        for (const auto& value : history) {
            const auto event = value.toObject();
            const auto detail = event.value("d").toObject();
            if (event.value("kind") != "miner_process" || detail.value("event") != "exited") continue;
            if (detail.value("asked_to_stop").toBool() || (detail.value("code").toInt() == 0 && !detail.value("crashed").toBool())) continue;
            const auto age = r.now - timeOf(event.value("t"));
            if (age > 48 * hour) continue;
            ++exits;
            lastHour += age <= hour;
        }
        for (const auto& value : report.value("incidents").toArray()) {
            const auto incident = value.toObject();
            seen = true;
            if (incident.value("source") == "Application Error" && incident.value("id").toInt() == 1000 &&
                pgnProgram(incident.value("detail").toString().section(" | ", 0, 0)))
                ++exits;
        }
        if (!seen && !report.contains("incidents"))
            add("ENG-05", Group::Engine, "No crash or restart loop", State::NotMeasured, "No history recorded yet.");
        else
            add("ENG-05", Group::Engine, "No crash or restart loop",
                lastHour >= 3 ? State::Problem : exits ? State::Watch : State::Ok,
                QStringLiteral("%1 unexpected stop(s) of PGN programs in 48 h, %2 in the last hour; watch from 1, problem from 3 in an hour.")
                    .arg(exits).arg(lastHour),
                here);
    }

    void tickets()
    {
        const auto refused = r.refusal();
        QStringList unready;
        int ready = 0;
        for (const auto& value : r.nodes) {
            const auto node = value.toObject();
            if (!node.value("ok").toBool()) continue;
            if (node.value("work_issuer_ready") == QJsonValue(false)) unready << Reader::nodeName(node);
            else if (node.value("work_issuer_ready") == QJsonValue(true)) ++ready;
        }
        if (refused.seen && refused.http >= 400 && refused.http < 500 && refused.http != 429)
            add("TIX-01", Group::Tickets, "The nodes issue tickets", State::Problem,
                QStringLiteral("A node refuses the miner's requests for work (HTTP %1): this version may not match the network.").arg(refused.http),
                version, "check_updates");
        else if (refused.seen)
            add("TIX-01", Group::Tickets, "The nodes issue tickets", State::Problem,
                QStringLiteral("%1 refuses the miner's requests for work%2: there is nothing to change on this computer.")
                    .arg(refused.node.isEmpty() ? QString("A node") : "Node " + refused.node)
                    .arg(refused.http ? QStringLiteral(" (HTTP %1)").arg(refused.http) : QString{}),
                network);
        else if (!unready.isEmpty() && !ready)
            add("TIX-01", Group::Tickets, "The nodes issue tickets", State::Problem,
                "No node can issue tickets at the moment (" + unready.join(", ") + "): there is nothing to change on this computer.", network);
        else if (!unready.isEmpty())
            add("TIX-01", Group::Tickets, "The nodes issue tickets", State::Watch,
                "Node(s) " + unready.join(", ") + QStringLiteral(" cannot issue tickets at the moment; %1 other(s) say they can.").arg(ready), network);
        else if (ready)
            add("TIX-01", Group::Tickets, "The nodes issue tickets", State::Ok,
                QStringLiteral("%1 node(s) say they can issue tickets (said by the nodes, not tested).").arg(ready));
        else
            add("TIX-01", Group::Tickets, "The nodes issue tickets", State::NotMeasured, "The nodes were not tested yet.");
        after("TIX-01", {"NET-02", "NET-05"});

        // Read only on request (never while the engine writes them): a report without them has not measured them.
        if (!r.miner.value("pending_reports").isArray()) {
            add("TIX-03", Group::Tickets, "Reports waiting", State::NotMeasured,
                "Not read yet: the miner's reports are read only on request, never while the engine writes them.");
        } else {
            const auto pending = r.miner.value("pending_reports").toArray();
            qsizetype unreadable = 0;
            qint64 oldest = 0;
            for (const auto& value : pending) {
                const auto row = value.toObject();
                const auto age = row.value("age_min").toInteger(-1);
                if (row.value("stage") == "unreadable file" || age < 0 || age > std::numeric_limits<qint64>::max() / minute) {
                    ++unreadable;
                    continue;
                }
                oldest = qMax(oldest, age);
            }
            // A partial reading can still establish a warning, never a successful check.
            const auto measured = pending.size() - unreadable;
            const auto state = oldest >= reportOldMinutes ? State::Watch : unreadable ? State::NotMeasured : State::Ok;
            QString evidence;
            if (measured || !unreadable)
                evidence = QStringLiteral("%1 report(s) not final, the oldest %2 old; watch from %3 min.")
                                .arg(measured).arg(duration(oldest * minute)).arg(reportOldMinutes);
            if (unreadable) {
                if (!evidence.isEmpty()) evidence += ' ';
                evidence += QStringLiteral("%1 unreadable report(s) or missing age.").arg(unreadable);
            }
            add("TIX-03", Group::Tickets, "Reports waiting", state, evidence, unreadable && !measured ? QString{} : network);
        }
        if (!r.miner.value("audits_waiting_for_delivery").isArray()) {
            add("TIX-04", Group::Tickets, "Audits to deliver", State::NotMeasured, "Not read yet: read only on request.");
            return;
        }
        const auto waiting = r.miner.value("audits_waiting_for_delivery").toArray().size();
        add("TIX-04", Group::Tickets, "Audits to deliver", waiting ? State::Watch : State::Ok,
            QStringLiteral("%1 finished audit(s) wait to be delivered to a node.").arg(waiting), network);
        after("TIX-04", {"NET-02"});
    }

    void gpu()
    {
        const auto hardware = r.sample.value("hardware").toObject();
        const auto devices = hardware.value("devices").toArray();
        if (hardware.isEmpty() || hardware.value("stale").toBool()) {
            add("GPU-01", Group::Gpu, "Graphics card detected", State::NotMeasured, "No fresh hardware reading.");
        } else if (devices.isEmpty()) {
            add("GPU-01", Group::Gpu, "Graphics card detected", State::Problem, "No graphics card is seen by the engine.", here, "detect_gpu");
        } else {
            QStringList names;
            for (const auto& value : devices) names << value.toObject().value("name").toString();
            add("GPU-01", Group::Gpu, "Graphics card detected", State::Ok,
                QStringLiteral("%1 card(s): %2.").arg(devices.size()).arg(names.join(", ")));
        }
        add("GPU-02", Group::Gpu, "Driver recent enough", State::NotMeasured, notYet());

        int incidents = 0;
        QString lastIncident;
        for (const auto& value : report.value("incidents").toArray()) {
            const auto incident = value.toObject();
            const auto source = incident.value("source").toString();
            if (source == "Display" || source == "nvlddmkm") {
                if (!incidents++) lastIncident = incident.value("utc").toString();
            }
        }
        double hottest = -1;
        for (const auto& value : devices) hottest = qMax(hottest, value.toObject().value("temperature_c").toDouble(-1));
        if (hottest < 0 && !report.contains("incidents")) {
            add("GPU-04", Group::Gpu, "Temperature and driver incidents", State::NotMeasured, "No temperature and no Windows incidents were read.");
        } else {
            QStringList parts;
            if (hottest >= 0) parts << QStringLiteral("hottest card %1 °C").arg(qRound(hottest));
            parts << (incidents ? QStringLiteral("%1 graphics driver incident(s) in two days, the last at %2").arg(incidents).arg(lastIncident)
                                : QStringLiteral("no graphics driver incident in two days"));
            add("GPU-04", Group::Gpu, "Temperature and driver incidents", incidents ? State::Watch : State::Ok, sentence(parts.join("; ")), here);
        }

        if (r.gpuLoad < 0)
            add("GPU-05", Group::Gpu, "GPU not used by another program", State::NotMeasured, "The GPU load was not read.");
        else
            add("GPU-05", Group::Gpu, "GPU not used by another program", verdict.kind == Reader::MiningVerdict::Busy ? State::Watch : State::Ok,
                verdict.kind == Reader::MiningVerdict::Busy ? verdict.text : QStringLiteral("GPU at %1 %.").arg(qRound(r.gpuLoad)), here);
    }

    void updater()
    {
        const auto software = r.sample.value("software").toObject();
        const auto components = software.value("components").toArray();
        if (!software.value("available").toBool() || components.isEmpty()) {
            add("UPD-01", Group::Updater, "Installed versions recognised", State::NotMeasured, "The installed versions were not read.");
        } else {
            QStringList known, unknown;
            for (const auto& value : components) {
                const auto c = value.toObject();
                if (c.value("state") == "unidentified") unknown << c.value("id").toString();
                else known << c.value("id").toString() + ' ' + c.value("version").toString();
            }
            add("UPD-01", Group::Updater, "Installed versions recognised", unknown.isEmpty() ? State::Ok : State::Watch,
                unknown.isEmpty() ? sentence(known.join(", ")) : "Not recognised: " + sentence(unknown.join(", ")), version, "open_versions");
        }
        if (r.nodes.isEmpty())
            add("UPD-04", Group::Updater, "Version matches the network", State::NotMeasured, "The nodes were not tested yet.");
        else if (std::count(troubles.cbegin(), troubles.cend(), Cause::Version) > 0)
            add("UPD-04", Group::Updater, "Version matches the network", State::Problem,
                "A node gives an answer this version does not expect: check that Horizon is up to date.", version, "check_updates");
        else
            add("UPD-04", Group::Updater, "Version matches the network", State::Ok, QStringLiteral("The nodes answer as this version expects."));
        after("UPD-04", {"NET-02"});
    }

    // One red line per cause: a check whose upstream failed (or waits) waits for the root cause. An OK measured on
    // top of a failed check is not trusted either: it waits too.
    void resolve()
    {
        QHash<QString, int> index;
        for (int i = 0; i < checks.size(); ++i) index.insert(checks[i].id, i);
        // A few passes: a check may depend on one listed after it (ENG-03 on TIX-01).
        for (int pass = 0; pass < 4; ++pass)
        for (auto& c : checks) {
            if (c.state == State::NotApplicable) continue;
            if (c.state == State::Waiting && !c.dependsOn.isEmpty()) {
                // Follow an explicit wait to its root.
                const auto it = index.find(c.dependsOn);
                if (it != index.end() && checks[*it].state == State::Waiting && !checks[*it].dependsOn.isEmpty())
                    c.dependsOn = checks[*it].dependsOn;
                continue;
            }
            for (const auto& id : upstream.value(c.id)) {
                const auto it = index.find(id);
                if (it == index.end()) continue;
                const auto& up = checks[*it];
                if (up.state != State::Problem && up.state != State::Waiting) continue;
                c.state = State::Waiting;
                c.dependsOn = up.state == State::Waiting && !up.dependsOn.isEmpty() ? up.dependsOn : up.id;
                c.action.clear();
                break;
            }
        }
    }
};

} // namespace

QList<Check> runChecks(const QJsonObject& report, const QJsonArray& history)
{
    return Checker(report, history).run();
}

const char* checkStateName(CheckState state)
{
    switch (state) {
    case CheckState::Ok: return "OK";
    case CheckState::Watch: return "To watch";
    case CheckState::Problem: return "Problem";
    case CheckState::NotMeasured: return "Not measured";
    case CheckState::Waiting: return "Waiting";
    case CheckState::NotApplicable: return "Not applicable";
    }
    return "";
}

const char* checkGroupName(CheckGroup group)
{
    switch (group) {
    case CheckGroup::System: return "System";
    case CheckGroup::Network: return "Network";
    case CheckGroup::Chain: return "Chain";
    case CheckGroup::Wallet: return "Wallet";
    case CheckGroup::Engine: return "Engine and mining";
    case CheckGroup::Tickets: return "Tickets and audits";
    case CheckGroup::Gpu: return "GPU";
    case CheckGroup::Updater: return "Updates";
    }
    return "";
}

CheckCounts countChecks(const QList<Check>& checks)
{
    CheckCounts n;
    for (const auto& c : checks) {
        switch (c.state) {
        case CheckState::Ok: ++n.ok; break;
        case CheckState::Watch: ++n.watch; break;
        case CheckState::Problem: ++n.problem; break;
        case CheckState::NotMeasured: ++n.notMeasured; break;
        case CheckState::Waiting: ++n.waiting; break;
        case CheckState::NotApplicable: ++n.notApplicable; break;
        }
    }
    return n;
}

} // namespace pgn::diagnostics
