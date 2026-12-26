#pragma once
// First-start assistant (Alex, 9 Dec 2026): the logic, without any widget.
//
// Alex, 17 Dec 2026, replaces the rule of 9 Dec ("once, on a new installation"):
// the assistant shows at the first ordinary start of EVERY new Horizon version,
// always, whatever this computer already holds and however the version came
// (installer or updater), and not again for that version:
//  * the last version shown lives in the Horizon settings file, which no chain
//    change and no "Reset Horizon data" ever touches;
//  * it is written BEFORE the assistant is displayed, so a crash, a kill or a
//    closed assistant can never bring it back for the same version;
//  * an automated or special launch neither shows nor marks. The health check of
//    the updater is one, and it is also the launch that stays open: once the
//    update is kept, the assistant opens over that window, while mining goes on.
// On a new installation the defaults and the pages are those of 9 Dec. On an
// installation that was already used (any trace below) it opens on the choices
// already made: going through it only confirms them, only a choice that was
// changed is written, and closing it changes nothing. Mining is ticked only if
// this computer was mining: an update never makes a computer start to mine.
#include "app/horizon_home.h"
#include "app/horizon_startup_role.h"
#include "ui/public_profile_store.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSettings>
#include <QStorageInfo>
#include <QStringList>
#include <QTimer>
#include <functional>
#include <optional>

