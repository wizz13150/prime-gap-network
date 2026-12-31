// The first-start assistant, without its window (app/horizon_first_run.h).
//
// What these tests guarantee:
//  * the assistant is offered once for each version, on a new or an already used installation
//    (Alex, 17 Dec 2026);
//  * an installation that was used before (any single trace) opens it on the choices already
//    made: confirming or closing it changes nothing, and never starts mining by itself;
//  * a special launch (updater, restart, bench, hidden start) neither shows nor marks;
//  * a crash while it is on screen, or closing it, does not bring it back for that version;
//  * a new chain or "Reset Horizon data" does not bring it back;
//  * the answers are written where the normal start reads them, the role included, and a
//    Light Miner choice takes effect as soon as the chain allows that role.
#include "app/horizon_first_run.h"
#include "app/horizon_first_run_core.h"
#include "app/mining_at_opening.h"

#include <QCoreApplication>
#include <QEventLoop>
#include <QTemporaryDir>
#include <functional>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

using namespace pgn::app;

namespace {

int checks = 0;
void need(bool condition, const std::string& why)
{
    ++checks;
    if (!condition) throw std::runtime_error(why);
}

const QString genesis = QStringLiteral("551f12d3bf09cd5a48522b80be1846b2df42713422ef93602ceaf86aaa7437bd");
const QString otherGenesis(64, 'e');

void touch(const QString& path)
{
    need(QDir().mkpath(QFileInfo(path).absolutePath()), "fixture folder");
    QFile file(path);
    need(file.open(QIODevice::WriteOnly) && file.write("x") == 1, "fixture file");
}

QByteArray content(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray("<missing>");
}

// One installation: its own Horizon home, settings file and data root, as at a real start.
struct Installation {
    QTemporaryDir folder;
    QString settingsFile, dataRoot, coreRuntime, rolePath;