namespace pgn::app {

namespace first_run_key {
inline constexpr auto done = "onboarding/first_run_done";
inline constexpr auto outcome = "onboarding/first_run_outcome";
inline constexpr auto utc = "onboarding/first_run_utc";
inline constexpr auto role = "onboarding/first_run_role";
inline constexpr auto version = "onboarding/first_run_version";
inline constexpr auto directory = "onboarding/first_run_directory";
inline constexpr auto miningAtClose = "onboarding/mining_at_close";
inline constexpr auto autoMine = "onboarding/auto_mine";
inline constexpr auto autoMinePending = "onboarding/auto_mine_pending";
// Alex 20 Dec 2026 (Robert): mining restarts at every opening, as it was at the last close.
inline constexpr auto mineAtEveryOpening = "mining/start_at_every_opening";
inline constexpr auto extraCorpusWanted = "storage/extra_corpus_wanted";
}

// What the user chose. The defaults are also what a closed assistant applies,
// except automatic mining: nobody who skipped the pages agreed to it.
struct FirstRunAnswers {
    HorizonRole role{HorizonRole::FullNode};
    bool extraCorpusWanted{};
    QString extraCorpusFolder;   // empty: the default place
    QString existingCoreFolder;  // empty: nothing to bring along
    QString name;                // as typed; empty or invalid: no name is saved
    bool publishName{};          // explicit agreement: a published name is permanent
    bool autoMine{true};
    bool mineAtEveryOpening{};   // every later opening resumes the devices that mined at the close
};

inline FirstRunAnswers firstRunDefaults()
{
    FirstRunAnswers answers;
    answers.autoMine = false;
    return answers;
}

// ---------------------------------------------------------------------------
// Has this installation been used before?
// ---------------------------------------------------------------------------

struct FirstRunPlaces {
    QString home;         // horizonHome()
    QString stateRoot;    // horizonStateRoot()
    QString dataRoot;     // the bound data root of this launch
    QString coreRuntime;  // the folder that holds wallet-core.json
};

inline FirstRunPlaces firstRunPlaces(const QString& dataRoot, const QString& coreRuntime)
{
    return {horizonHome(), horizonStateRoot(), dataRoot, coreRuntime};
}

namespace first_run_detail {
constexpr auto everything = QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System;

// Names only: no file is ever opened, no link is ever followed, and the walk
// stops after a few hundred entries.
inline bool treeHoldsFile(const QString& folder, int depth, int& budget)
{
    const QFileInfo top(folder);
    if (!top.isDir() || top.isSymLink() || top.isJunction()) return top.exists() && !top.isDir();
    for (const auto& entry : QDir(folder).entryInfoList(everything)) {
        if (--budget < 0) return true;  // too much to be a new installation
        if (entry.isSymLink() || entry.isJunction() || !entry.isDir()) return true;
        if (depth > 0 && treeHoldsFile(entry.absoluteFilePath(), depth - 1, budget)) return true;
    }
    return false;
}
inline bool treeHoldsFile(const QString& folder)
{
    int budget = 512;
    return !folder.isEmpty() && treeHoldsFile(folder, 6, budget);
}

// The window lease is written at every start, before the assistant: it is the
// only thing a data root holds on a first start.
inline bool dataRootUsed(const QString& folder)
{
    if (folder.isEmpty() || !QFileInfo(folder).isDir()) return false;
    for (const auto& name : QDir(folder).entryList(everything))
        if (!(name.startsWith(QStringLiteral(".horizon-ui-")) && name.endsWith(QStringLiteral(".lock")))) return true;
    return false;
}

inline bool ownSettingsKey(const QString& key)
{
    return key.startsWith(QStringLiteral("onboarding/")) || key == QStringLiteral("horizon/settings_imported") ||
           key == QStringLiteral("horizon/settings_imported_keys");
}
}  // namespace first_run_detail

// Every trace of an earlier use, in plain words for the flight log. Empty on a
// new installation. One trace is enough to open the assistant on the current choices.
inline QStringList inspectFirstRunTraces(const QSettings& settings, const FirstRunPlaces& places)
{
    using namespace first_run_detail;
    QStringList traces;
    // Any earlier Horizon wrote at least its profile name (public/profileName)
    // and usually much more. Settings copied from an older version count too.
    for (const auto& key : settings.allKeys()) {
        if (ownSettingsKey(key)) continue;
        traces.append(QStringLiteral("setting ") + key);
        break;
    }
    if (settings.value("horizon/settings_imported_keys").toInt() > 0) traces.append(QStringLiteral("imported settings"));

    if (!places.stateRoot.isEmpty()) {
        const QDir state(places.stateRoot);
        // One data root per chain: a role file, a wallet configuration, a Light
        // Miner folder or anything else left by a previous start on ANY chain.
        const QDir data(state.filePath("data"));
        for (const auto& chain : data.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden)) {
            if (!dataRootUsed(chain.absoluteFilePath())) continue;
            traces.append(QStringLiteral("data of chain ") + chain.fileName().left(16));
            break;
        }
        for (const auto* folder : {"node", "engine", "migration"})
            if (treeHoldsFile(state.filePath(QString::fromLatin1(folder))))
                traces.append(QStringLiteral("folder ") + QString::fromLatin1(folder));
    }
    if (!places.home.isEmpty()) {
        const QDir home(places.home);
        for (const auto* folder : {"chain", "wallet"})
            if (treeHoldsFile(home.filePath(QString::fromLatin1(folder))))
                traces.append(QStringLiteral("folder ") + QString::fromLatin1(folder));
    }
    // A data root outside the home (an explicit folder) and the node's own
    // configuration, wherever this launch placed them.
    if (!places.dataRoot.isEmpty() && !horizonPathInside(places.dataRoot, places.stateRoot) && dataRootUsed(places.dataRoot))
        traces.append(QStringLiteral("data root"));
    if (!places.coreRuntime.isEmpty() && QFileInfo::exists(QDir(places.coreRuntime).filePath("wallet-core.json")))
        traces.append(QStringLiteral("wallet configuration"));
    return traces;
}

// ---------------------------------------------------------------------------
// Does this launch show the assistant?
// ---------------------------------------------------------------------------

struct FirstRunLaunch {
    QStringList arguments;      // QCoreApplication::arguments()
    bool roleChoiceOffered{};   // the chain lets the user pick a role
    bool developerLegacy{};
    bool dataMovedOrReset{};    // a migration or a reset ran in this launch
    bool homeAvailable{true};
    bool disabledByEnvironment{};
    QString version;            // the installed release; empty in a developer build
    bool installedByUpdater{};  // this program is a copy the updater installed (installedByUpdater below)
    QString applicationDirectory;  // the folder of this program
};

inline constexpr auto firstRunDisableVariable = "PGN_HORIZON_NO_FIRST_RUN";