    explicit Installation(const QString& chain = genesis)
    {
        need(folder.isValid(), "temporary installation");
        qputenv("PGN_HORIZON_HOME", QDir(folder.path()).filePath("PGN").toUtf8());
        need(horizonHome() == QDir(folder.path()).filePath("PGN"), "isolated Horizon home");
        settingsFile = QDir(folder.path()).filePath("PGN/PGN Horizon.ini");
        need(QDir().mkpath(horizonHome()), "home");
        {
            // What installHorizonSettings leaves on a new installation.
            QSettings settings(settingsFile, QSettings::IniFormat);
            settings.setValue("horizon/settings_imported", true);
            settings.setValue("horizon/settings_imported_keys", 0);
        }
        bind(chain);
    }
    // The data root of a chain, with the window lease every start takes before the assistant.
    void bind(const QString& chain)
    {
        dataRoot = QDir(horizonStateRoot()).filePath("data/" + chain);
        touch(dataRoot + "/.horizon-ui-" + chain + ".lock");
        coreRuntime = horizonCoreProfileDirectory(chain, true);
        rolePath = horizonRoleFile(dataRoot);
    }
    std::unique_ptr<QSettings> settings() const { return std::make_unique<QSettings>(settingsFile, QSettings::IniFormat); }
    QStringList traces() const { return inspectFirstRunTraces(*settings(), firstRunPlaces(dataRoot, coreRuntime)); }
    FirstRunDecision begin(const FirstRunLaunch& launch) const
    {
        auto stored = settings();
        return beginFirstRun(*stored, launch);
    }
    bool used(const FirstRunLaunch& launch) const { return firstRunInstallationUsed(*settings(), traces(), launch); }
    QVariant value(const char* key) const { return settings()->value(key); }
    bool marked() const { return firstRunDone(*settings()); }
};

FirstRunLaunch ordinary(QStringList extra = {})
{
    FirstRunLaunch launch;
    launch.arguments = QStringList{QStringLiteral("PGN-Horizon.exe")} + extra;
    launch.roleChoiceOffered = true;
    launch.version = QStringLiteral("0.1.0-beta.132");
    return launch;
}

void newInstallation()
{
    Installation fresh;
    need(fresh.traces().isEmpty(), "a new installation has no trace: " + fresh.traces().join(", ").toStdString());
    need(!fresh.marked(), "nothing is marked before the first start");
    {
        auto settings = fresh.settings();
        need(decideFirstRun(*settings, ordinary()) == FirstRunDecision::Show, "the assistant is offered");
        need(!firstRunDone(*settings), "deciding writes nothing");
    }
    // Empty folders created by an installer or an earlier glance are not a use.
    for (const auto* folder : {"chain", "wallet", "wallet/551f12d3bf09cd5a"}) QDir(horizonHome()).mkpath(QString::fromLatin1(folder));
    for (const auto* folder : {"node/testnet", "engine", "updates/installation/cohorts", "cache"})
        QDir(horizonStateRoot()).mkpath(QString::fromLatin1(folder));
    touch(horizonStateRoot() + "/updates/installation/current.json");
    need(fresh.traces().isEmpty(), "empty folders and the installed versions are not traces");

    // The marker is written before the assistant is displayed: a crash, a kill or a power
    // cut while it is on screen can never bring it back.
    need(!fresh.used(ordinary()), "a new installation opens on the defaults");
    need(fresh.begin(ordinary()) == FirstRunDecision::Show, "first start: show");
    need(fresh.marked() && fresh.value(first_run_key::outcome) == "shown", "marked as shown before the display");
    need(!fresh.value(first_run_key::utc).toString().isEmpty(), "the first start is dated");
    need(fresh.begin(ordinary()) == FirstRunDecision::AlreadyDone, "second start: never again");
    need(fresh.traces().isEmpty() && fresh.value(first_run_key::outcome) == "shown", "its own marker is not a trace");
}

void markerWins()
{
    Installation used;
    {
        auto settings = used.settings();
        need(beginFirstRun(*settings, ordinary()) == FirstRunDecision::Show && markFirstRun(*settings, "completed", "Full Node"), "marker written");
    }
    for (const auto& launch : {ordinary(), ordinary({"--start-minimized"}), ordinary({"--update-healthcheck"})})
        need(used.begin(launch) == FirstRunDecision::AlreadyDone, "the marker decides alone");
    touch(used.dataRoot + "/startup-role.v1");
    need(used.begin(ordinary()) == FirstRunDecision::AlreadyDone && used.value(first_run_key::outcome) == "completed",
         "traces do not rewrite a finished assistant");
}

// An existing installation that updates: one trace is enough, whichever it is.
void existingInstallations()
{
    struct Trace { const char* what; std::function<void(Installation&)> leave; };
    const std::vector<Trace> traces{
        {"profile name written by every earlier version", [](Installation& i) { i.settings()->setValue("public/profileName", "PGN"); }},
        {"any other setting", [](Installation& i) { i.settings()->setValue("mining/lastDevice", "GPU-1"); }},
        {"settings imported from an older version", [](Installation& i) { i.settings()->setValue("horizon/settings_imported_keys", 20); }},
        {"role file of this chain", [](Installation& i) { touch(i.rolePath); }},
        {"role file of another chain", [](Installation&) { touch(horizonStateRoot() + "/data/" + otherGenesis + "/startup-role.v1"); }},
        {"Light Miner folder", [](Installation& i) { QDir().mkpath(i.dataRoot + "/light-worker"); }},
        {"runtime folder of another chain", [](Installation&) { QDir().mkpath(horizonStateRoot() + "/data/" + otherGenesis + "/runtime"); }},
        {"wallet configuration of the node", [](Installation& i) { touch(i.coreRuntime + "/wallet-core.json"); }},
        {"chain data", [](Installation&) { touch(horizonChainDirectory(genesis) + "/testnet/blocks/blk00000.dat"); }},
        {"wallet folder", [](Installation&) { touch(horizonWalletDirectory(genesis) + "/PGN/wallet.dat"); }},
        {"engine state", [](Installation&) { touch(horizonEngineDirectory(genesis) + "/state.json"); }},
        {"migration record", [](Installation&) { touch(horizonStateRoot() + "/migration/" + genesis + ".json"); }},
    };
    for (const auto& trace : traces) {
        Installation existing;
        trace.leave(existing);
        need(!existing.traces().isEmpty(), std::string("seen as a trace: ") + trace.what);
        need(existing.used(ordinary()), std::string("opens on the current choices: ") + trace.what);
        need(existing.begin(ordinary()) == FirstRunDecision::Show, std::string("shown all the same: ") + trace.what);
        need(existing.begin(ordinary()) == FirstRunDecision::AlreadyDone, std::string("once for this version: ") + trace.what);
    }
    {
        // A data root outside the home (explicit folder) and a node configuration elsewhere.
        Installation existing;
        QTemporaryDir elsewhere;
        existing.dataRoot = elsewhere.path() + "/data";
        QDir().mkpath(existing.dataRoot + "/testnet");
        need(existing.used(ordinary()), "a used data root outside the home");
    }
    {
        Installation existing;
        QTemporaryDir elsewhere;
        existing.coreRuntime = elsewhere.path();
        touch(existing.coreRuntime + "/wallet-core.json");
        need(existing.used(ordinary()), "a node configuration outside the home");
    }
    {
        // Data moved from an older version, or a reset, in this very launch.
        Installation existing;
        auto launch = ordinary();
        launch.dataMovedOrReset = true;
        need(existing.used(launch) && existing.begin(launch) == FirstRunDecision::Show, "a migration or a reset just ran");
    }
    {
        // The updater: its health check changes nothing, nor does its restart. The assistant comes at the ordinary start after.
        Installation existing;
        existing.settings()->setValue("public/profileName", "Wizz_31");
        for (const auto* flag : {"--update-healthcheck", "--resume-mining"})
            need(existing.begin(ordinary({QString::fromLatin1(flag)})) == FirstRunDecision::NotThisLaunch && !existing.marked(),
                 std::string("the updater's own launches write nothing: ") + flag);
        need(existing.begin(ordinary()) == FirstRunDecision::Show, "shown at the next ordinary start");
        need(existing.begin(ordinary()) == FirstRunDecision::AlreadyDone, "and not at the second one");
    }
}

// Alex, 17 Dec 2026: "il faut toujours qu'il se lance la première fois", on the choices already made.
void everyNewVersion()
{
    Installation old;
    // An installation of Beta 130: its assistant was finished, or it was marked without seeing it.
    for (const auto* outcome : {"completed", "existing-installation"}) {
        auto settings = old.settings();
        settings->remove(first_run_key::version);
        markFirstRun(*settings, QString::fromLatin1(outcome));
        settings.reset();
        need(old.used(ordinary()) && old.begin(ordinary()) == FirstRunDecision::Show, std::string("shown after an update from ") + outcome);
        need(old.begin(ordinary()) == FirstRunDecision::AlreadyDone, "second launch of the same version: not shown");
    }
    auto next = ordinary();
    next.version = QStringLiteral("0.1.0-beta.133");
    need(old.begin(next) == FirstRunDecision::Show && old.begin(next) == FirstRunDecision::AlreadyDone, "and once for the version after");
}

QMap<QString, QVariant> everything(const QSettings& settings)
{
    QMap<QString, QVariant> all;
    for (const auto& key : settings.allKeys())
        if (!key.startsWith("onboarding/first_run_") && key != first_run_key::autoMine) all.insert(key, settings.value(key));
    return all;
}

// The updater starts the new version once, for its health check, and that window stays open.
void afterTheUpdater()
{
    Installation used;
    QTemporaryDir place;
    const auto cohort = [&](const char* name) { const auto path = place.filePath(QString("installation/cohorts/") + name); QDir().mkpath(path); return path; };
    const auto store = place.filePath("installation"), before = cohort("0123456789abcdef0123"), after = cohort("abcdef0123456789abcd");
    const auto select = [&](const QString& path, const QString& chain) {
        QFile file(store + "/current.json");
        need(file.open(QIODevice::WriteOnly | QIODevice::Truncate) &&
             file.write(QJsonDocument(QJsonObject{{"schema", "PGN_ACTIVE_COHORT_V1"}, {"genesis_hash", chain}, {"cohort", path}}).toJson()) > 0, "selector fixture");
    };
    // Alex, 18 Dec 2026: only a release freshly downloaded brings the assistant. A copy of the updater is one of its cohorts.
    need(installedByUpdater(store, after) && installedByUpdater(store, before), "a cohort of the updater");
    need(installedByUpdater(QDir::toNativeSeparators(store).toUpper(), QDir::toNativeSeparators(after)),
         "Windows paths: separators and case do not matter");
    QDir().mkpath(place.filePath("b71"));
    QDir().mkpath(place.filePath("installation/cohorts/0123"));
    need(!installedByUpdater(store, place.filePath("b71")), "a release downloaded or put in place by hand");
    need(!installedByUpdater(store, place.filePath("installation/cohorts/0123")), "only the updater's own names");
    need(!installedByUpdater(store, place.filePath("installation/cohorts/abcdef0123456789abcd/sub")), "not a folder inside a cohort");
    need(!installedByUpdater({}, after), "no update store: never");
    auto launch = ordinary();
    launch.installedByUpdater = true;
    launch.arguments.append("--update-healthcheck");
    launch.arguments.append("--start-minimized");
    need(saveHorizonRole(used.rolePath, HorizonRole::LightMiner), "role fixture");
    auto settings = used.settings();
    pgn::ui::savePublicProfileDraft(*settings, "Wizz_31");
    {
        // Beta 131, seen: its assistant was finished.
        auto stored = used.settings();
        stored->setValue(first_run_key::version, "0.1.0-beta.131");
        markFirstRun(*stored, "completed");
    }
    const auto untouched = everything(*settings);
    need(used.begin(launch) == FirstRunDecision::NotThisLaunch && everything(*settings) == untouched &&
             used.value(first_run_key::version) == "0.1.0-beta.131",
         "the health check neither shows nor marks");

    need(!updateKept(store, genesis, after), "no selector yet");
    select(before, genesis);
    need(!updateKept(store, genesis, after), "the previous version is still selected");
    select(after, "another chain");
    need(!updateKept(store, genesis, after), "another chain");
    select(after, genesis);
    need(updateKept(store, genesis, after), "the update is kept");

    need(used.begin(firstRunAfterUpdate(launch)) == FirstRunDecision::Updated, "kept: no assistant over the open window");
    need(used.value(first_run_key::version) == launch.version && used.value(first_run_key::outcome) == "completed" &&
             everything(*settings) == untouched,
         "only the version is noted as seen: no choice, no role, no mining changes");
    auto updated = ordinary();
    updated.installedByUpdater = true;
    need(used.begin(updated) == FirstRunDecision::AlreadyDone, "nor at the next starts");
    updated.version = QStringLiteral("0.1.0-beta.133");
    need(used.begin(updated) == FirstRunDecision::Updated && used.value(first_run_key::version) == updated.version,
         "a start of a version the updater installed, its health check closed before the update was kept: noted, not shown");
    auto downloaded = ordinary();
    downloaded.version = QStringLiteral("0.1.0-beta.134");
    need(used.begin(downloaded) == FirstRunDecision::Show, "a release downloaded afterwards still brings it");
    {
        Installation fresh;
        need(fresh.begin(updated) == FirstRunDecision::Updated && fresh.marked() && fresh.value(first_run_key::outcome) == "updated",
             "never seen, installed by the updater: marked without showing");
        need(fresh.begin(updated) == FirstRunDecision::AlreadyDone, "once");
    }

    for (const bool mining : {true, false}) {
        auto current = currentFirstRunAnswers(*settings, HorizonRole::LightMiner, false);
        current.autoMine = mining;  // what the window is doing
        QStringList changes;
        FirstRunHooks hooks;
        hooks.forgetMining = [&] { changes.append("forget"); };
        hooks.changeRole = [&](HorizonRole role) { changes.append("role " + horizonRoleLabel(role)); return true; };
        hooks.changeMining = [&](bool on) { changes.append(on ? "start" : "stop"); };
        const auto settingsBefore = everything(*settings);
        const auto roleFile = content(used.rolePath);
        const auto unchanged = [&] { return changes.isEmpty() && everything(*settings) == settingsBefore && content(used.rolePath) == roleFile; };
        applyFirstRun(current, *settings, used.rolePath, "completed", hooks, &current);
        need(unchanged(), "confirmed as it was: mining is neither stopped nor started, nothing is written");
        closeFirstRun(*settings, used.rolePath, &current);
        need(unchanged() && !FirstRunAutoMining(*settings).pending(), "closed: the same");
        {
            auto every = current;
            every.mineAtEveryOpening = true;
            applyFirstRun(every, *settings, used.rolePath, "completed", hooks, &current);
            need(settings->value(first_run_key::mineAtEveryOpening).toBool() &&
                 currentFirstRunAnswers(*settings, HorizonRole::LightMiner, mining).mineAtEveryOpening,
                 "every opening: kept and read back");
            every.mineAtEveryOpening = false;
            applyFirstRun(every, *settings, used.rolePath, "completed", hooks, &current);
            need(!settings->value(first_run_key::mineAtEveryOpening).toBool(), "every opening: switched off");
            settings->remove(first_run_key::mineAtEveryOpening);
            changes.clear();
        }

        auto other = current;
        other.autoMine = !mining;
        applyFirstRun(other, *settings, used.rolePath, "completed", hooks, &current);
        need(changes == QStringList{mining ? "stop" : "start"}, "only the box that changed acts, by the window's own control");
        changes.clear();
        other = current;
        other.role = HorizonRole::FullNode;
        applyFirstRun(other, *settings, used.rolePath, "completed", hooks, &current);
        need(changes == QStringList{"role " + horizonRoleLabel(HorizonRole::FullNode)} && content(used.rolePath) == roleFile,
             "a new role goes to the usual mode switch, which writes it");
    }
    FirstRunAutoMining wish(*settings);
    need(!wish.pending(), "no wish");
    wish.wish(*settings);
    need(wish.due(0) && FirstRunAutoMining(*settings).pending(), "ticked over the window: tried now, and kept for a restart");
    wish.settle(*settings);
    need(!FirstRunAutoMining(*settings).pending(), "and it ends with the first request");
}

void currentChoicesKept()
{
    {
        // A Light Miner with a published name, a corpus folder of its own, not mining.
        Installation used;
        QTemporaryDir disk;
        const auto corpus = QDir::cleanPath(QDir(disk.path()).filePath("pgn-corpus"));
        need(saveHorizonRole(used.rolePath, HorizonRole::LightMiner), "role fixture");
        auto settings = used.settings();
        pgn::ui::savePublicProfileDraft(*settings, "Wizz_31");
        pgn::ui::confirmSavedSocialProfile(*settings, "Wizz_31");
        settings->setValue(first_run_key::extraCorpusWanted, true);
        need(setExtraCorpusDirectory(*settings, corpus).isEmpty(), "corpus fixture");
        need(used.begin(ordinary()) == FirstRunDecision::Show, "shown");
        const auto role = readStartupRole(true, false, used.rolePath).role;
        const auto current = currentFirstRunAnswers(*settings, role, false);
        need(current.role == HorizonRole::LightMiner && current.name == "Wizz_31" && current.publishName && current.extraCorpusWanted &&
             current.extraCorpusFolder == corpus && !current.autoMine && current.existingCoreFolder.isEmpty(), "every earlier choice is taken up");
        int forgotten = 0;
        FirstRunHooks hooks;
        hooks.forgetMining = [&] { ++forgotten; };
        const auto before = everything(*settings);
        const auto roleFile = content(used.rolePath);
        auto confirmed = current;
        confirmed.extraCorpusWanted = false;  // the card gives no corpus for a Light Miner
        confirmed.extraCorpusFolder.clear();
        const auto applied = applyFirstRun(confirmed, *settings, used.rolePath, "completed", hooks, &current);
        need(applied.warnings.isEmpty() && applied.roleSaved, "confirmed without warning");
        need(everything(*settings) == before && content(used.rolePath) == roleFile, "confirming changes nothing: still a Light Miner");
        need(!FirstRunAutoMining(*settings).pending() && forgotten == 1, "a computer that was not mining does not start to mine");
        closeFirstRun(*settings, used.rolePath, &current);
        need(everything(*settings) == before && content(used.rolePath) == roleFile &&
             settings->value(first_run_key::outcome) == "closed", "closing changes nothing either");
    }
    {
        // The saved Light Miner choice of a chain that cannot run it yet: shown as the Full Node it runs, and the file stays.
        Installation used;
        need(saveHorizonRole(used.rolePath, HorizonRole::LightMiner), "role fixture");
        const auto roleFile = content(used.rolePath);
        auto settings = used.settings();
        const auto current = currentFirstRunAnswers(*settings, HorizonRole::FullNode, false);
        applyFirstRun(current, *settings, used.rolePath, "completed", {}, &current);
        need(content(used.rolePath) == roleFile, "an unchanged role is not written again");
    }
    {
        // "Start mining every time Horizon opens": each opening finds the last cards that mined.
        Installation used;
        const QString data = QFileInfo(used.rolePath).absolutePath(), chain(64, 'a'), other(64, 'b');
        const QJsonObject one{{"kind", "gpu"}, {"device", "GPU-1"}}, two{{"kind", "gpu"}, {"device", "GPU-2"}};
        QDir().mkpath(data);
        need(miningAtOpening(data, chain).isEmpty(), "nothing has mined yet");
        rememberMiningStart(data, chain, {one});
        rememberMiningStart(data, chain, {one, two});
        rememberMiningStart(data, chain, {two});  // Stop on the first card
        rememberMiningStart(data, chain, {});     // Stop on the second one
        saveMiningAtOpening(data, chain, {});     // closed while nothing mines
        need(miningAtOpening(data, chain) == QJsonArray({one, two}), "a Stop before the close leaves the next opening without mining");
        need(miningAtOpening(data, chain).size() == 2, "the second opening in a row does not mine");
        need(miningAtOpening(data, other).isEmpty(), "the cards of another chain");
        saveMiningAtOpening(data, chain, {two});  // closed while one card mines
        need(miningAtOpening(data, chain) == QJsonArray({two}), "the cards mining at the close");
        QFile damaged(miningOpeningPath(data));
        need(damaged.open(QIODevice::WriteOnly) && damaged.write("{") == 1, "damage");
        damaged.close();
        need(miningAtOpening(data, chain).isEmpty(), "a damaged file");
    }
    {
        // Was mining: cut off, closed normally, or still waiting for its first start.
        Installation used;
        auto settings = used.settings();
        need(!currentFirstRunAnswers(*settings, HorizonRole::FullNode, false).autoMine, "nothing says it was mining: not ticked");
        need(currentFirstRunAnswers(*settings, HorizonRole::FullNode, true).autoMine, "cut off while mining: ticked");
        rememberMiningAtClose(*settings, false);
        need(!currentFirstRunAnswers(*settings, HorizonRole::FullNode, false).autoMine, "closed while idle: not ticked");
        rememberMiningAtClose(*settings, true);
        rememberMiningAtClose(*settings, false);  // the second close of the same window
        auto current = currentFirstRunAnswers(*settings, HorizonRole::FullNode, false);
        need(current.autoMine, "closed while mining: ticked");
        closeFirstRun(*settings, used.rolePath, &current);
        need(!FirstRunAutoMining(*settings).pending(), "closing the assistant starts nothing");
        applyFirstRun(current, *settings, used.rolePath, "completed", {}, &current);
        need(FirstRunAutoMining(*settings).pending(), "confirming resumes the mining");
    }
    {
        // Beta 130 forgets its mining at a normal close: the engine log of this computer tells, never the wallet.
        const auto write = [](const QString& path, const QByteArray& text, const QDateTime& when) {
            touch(path);
            QFile file(path);
            need(file.open(QIODevice::ReadWrite | QIODevice::Truncate) && file.write(text) == text.size() && file.flush() &&
                 file.setFileTime(when, QFileDevice::FileModificationTime), "log fixture");
        };
        const auto closed = QDateTime::currentDateTimeUtc().addDays(-1);
        const QByteArray on = R"({"d":{"by":"device card","on":true},"kind":"mining_request","n":1})" "\n";
        const QByteArray off = R"({"d":{"by":"device card","on":false},"kind":"mining_request","n":2})" "\n";
        const QByteArray other = R"({"d":{"by":"device card"},"kind":"mining_request_refused","n":3})" "\n";
        const auto flight = [](const Installation& i, int n) { return i.dataRoot + QString("/diagnostics/flight/flight-00000%1.jsonl").arg(n); };
        const auto engine = [](const Installation& i) { return i.dataRoot + "/light-worker/native-worker.log"; };
        {
            // A computer that only watches, with the wallet and the key of a miner: it never mined, it stays idle.
            Installation watcher;
            touch(watcher.dataRoot + "/light-worker/work-key.dpapi");
            touch(watcher.dataRoot + "/light-worker/wallet-history.sqlite");
            touch(watcher.coreRuntime + "/wallet-core.json");
            touch(horizonWalletDirectory(genesis) + "/PGN/wallet.dat");
            watcher.settings()->setValue("public/profileName", "Wizz_31");
            write(flight(watcher, 1), other, closed);
            need(!minedUntilLastClose(watcher.dataRoot), "no engine log: this computer was not mining");
            auto settings = watcher.settings();
            const auto current = currentFirstRunAnswers(*settings, HorizonRole::FullNode, minedUntilLastClose(watcher.dataRoot));
            need(!current.autoMine, "the box stays empty");
            applyFirstRun(current, *settings, watcher.rolePath, "completed", {}, &current);
            need(!FirstRunAutoMining(*settings).pending(), "and confirming never starts mining");
        }
        Installation miner;
        write(engine(miner), "{}\n", closed.addSecs(-1800));
        need(minedUntilLastClose(miner.dataRoot), "an engine log and no flight log");
        write(flight(miner, 1), off + on, closed.addSecs(-7200));
        write(flight(miner, 2), other, closed);
        need(minedUntilLastClose(miner.dataRoot), "mining until the last close, its request in an earlier file");
        write(flight(miner, 2), on + off, closed);
        need(!minedUntilLastClose(miner.dataRoot), "stopped by the user before the close");
        write(flight(miner, 2), on, closed);
        write(engine(miner), "{}\n", closed.addDays(-3));
        need(!minedUntilLastClose(miner.dataRoot), "idle for days before the last close");
        need(!minedUntilLastClose({}), "no data root");
    }
    {
        // Choices that are changed are written.
        Installation used;
        auto settings = used.settings();
        pgn::ui::savePublicProfileDraft(*settings, "Ada");
        settings->setValue("public/publishDeclined", true);
        settings->setValue(first_run_key::extraCorpusWanted, true);
        const auto current = currentFirstRunAnswers(*settings, HorizonRole::FullNode, false);
        need(current.name == "Ada" && !current.publishName, "a name kept on this computer is not agreed to");
        auto changed = current;
        changed.role = HorizonRole::LightMiner;
        changed.publishName = true;
        applyFirstRun(changed, *settings, used.rolePath, "completed", {}, &current);
        need(readHorizonRole(true, used.rolePath).role == HorizonRole::LightMiner && pgn::ui::confirmedSocialProfileName(*settings) == "Ada" &&
             !settings->contains("public/publishDeclined"), "a new role and a new agreement are saved");
        need(settings->value(first_run_key::extraCorpusWanted).toBool(), "the corpus wish outlives a Light Miner choice");
        const auto agreed = currentFirstRunAnswers(*settings, HorizonRole::FullNode, false);
        auto emptied = agreed;
        emptied.name.clear();
        emptied.publishName = false;
        emptied.extraCorpusWanted = false;
        applyFirstRun(emptied, *settings, used.rolePath, "completed", {}, &agreed);
        need(settings->value("public/profileName") == "PGN" && !settings->value("public/profileChosen").toBool() &&
             !settings->contains(first_run_key::extraCorpusWanted), "an emptied name and an unticked corpus are saved too");
    }
    {
        // The node already configured is the one shown.
        Installation used;
        FirstRunFindings found;
        showConfiguredCore(found, used.coreRuntime);
        need(found.walletFolder.isEmpty() && found.chainFolder.isEmpty(), "no configuration, nothing shown");
        need(QDir().mkpath(used.coreRuntime), "profile folder");
        QFile profile(used.coreRuntime + "/wallet-core.json");
        need(profile.open(QIODevice::WriteOnly) &&
             profile.write(R"({"chain":"test","data_directory":"D:/PGNCore","wallet":"PGN","wallet_directory":"D:/Wallets"})") > 0, "profile fixture");
        profile.close();
        showConfiguredCore(found, used.coreRuntime);
        need(QDir::fromNativeSeparators(found.walletFolder) == "D:/Wallets" &&
             QDir::fromNativeSeparators(found.chainFolder) == "D:/PGNCore/testnet", "the existing node and wallet are shown");
    }
}

void specialLaunches()
{
    for (const auto* flag : {"--start-hidden", "--start-minimized", "--update-healthcheck", "--resume-mining",
                             "--developer-legacy-prototype", "--native-timing-audit"}) {
        Installation fresh;
        need(fresh.begin(ordinary({QString::fromLatin1(flag)})) == FirstRunDecision::NotThisLaunch, std::string("not shown with ") + flag);
        need(!fresh.marked(), std::string("not marked with ") + flag);
        need(fresh.begin(ordinary()) == FirstRunDecision::Show, std::string("still offered at the next ordinary start after ") + flag);
    }
    const auto refused = [](const char* why, const std::function<void(FirstRunLaunch&)>& change) {
        Installation fresh;
        auto launch = ordinary();
        change(launch);
        need(fresh.begin(launch) == FirstRunDecision::NotThisLaunch && !fresh.marked(), why);
    };
    refused("an explicit folder is a developer or bench launch", [](FirstRunLaunch& l) { l.arguments.insert(1, "C:/some/root"); });
    refused("developer mode", [](FirstRunLaunch& l) { l.developerLegacy = true; });
    refused("switched off by the environment", [](FirstRunLaunch& l) { l.disabledByEnvironment = true; });
    refused("a chain without a role choice", [](FirstRunLaunch& l) { l.roleChoiceOffered = false; });
    refused("no Horizon home", [](FirstRunLaunch& l) { l.homeAvailable = false; });
    need(firstRunLaunchIsOrdinary(ordinary({"--testnet"})), "an ordinary shortcut option does not hide the assistant");
}

void answersApplied()
{
    {
        // Light Miner with a published name.
        Installation fresh;
        need(fresh.begin(ordinary()) == FirstRunDecision::Show, "shown");
        FirstRunAnswers answers;
        answers.role = HorizonRole::LightMiner;
        answers.name = "  Wizz_31 ";
        answers.publishName = true;
        answers.extraCorpusWanted = true;            // ignored: the corpus belongs to the Full Node
        answers.existingCoreFolder = "C:/ignored";   // ignored for the same reason
        int adoptions = 0;
        FirstRunHooks hooks;
        hooks.adoptCoreFolder = [&](const QString&) { ++adoptions; return QString{}; };
        auto settings = fresh.settings();
        const auto applied = applyFirstRun(answers, *settings, fresh.rolePath, "completed", hooks);
        need(applied.warnings.isEmpty() && applied.roleSaved && applied.nameSaved && applied.publicationAgreed, "applied without warning");
        need(content(fresh.rolePath) == "light-miner\n", "the role file holds the choice");
        need(adoptions == 0 && !applied.corpusWanted && !settings->contains(first_run_key::extraCorpusWanted),
             "Full Node options are not applied to a Light Miner");
        need(settings->value("public/profileName") == "Wizz_31" && settings->value("public/profileDraft") == "  Wizz_31 " &&
             settings->value("public/profileChosen").toBool(), "the name is saved like the profile saves it");
        need(pgn::ui::confirmedSocialProfileName(*settings) == "Wizz_31", "the explicit agreement to publish is recorded");
        need(settings->value(first_run_key::autoMine).toBool() && settings->value(first_run_key::autoMinePending).toBool(),
             "the mining wish is recorded");
        need(firstRunDone(*settings) && settings->value(first_run_key::outcome) == "completed" &&
             settings->value(first_run_key::role) == "Light Miner", "the marker says completed");

        for (const bool issuerFree : {true, false}) {
            const auto started = readStartupRole(true, issuerFree, fresh.rolePath);
            need(started.role == HorizonRole::LightMiner && started.warning.isEmpty() && !horizonRoleUsesLocalCore(started.role),
                 "Horizon starts as the chosen Light Miner, without a local node");
        }
    }
    {
        // Full Node, extra corpus wish with its own folder, an existing node folder, name kept local.
        Installation fresh;
        QTemporaryDir disk;
        const auto corpus = QDir(disk.path()).filePath("pgn-corpus");
        FirstRunAnswers answers;
        answers.name = "Ada";
        answers.extraCorpusWanted = true;
        answers.extraCorpusFolder = corpus;
        answers.existingCoreFolder = "D:/PGNCore";
        answers.autoMine = false;
        QStringList adopted;
        FirstRunHooks hooks;
        hooks.adoptCoreFolder = [&](const QString& folder) { adopted.append(folder); return QString{}; };
        auto settings = fresh.settings();
        const auto applied = applyFirstRun(answers, *settings, fresh.rolePath, "completed", hooks);
        need(applied.warnings.isEmpty() && applied.coreFolderAdopted && adopted == QStringList{"D:/PGNCore"}, "the existing folder is handed over once");
        need(content(fresh.rolePath) == "full-node\n", "Full Node written");
        need(readStartupRole(true, false, fresh.rolePath).role == HorizonRole::FullNode &&
             readStartupRole(true, true, fresh.rolePath).warning.isEmpty(), "Full Node on either kind of chain, quietly");
        need(settings->value(first_run_key::extraCorpusWanted).toBool() && extraCorpusDirectory(*settings) == QDir::cleanPath(corpus),
             "the corpus wish and its folder are kept");
        need(!QFileInfo::exists(corpus), "nothing is created or downloaded for the corpus");
        need(settings->value("public/profileName") == "Ada" && pgn::ui::confirmedSocialProfileName(*settings).isEmpty() &&
             pgn::ui::publicNameOnlySaved(*settings), "without agreement the name stays on this computer");
        need(!settings->value(first_run_key::autoMine).toBool() && !settings->contains(first_run_key::autoMinePending),
             "no automatic mining when it was switched off");
    }
    {
        // Problems are reported, never fatal: the marker is written anyway.
        Installation fresh;
        FirstRunAnswers answers;
        answers.extraCorpusWanted = true;
        answers.extraCorpusFolder = horizonWalletRoot();  // refused: the wallet folder
        answers.existingCoreFolder = "D:/PGNCore";
        FirstRunHooks hooks;
        hooks.adoptCoreFolder = [](const QString&) { return QStringLiteral("No wallet was found in this folder."); };
        auto settings = fresh.settings();
        const auto applied = applyFirstRun(answers, *settings, fresh.rolePath, "completed", hooks);
        need(applied.warnings.size() == 2 && !applied.coreFolderAdopted && applied.warnings[0].contains("No wallet was found"),
             "both problems are reported");
        need(extraCorpusDirectory(*settings) == defaultExtraCorpusDirectory() && settings->value(first_run_key::extraCorpusWanted).toBool(),
             "a refused corpus folder keeps the default place, and the wish");
        need(firstRunDone(*settings), "marked all the same");
        const auto unsupported = applyFirstRun(answers, *settings, fresh.rolePath);
        need(unsupported.warnings.size() == 2 && !unsupported.coreFolderAdopted, "no hook: the folder is reported, not silently dropped");
    }
    // A name that is empty, invalid or the anonymous default is neither saved nor published.
    for (const QString& name : {QString{}, QStringLiteral("   "), QStringLiteral("PGN"), QStringLiteral("***"), QStringLiteral(" - "),
                                QString(49, 'a'), QStringLiteral("bad\nname")}) {
        Installation fresh;
        FirstRunAnswers answers;
        answers.name = name;
        answers.publishName = true;
        auto settings = fresh.settings();
        const auto applied = applyFirstRun(answers, *settings, fresh.rolePath);
        need(!applied.nameSaved && !applied.publicationAgreed && applied.warnings.isEmpty(), "no name saved: " + name.toStdString());
        need(!settings->contains("public/profileName") && !settings->value("public/profileChosen", false).toBool() &&
             !settings->contains("public/confirmedProfileName"), "nothing to publish: " + name.toStdString());
    }
    {
        // The marker is the last thing written: it is absent while the answers are applied.
        Installation fresh;
        FirstRunAnswers answers;
        answers.existingCoreFolder = "D:/PGNCore";
        bool markedDuringApply = true;
        FirstRunHooks hooks;
        hooks.adoptCoreFolder = [&](const QString&) { markedDuringApply = fresh.marked(); return QString{}; };
        auto settings = fresh.settings();
        applyFirstRun(answers, *settings, fresh.rolePath, "completed", hooks);
        need(!markedDuringApply && firstRunDone(*settings), "role and folders first, marker last");
    }
}

// Alex, 9 Dec: closing the assistant before the end counts as finished.
void closedBeforeTheEnd()
{
    Installation fresh;
    need(fresh.begin(ordinary()) == FirstRunDecision::Show, "shown");
    {
        auto settings = fresh.settings();
        const auto applied = closeFirstRun(*settings, fresh.rolePath);
        need(applied.warnings.isEmpty() && applied.roleSaved, "closed cleanly");
        need(firstRunDone(*settings) && settings->value(first_run_key::outcome) == "closed" &&
             settings->value(first_run_key::role) == "Full Node", "marked as closed");
        need(!settings->contains("public/profileName") && pgn::ui::confirmedSocialProfileName(*settings).isEmpty(),
             "no name, nothing to publish");
        need(!settings->value(first_run_key::autoMine).toBool() && !settings->contains(first_run_key::autoMinePending) &&
             !settings->contains(first_run_key::extraCorpusWanted), "no mining and no corpus were agreed to");
    }
    need(content(fresh.rolePath) == "full-node\n", "the default role is written: Full Node");
    // Full Node whatever the chain's own default is.
    need(readStartupRole(true, false, fresh.rolePath).role == HorizonRole::FullNode &&
         readStartupRole(true, true, fresh.rolePath).role == HorizonRole::FullNode, "Horizon starts as a Full Node");
    for (const auto& launch : {ordinary(), ordinary({"--start-minimized"})})
        need(fresh.begin(launch) == FirstRunDecision::AlreadyDone, "it never comes back");
    const auto defaults = firstRunDefaults();
    need(defaults.role == HorizonRole::FullNode && !defaults.autoMine && !defaults.publishName && defaults.name.isEmpty() &&
         !defaults.extraCorpusWanted && defaults.existingCoreFolder.isEmpty(), "the defaults of a closed assistant");
}

void onceForGood()
{
    Installation done;
    need(done.begin(ordinary()) == FirstRunDecision::Show, "shown");
    {
        auto settings = done.settings();
        applyFirstRun(FirstRunAnswers{}, *settings, done.rolePath);
    }
    // A new chain (new genesis): another data root, no role file there, same settings.
    done.bind(otherGenesis);
    need(!QFileInfo::exists(done.rolePath), "the new chain has no role file");
    need(done.begin(ordinary()) == FirstRunDecision::AlreadyDone, "a chain change does not bring the assistant back");

    // "Reset Horizon data": chain, engine and caches go; the settings stay.
    done.bind(genesis);
    touch(horizonChainDirectory(genesis) + "/testnet/blocks/blk00000.dat");
    touch(horizonEngineDirectory(genesis) + "/state.json");
    const auto reset = resetHorizonData(genesis, true, false, {});
    need(reset.ok() && !QFileInfo::exists(horizonChainDirectory(genesis)), "reset done: " + reset.error.toStdString());
    need(QFileInfo::exists(done.settingsFile) && done.begin(ordinary()) == FirstRunDecision::AlreadyDone,
         "a reset does not bring the assistant back");

    // Even with the role file and every data folder gone, the marker holds.
    QString error;
    need(removeTreeWithoutFollowingLinks(horizonStateRoot(), error), "state removed");
    need(done.begin(ordinary()) == FirstRunDecision::AlreadyDone, "the marker alone is enough");
}

void miningWish()
{
    Installation fresh;
    {
        auto settings = fresh.settings();
        FirstRunAutoMining none(*settings);
        need(!none.pending() && !none.due(0), "no wish, no attempt");
        applyFirstRun(FirstRunAnswers{}, *settings, fresh.rolePath);
    }
    auto settings = fresh.settings();
    FirstRunAutoMining wish(*settings, 30000);
    need(wish.pending(), "the wish survives a restart");
    need(wish.due(1000), "first attempt at once");
    need(!wish.due(2000) && !wish.due(30999), "then spaced: no flood of refused requests during a long sync");
    need(wish.due(31000), "and tried again later");
    wish.settle(*settings);
    need(!wish.pending() && !wish.due(100000) && !settings->contains(first_run_key::autoMinePending), "settled once mining was requested");
    need(!FirstRunAutoMining(*fresh.settings()).pending(), "and for good");
    need(settings->value(first_run_key::autoMine).toBool(), "the answer itself is kept for the record");
}

void dataFound()
{
    Installation fresh;
    QTemporaryDir core;
    auto found = inspectFirstRunData(core.path() + "/missing", true);
    need(found.walletFolder.isEmpty() && found.chainFolder.isEmpty() && found.home == horizonHome(), "nothing found");
    need(found.freeBytes > 0 && !firstRunFreeSpaceText(found.freeBytes).isEmpty(), "free space of the home's disk");
    need(firstRunFreeSpaceText(-1).isEmpty() && firstRunFreeSpaceText(qint64(212) << 30) == "212 GB free" &&
         firstRunFreeSpaceText((qint64(5) << 30) + (qint64(1) << 29)) == "5.5 GB free", "free space in plain words");

    touch(core.path() + "/testnet/wallets/PGN/wallet.dat");
    found = inspectFirstRunData(core.path(), true);
    need(found.walletFolder == QDir::toNativeSeparators(core.path() + "/testnet/wallets") && found.chainFolder.isEmpty(), "a wallet, by its name only");
    need(inspectFirstRunData(core.path(), false).walletFolder.isEmpty(), "the other network's folder is not looked at");
    QDir().mkpath(core.path() + "/testnet/blocks");
    need(inspectFirstRunData(core.path(), true).chainFolder == QDir::toNativeSeparators(core.path() + "/testnet"), "chain data");

    // "I have one…": the folder the user points at.
    const auto application = fresh.folder.path() + "/application";
    QDir().mkpath(application);
    need(!inspectExistingCoreFolder({}, true, application).error.isEmpty() &&
         !inspectExistingCoreFolder("relative/folder", true, application).error.isEmpty() &&
         !inspectExistingCoreFolder(core.path() + "/missing", true, application).error.isEmpty(), "not a folder");
    auto chosen = inspectExistingCoreFolder(core.path(), true, application);
    need(chosen.error.isEmpty() && chosen.walletName == "PGN", "one wallet: accepted, " + chosen.error.toStdString());
    touch(core.path() + "/testnet/wallets/second/wallet.dat");
    chosen = inspectExistingCoreFolder(core.path(), true, application);
    need(chosen.error.contains("Several wallets") && chosen.walletName.isEmpty(), "several wallets: opened later from Wallet");
    QTemporaryDir empty;
    QDir().mkpath(empty.path() + "/testnet/blocks");
    need(inspectExistingCoreFolder(empty.path(), true, application).error.contains("No wallet was found"), "a node folder without wallet");
    touch(application + "/core/testnet/wallets/PGN/wallet.dat");
    need(!inspectExistingCoreFolder(application + "/core", true, application).error.isEmpty(), "never inside the application folder");
}

}  // namespace