// Launches made by the updater, a restart, a test bench or a shortcut that
// starts hidden: nobody is in front of the screen to answer.
inline bool firstRunLaunchIsOrdinary(const FirstRunLaunch& launch)
{
    if (launch.developerLegacy || launch.disabledByEnvironment || !launch.homeAvailable || !launch.roleChoiceOffered)
        return false;
    // An explicit folder as first argument is a developer or bench launch.
    if (launch.arguments.size() > 1 && !launch.arguments.at(1).startsWith(QStringLiteral("--"))) return false;
    for (const auto* flag : {"--start-hidden", "--start-minimized", "--update-healthcheck", "--resume-mining",
                             "--developer-legacy-prototype", "--native-timing-audit"})
        if (launch.arguments.contains(QString::fromLatin1(flag))) return false;
    return true;
}

// The launch that stays open after an update, seen as the ordinary launch it has become.
inline FirstRunLaunch firstRunAfterUpdate(FirstRunLaunch launch)
{
    for (const auto* flag : {"--update-healthcheck", "--start-minimized"}) launch.arguments.removeAll(QString::fromLatin1(flag));
    return launch;
}

// Alex, 18 Dec 2026: the assistant comes with a release freshly downloaded, never with an update from the
// internet. The updater installs each version as <store>/cohorts/<20 hex digits> (horizon_component_install.py)
// and nothing else lives there: a release downloaded or put in place by hand is always somewhere else.
inline bool installedByUpdater(const QString& store, const QString& applicationDirectory)
{
    static const QRegularExpression name(QStringLiteral("^[0-9a-f]{20}$"));
    const QFileInfo running(applicationDirectory);
    return !store.isEmpty() && !applicationDirectory.isEmpty() && name.match(running.fileName()).hasMatch() &&
           QDir::cleanPath(running.absolutePath()).compare(QDir::cleanPath(QDir(store).filePath(QStringLiteral("cohorts"))),
                                                           Qt::CaseInsensitive) == 0;
}

// The updater selects the new version only once its health check has passed.
inline bool updateKept(const QString& store, const QString& genesis, const QString& applicationDirectory)
{
    QFile file(QDir(store).filePath("current.json"));
    if (!file.open(QIODevice::ReadOnly) || file.size() > 128 * 1024) return false;
    const auto selected = QJsonDocument::fromJson(file.readAll()).object();
    const auto running = QFileInfo(applicationDirectory).canonicalFilePath();
    return selected.value("schema") == QStringLiteral("PGN_ACTIVE_COHORT_V1") && selected.value("genesis_hash") == genesis &&
           !running.isEmpty() && QFileInfo(selected.value("cohort").toString()).canonicalFilePath() == running;
}

// The launch the updater opens to check a new version is also the one that stays open once the update is kept. Until
// then the services that write to this computer's own stores (the link between its owner's computers, the extra corpus)
// wait, so that the previous version finds them as it left them; as soon as it is kept they start by themselves
// (26 Dec 2026: they stayed away until Horizon was opened again, and the cards of the other computer were gone).
inline constexpr char updateOnTrial[] = "pgn_update_on_trial";
inline bool servicesHeld(const QObject* window)
{
    return window->property("pgn_closing").toBool() || window->property("pgn_update_shutdown").toBool() || window->property(updateOnTrial).toBool();
}
inline void holdServicesUntilKept(QObject* window, std::function<bool()> kept, std::function<void()> then, int everyMs = 2000)
{
    window->setProperty(updateOnTrial, true);
    auto* clock = new QTimer(window);
    QObject::connect(clock, &QTimer::timeout, window, [window, clock, kept = std::move(kept), then = std::move(then)] {
        if (!kept()) return;
        clock->stop();
        window->setProperty(updateOnTrial, false);
        if (then) then();
    });
    clock->start(everyMs);
}

// Alex, 18 Dec 2026: a release freshly downloaded lands in a folder Horizon never ran from. Files replaced in the
// folder it already ran from (a private update by script, as on WIZZ the same day) are an update: no assistant.
inline bool sameProgramFolder(const QSettings& settings, const FirstRunLaunch& launch)
{
    const auto seen = settings.value(first_run_key::directory).toString();
    return !seen.isEmpty() && !launch.applicationDirectory.isEmpty() &&
           QDir::cleanPath(seen).compare(QDir::cleanPath(launch.applicationDirectory), Qt::CaseInsensitive) == 0;
}

enum class FirstRunDecision {
    Show,          // first ordinary launch of this version: show it now
    AlreadyDone,   // already shown for this version
    NotThisLaunch, // special launch: show nothing, mark nothing
    Updated        // a version the updater installed or put in the same folder: noted as seen, nothing shown
};

inline bool firstRunDone(const QSettings& settings) { return settings.value(first_run_key::done, false).toBool(); }

// Used before: the assistant opens on the current choices. To be asked before beginFirstRun marks.
inline bool firstRunInstallationUsed(const QSettings& settings, const QStringList& traces, const FirstRunLaunch& launch)
{
    return firstRunDone(settings) || !traces.isEmpty() || launch.dataMovedOrReset;
}

inline FirstRunDecision decideFirstRun(const QSettings& settings, const FirstRunLaunch& launch)
{
    if (firstRunDone(settings) && settings.value(first_run_key::version).toString() == launch.version)
        return FirstRunDecision::AlreadyDone;
    if (!firstRunLaunchIsOrdinary(launch)) return FirstRunDecision::NotThisLaunch;
    const bool updated = launch.installedByUpdater || (firstRunDone(settings) && sameProgramFolder(settings, launch));
    return updated ? FirstRunDecision::Updated : FirstRunDecision::Show;
}

// Outcomes: "shown" (displayed, not answered yet), "completed", "closed", "updated" (never shown: updater).
// Whatever the outcome, done stays true for good.
inline bool markFirstRun(QSettings& settings, const QString& outcome, const QString& role = {})
{
    settings.setValue(first_run_key::done, true);
    settings.setValue(first_run_key::outcome, outcome);
    if (!settings.contains(first_run_key::utc))
        settings.setValue(first_run_key::utc, QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
    if (!role.isEmpty()) settings.setValue(first_run_key::role, role);
    settings.sync();
    return settings.status() == QSettings::NoError && firstRunDone(settings);
}

// One call for the start sequence: decides, and marks this version as shown before the display.
inline FirstRunDecision beginFirstRun(QSettings& settings, const FirstRunLaunch& launch)
{
    const auto decision = decideFirstRun(settings, launch);
    if (decision != FirstRunDecision::NotThisLaunch && !launch.applicationDirectory.isEmpty())
        settings.setValue(first_run_key::directory, QDir::cleanPath(launch.applicationDirectory));
    if (decision == FirstRunDecision::Show) {
        settings.setValue(first_run_key::version, launch.version);
        markFirstRun(settings, QStringLiteral("shown"));
    } else if (decision == FirstRunDecision::Updated) {
        settings.setValue(first_run_key::version, launch.version);
        if (firstRunDone(settings)) settings.sync();
        else markFirstRun(settings, QStringLiteral("updated"));
    }
    return decision;
}

// ---------------------------------------------------------------------------
// The choices already made on this computer
// ---------------------------------------------------------------------------

// Betas up to 130 forget at a normal close that they were mining. What they leave is the log of the GPU
// engine of THIS computer: never the wallet or its identity, which a computer that only watches may share
// with a miner. Mining was on if that log was still written in the last two hours of Horizon (a ticket
// lasted one hour at most in those Betas) and the last mining request in the flight log is not a Stop.
inline bool minedUntilLastClose(const QString& dataRoot)
{
    const QFileInfo engine(QDir(dataRoot).filePath("light-worker/native-worker.log"));
    if (dataRoot.isEmpty() || !engine.isFile() || engine.size() == 0) return false;
    const auto flights = QDir(QDir(dataRoot).filePath("diagnostics/flight"))
                             .entryInfoList({QStringLiteral("flight-*.jsonl")}, QDir::Files, QDir::Name | QDir::Reversed);
    if (flights.isEmpty()) return true;
    if (engine.lastModified().secsTo(flights.first().lastModified()) > 2 * 3600) return false;
    for (const auto& flight : flights) {
        QFile file(flight.absoluteFilePath());
        if (!file.open(QIODevice::ReadOnly) || file.size() > 4 * 1024 * 1024) continue;
        std::optional<bool> requested;
        for (const auto& line : file.readAll().split('\n')) {
            if (!line.contains("mining_request")) continue;
            const auto event = QJsonDocument::fromJson(line).object();
            if (event.value("kind") == QStringLiteral("mining_request")) requested = event.value("d").toObject().value("on").toBool();
        }
        if (requested) return *requested;
    }
    return true;
}

// What Horizon would do now without the assistant. `role` is the one this start would take;
// `mining` says that this computer was mining: a request that was cut off, or minedUntilLastClose.
inline FirstRunAnswers currentFirstRunAnswers(const QSettings& settings, HorizonRole role, bool mining)
{
    FirstRunAnswers current;
    current.role = role;
    current.extraCorpusWanted = settings.value(first_run_key::extraCorpusWanted, false).toBool();
    if (const auto folder = extraCorpusDirectory(settings); folder != defaultExtraCorpusDirectory())
        current.extraCorpusFolder = folder;
    current.name = settings.value("public/profileName").toString();
    if (current.name == QStringLiteral("PGN")) current.name.clear();
    // Agreed already, or a first name Horizon publishes by itself (public_profile_button.h).
    const auto agreed = ui::confirmedSocialProfileName(settings);
    current.publishName = !current.name.isEmpty() &&
                          (agreed == current.name || (agreed.isEmpty() && !ui::publicNameTaken(settings) &&
                                                      !settings.value("public/publishDeclined", false).toBool()));
    current.autoMine = mining || settings.value(first_run_key::miningAtClose, false).toBool() ||
                       settings.value(first_run_key::autoMinePending, false).toBool();
    current.mineAtEveryOpening = settings.value(first_run_key::mineAtEveryOpening, false).toBool();
    return current;
}

// A normal close ends the mining request. Whether this computer was mining is kept for the assistant of
// the next version only: nothing else reads it, and each start and each mining request forget it.
// A window may be closed twice (the first close stops the miner): the second one finds no request any more.
inline void rememberMiningAtClose(QSettings& settings, bool mining)
{
    if (!mining) return;
    settings.setValue(first_run_key::miningAtClose, true);
    settings.sync();
}

// ---------------------------------------------------------------------------
// Applying the answers
// ---------------------------------------------------------------------------

struct FirstRunHooks {
    // Publishes the configuration of an existing PGN Core folder. Returns an
    // error text, empty on success. Absent: the folder is ignored with a warning.
    std::function<QString(const QString& folder)> adoptCoreFolder;
    // Forgets a mining request that this start would resume. Absent: nothing to forget.
    std::function<void()> forgetMining;
    // Over a window already open, a change goes through the usual controls of that window instead of
    // waiting for the next start. Never called for a choice left as it was.
    std::function<bool(HorizonRole)> changeRole;
    std::function<void(bool)> changeMining;
};

struct FirstRunApplied {
    QStringList warnings;  // shown once in the window, and logged
    bool roleSaved{}, nameSaved{}, publicationAgreed{}, corpusWanted{}, coreFolderAdopted{};
};

// Writes, in this order: the role, the existing node folder, the extra corpus
// wish, the name (and the agreement to publish it), the mining wish, and last
// the marker. Nothing here starts a node, a download or a publication: the
// normal start that follows reads these values. `current` holds the choices the assistant
// opened on (an installation already used): a choice left as it was is not written again.
inline FirstRunApplied applyFirstRun(const FirstRunAnswers& answers, QSettings& settings, const QString& rolePath,
                                     const QString& outcome = QStringLiteral("completed"), const FirstRunHooks& hooks = {},
                                     const FirstRunAnswers* current = nullptr)
{
    FirstRunApplied applied;
    const bool fullNode = answers.role == HorizonRole::FullNode;

    applied.roleSaved = (current && current->role == answers.role) ||
                        (hooks.changeRole ? hooks.changeRole(answers.role) : saveHorizonRole(rolePath, answers.role));
    if (!applied.roleSaved)
        applied.warnings.append(QStringLiteral("Horizon could not save the startup mode. You can pick it again from the top bar."));

    if (fullNode && !answers.existingCoreFolder.isEmpty()) {
        const auto error = hooks.adoptCoreFolder ? hooks.adoptCoreFolder(answers.existingCoreFolder)
                                                 : QStringLiteral("This version cannot open an existing folder from the assistant.");
        applied.coreFolderAdopted = error.isEmpty();
        if (!error.isEmpty())
            applied.warnings.append(QStringLiteral("The existing PGN Core folder was not opened: %1 Open it from Wallet.").arg(error));
    }

    if (fullNode && answers.extraCorpusWanted) {
        settings.setValue(first_run_key::extraCorpusWanted, true);
        applied.corpusWanted = true;
        if (!answers.extraCorpusFolder.isEmpty()) {
            const auto error = setExtraCorpusDirectory(settings, answers.extraCorpusFolder);
            if (!error.isEmpty()) applied.warnings.append(error);
        }
    }

    if (fullNode && current) {
        if (!answers.extraCorpusWanted) settings.remove(first_run_key::extraCorpusWanted);
        else if (answers.extraCorpusFolder.isEmpty()) setExtraCorpusDirectory(settings, {});  // back to the default place
    }

    // A name that is empty, invalid or "PGN" (the anonymous default) is not saved.
    const auto name = ui::canonicalPublicName(answers.name);
    if (current && answers.name == current->name && answers.publishName == current->publishName) {
        // The name and its agreement stay exactly as they were.
    } else if (current && answers.name.trimmed().isEmpty()) {
        ui::savePublicProfileDraft(settings, {});  // the field was emptied: anonymous again, as in PROFILE
    } else if (name && !answers.name.trimmed().isEmpty() && *name != QStringLiteral("PGN")) {
        applied.nameSaved = ui::savePublicProfileDraft(settings, answers.name);
        if (!applied.nameSaved) applied.warnings.append(QStringLiteral("Your name could not be saved. Choose it again from PROFILE."));
        else if (answers.publishName) {
            settings.remove("public/publishDeclined");
            applied.publicationAgreed = ui::confirmSavedSocialProfile(settings, answers.name);
        }
        // Unticked on purpose: Horizon never publishes this name by itself (public_profile_button.h).
        else { settings.setValue("public/publishDeclined", true); settings.remove("public/confirmedProfileName"); settings.sync(); }
    }

    // Written only when it changes: a confirmation as it was writes nothing.
    if (settings.value(first_run_key::mineAtEveryOpening, false).toBool() != answers.mineAtEveryOpening)
        settings.setValue(first_run_key::mineAtEveryOpening, answers.mineAtEveryOpening);
    if (hooks.changeMining) {
        if (!current || current->autoMine != answers.autoMine) hooks.changeMining(answers.autoMine);
        markFirstRun(settings, outcome, horizonRoleLabel(answers.role));
        return applied;
    }
    settings.setValue(first_run_key::autoMine, answers.autoMine);
    if (answers.autoMine) settings.setValue(first_run_key::autoMinePending, true);
    else {
        settings.remove(first_run_key::autoMinePending);
        if (hooks.forgetMining) hooks.forgetMining();
    }

    markFirstRun(settings, outcome, horizonRoleLabel(answers.role));
    return applied;
}

// Closing the assistant before the end: it does not come back for this version. A new installation
// starts with the default choices (Full Node, nothing published, no automatic mining); one that was
// already used starts exactly as it would have without the assistant.
inline FirstRunApplied closeFirstRun(QSettings& settings, const QString& rolePath, const FirstRunAnswers* current = nullptr)
{
    if (current) {
        markFirstRun(settings, QStringLiteral("closed"), horizonRoleLabel(current->role));
        FirstRunApplied unchanged;
        unchanged.roleSaved = true;
        return unchanged;
    }
    return applyFirstRun(firstRunDefaults(), settings, rolePath, QStringLiteral("closed"));
}

// ---------------------------------------------------------------------------
// "Start mining as soon as Horizon is ready"
// ---------------------------------------------------------------------------

// The wish outlives restarts until mining was requested once, by Horizon or by
// the user. Attempts are spaced so a long first sync does not fill the log.
class FirstRunAutoMining {
public:
    explicit FirstRunAutoMining(const QSettings& settings, qint64 spacingMs = 30000)
        : pending_(settings.value(first_run_key::autoMinePending, false).toBool()), spacingMs_(spacingMs) {}

    bool pending() const { return pending_; }
    // The box was ticked over a window already open: the same wish, for this window or the next start.
    void wish(QSettings& settings)
    {
        pending_ = true;
        attempted_ = false;
        settings.setValue(first_run_key::autoMinePending, true);
        settings.sync();
    }
    // True when an attempt may be made now; the caller then reports its result.
    bool due(qint64 nowMs)
    {
        if (!pending_ || (attempted_ && nowMs - lastAttemptMs_ < spacingMs_)) return false;
        attempted_ = true;
        lastAttemptMs_ = nowMs;
        return true;
    }
    // Mining was requested (accepted start, or any choice of the user).
    void settle(QSettings& settings)
    {
        if (!pending_) return;
        pending_ = false;
        settings.remove(first_run_key::autoMinePending);
        settings.sync();
    }

private:
    bool pending_{}, attempted_{};
    qint64 lastAttemptMs_{}, spacingMs_{};
};

// ---------------------------------------------------------------------------
// Page 2: what is already on this computer
// ---------------------------------------------------------------------------

struct FirstRunFindings {
    QString walletFolder;  // empty: no wallet found
    QString chainFolder;   // empty: no chain data found
    QString home;
    qint64 freeBytes{-1};  // -1: unknown
};

// Looks at names only, in the folder where earlier PGN Core versions kept
// their data. Never opens a file: the wallet view does the real verification.
inline FirstRunFindings inspectFirstRunData(const QString& coreDataFolder, bool testnet)
{
    FirstRunFindings found;
    found.home = horizonHome();
    const QFileInfo data(coreDataFolder);
    if (!coreDataFolder.isEmpty() && data.isDir() && !data.isSymLink() && !data.isJunction()) {
        const QDir network(testnet ? QDir(coreDataFolder).filePath("testnet") : coreDataFolder);
        const QFileInfo wallets(network.filePath("wallets"));
        if (QFileInfo(network.filePath("wallet.dat")).isFile()) found.walletFolder = QDir::toNativeSeparators(network.absolutePath());
        else if (wallets.isDir() && !wallets.isSymLink() && !wallets.isJunction()) {
            int visited = 0;
            for (const auto& entry : QDir(wallets.absoluteFilePath()).entryInfoList(QDir::Dirs | QDir::Files | QDir::NoDotAndDotDot)) {
                if (++visited > 64) break;
                if (entry.isSymLink() || entry.isJunction()) continue;
                const bool wallet = entry.isDir() ? QFileInfo(QDir(entry.absoluteFilePath()).filePath("wallet.dat")).isFile()
                                                  : entry.fileName().compare("wallet.dat", Qt::CaseInsensitive) == 0;
                if (wallet) { found.walletFolder = QDir::toNativeSeparators(wallets.absoluteFilePath()); break; }
            }
        }
        if (QFileInfo(network.filePath("blocks")).isDir()) found.chainFolder = QDir::toNativeSeparators(network.absolutePath());
    }
    // Free space of the disk that will hold the home, even before it exists.
    QFileInfo existing(found.home);
    for (int up = 0; up < 16 && !existing.filePath().isEmpty() && !existing.exists(); ++up) {
        const QFileInfo parent(existing.absolutePath());
        if (parent.filePath() == existing.filePath()) break;
        existing = parent;
    }
    if (existing.exists()) {
        const QStorageInfo disk(existing.absoluteFilePath());
        if (disk.isValid() && disk.isReady()) found.freeBytes = disk.bytesAvailable();
    }
    return found;
}

// The node this Horizon is already configured with (wallet-core.json) is the one it will reuse.
inline void showConfiguredCore(FirstRunFindings& found, const QString& coreRuntime)
{
    QFile file(QDir(coreRuntime).filePath("wallet-core.json"));
    if (coreRuntime.isEmpty() || !file.open(QIODevice::ReadOnly) || file.size() > 32768) return;
    const auto profile = QJsonDocument::fromJson(file.readAll()).object();
    const auto data = profile.value("data_directory").toString();
    if (data.isEmpty()) return;
    const QDir network(profile.value("chain").toString() == QStringLiteral("test") ? QDir(data).filePath("testnet") : data);
    const auto wallets = profile.value("wallet_directory").toString();
    found.walletFolder = QDir::toNativeSeparators(wallets.isEmpty() ? network.filePath("wallets") : wallets);
    found.chainFolder = QDir::toNativeSeparators(network.path());
}

inline QString firstRunFreeSpaceText(qint64 bytes)
{
    if (bytes < 0) return {};
    const double gigabytes = double(bytes) / (1024.0 * 1024.0 * 1024.0);
    return gigabytes >= 10 ? QStringLiteral("%1 GB free").arg(qint64(gigabytes))
                           : QStringLiteral("%1 GB free").arg(gigabytes, 0, 'f', 1);
}

}  // namespace pgn::app