// WIZZ, 18 Dec 2026: a private update by script replaced the files where Horizon already ran, and the assistant
// of the new version held its start for nine minutes. Alex: it comes with a release freshly downloaded only.
void updatedInPlace()
{
    Installation used;
    QTemporaryDir place;
    const auto b71 = place.filePath("b71"), downloaded = place.filePath("PGN-Horizon-135");
    auto launch = ordinary();
    launch.applicationDirectory = b71;
    need(used.begin(launch) == FirstRunDecision::Show, "the first start from a folder: shown");
    need(used.value(first_run_key::directory).toString() == QDir::cleanPath(b71), "the folder is remembered");
    {
        auto settings = used.settings();
        markFirstRun(*settings, "completed", "Full Node");
    }
    const auto choices = everything(*used.settings());
    launch.version = QStringLiteral("0.1.0-beta.134");
    need(used.begin(launch) == FirstRunDecision::Updated, "new files in the same folder: an update, nothing shown");
    need(used.value(first_run_key::version) == launch.version && used.value(first_run_key::outcome) == "completed" &&
             everything(*used.settings()) == choices,
         "only the version is noted: no choice, no role, no mining changes");
    auto windows = launch;
    windows.applicationDirectory = QDir::toNativeSeparators(b71).toUpper() + "/";
    windows.version = QStringLiteral("0.1.0-beta.135");
    need(used.begin(windows) == FirstRunDecision::Updated, "Windows paths: separators, case and a last slash do not matter");
    auto fresh = launch;
    fresh.applicationDirectory = downloaded;
    fresh.version = QStringLiteral("0.1.0-beta.136");
    need(used.begin(fresh) == FirstRunDecision::Show, "a release unpacked in a new folder still brings it");
    auto hidden = ordinary({"--start-minimized"});
    hidden.applicationDirectory = place.filePath("elsewhere");
    hidden.version = QStringLiteral("0.1.0-beta.137");
    need(used.begin(hidden) == FirstRunDecision::NotThisLaunch &&
             used.value(first_run_key::directory).toString() == QDir::cleanPath(downloaded),
         "a special launch remembers no folder");
    {
        Installation first;
        auto again = ordinary();
        again.applicationDirectory = b71;
        need(first.begin(again) == FirstRunDecision::Show, "never seen on this computer: shown, whatever the folder");
    }
}

// 26 Dec 2026: after a real update to Beta 150 the cards of the other computer were gone and the extra corpus was off,
// until Horizon was opened again. The launch that checks an update is the one that stays: its services start with it.
void servicesAfterAnUpdate()
{
    const auto turn = [](int ms) { QEventLoop loop; QTimer::singleShot(ms, &loop, &QEventLoop::quit); loop.exec(); };
    QObject window;
    need(!servicesHeld(&window), "an ordinary start holds nothing");
    bool kept = false;
    int started = 0;
    holdServicesUntilKept(&window, [&] { return kept; }, [&] { need(!servicesHeld(&window), "free before the rest starts"); ++started; }, 5);
    turn(40);
    need(servicesHeld(&window) && !started, "an update on trial: the stores stay as the previous version left them");
    kept = true;
    turn(40);
    need(!servicesHeld(&window) && started == 1, "the update is kept: the services start in the same window, once");
    window.setProperty("pgn_update_shutdown", true);
    need(servicesHeld(&window), "held again while Horizon closes for the next update");
    window.setProperty("pgn_update_shutdown", false);
    window.setProperty("pgn_closing", true);
    need(servicesHeld(&window), "and while it closes");
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setOrganizationName("PGN");
    QCoreApplication::setApplicationName("PGN Horizon");
    try {
        newInstallation();
        markerWins();
        existingInstallations();
        everyNewVersion();
        currentChoicesKept();
        afterTheUpdater();
        servicesAfterAnUpdate();
        updatedInPlace();
        specialLaunches();
        answersApplied();
        closedBeforeTheEnd();
        onceForGood();
        miningWish();
        dataFound();
    } catch (const std::exception& error) {
        std::cerr << "first run: FAILED after " << checks << " checks: " << error.what() << '\n';
        return 1;
    }
    std::cout << "first run: " << checks << " checks passed\n";
    return 0;
}
