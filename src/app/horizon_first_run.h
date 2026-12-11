#pragma once
// First-start assistant (Alex, 9 Dec 2026): the logic, without any widget.
//
// The assistant shows once, on the very first start of a new installation, and
// never again:
//  * the marker lives in the Horizon settings file, which no chain change, no
//    update and no "Reset Horizon data" ever touches;
//  * the marker is written BEFORE the assistant is displayed, so a crash, a
//    kill or a closed assistant can never bring it back;
//  * an installation that was already used (any trace below) gets the marker
//    without seeing the assistant;
//  * an automated or special launch neither shows nor marks.
// Closing the assistant counts as finished: Horizon starts with the defaults.
#include "app/horizon_home.h"
#include "app/horizon_startup_role.h"
#include "ui/public_profile_store.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QSettings>
#include <QStorageInfo>
#include <QStringList>
#include <functional>

namespace pgn::app {

namespace first_run_key {
inline constexpr auto done = "onboarding/first_run_done";
inline constexpr auto outcome = "onboarding/first_run_outcome";
inline constexpr auto utc = "onboarding/first_run_utc";
inline constexpr auto role = "onboarding/first_run_role";
inline constexpr auto autoMine = "onboarding/auto_mine";
inline constexpr auto autoMinePending = "onboarding/auto_mine_pending";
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
// new installation. One trace is enough to keep the assistant away.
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

enum class FirstRunDecision {
    Show,                  // new installation, ordinary launch: show it now
    AlreadyDone,           // the marker exists
    ExistingInstallation,  // used before: mark as done, show nothing
    NotThisLaunch          // special launch: show nothing, mark nothing
};

inline bool firstRunDone(const QSettings& settings) { return settings.value(first_run_key::done, false).toBool(); }

inline FirstRunDecision decideFirstRun(const QSettings& settings, const QStringList& traces, const FirstRunLaunch& launch)
{
    if (firstRunDone(settings)) return FirstRunDecision::AlreadyDone;
    // The health check of an update must not change anything, the marker included.
    if (launch.arguments.contains(QStringLiteral("--update-healthcheck")) || !launch.homeAvailable)
        return FirstRunDecision::NotThisLaunch;
    if (!traces.isEmpty() || launch.dataMovedOrReset) return FirstRunDecision::ExistingInstallation;
    return firstRunLaunchIsOrdinary(launch) ? FirstRunDecision::Show : FirstRunDecision::NotThisLaunch;
}

// Outcomes: "shown" (displayed, not answered yet), "completed", "closed",
// "existing-installation". Whatever the outcome, done stays true for good.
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

// One call for the start sequence: decides, and writes the marker whenever the
// assistant must never show (again). Show already carries the marker "shown".
inline FirstRunDecision beginFirstRun(QSettings& settings, const QStringList& traces, const FirstRunLaunch& launch)
{
    const auto decision = decideFirstRun(settings, traces, launch);
    if (decision == FirstRunDecision::Show) markFirstRun(settings, QStringLiteral("shown"));
    else if (decision == FirstRunDecision::ExistingInstallation) markFirstRun(settings, QStringLiteral("existing-installation"));
    return decision;
}

// ---------------------------------------------------------------------------
// Applying the answers
// ---------------------------------------------------------------------------

struct FirstRunHooks {
    // Publishes the configuration of an existing PGN Core folder. Returns an
    // error text, empty on success. Absent: the folder is ignored with a warning.
    std::function<QString(const QString& folder)> adoptCoreFolder;
};

struct FirstRunApplied {
    QStringList warnings;  // shown once in the window, and logged
    bool roleSaved{}, nameSaved{}, publicationAgreed{}, corpusWanted{}, coreFolderAdopted{};
};

// Writes, in this order: the role, the existing node folder, the extra corpus
// wish, the name (and the agreement to publish it), the mining wish, and last
// the marker. Nothing here starts a node, a download or a publication: the
// normal start that follows reads these values.
inline FirstRunApplied applyFirstRun(const FirstRunAnswers& answers, QSettings& settings, const QString& rolePath,
                                     const QString& outcome = QStringLiteral("completed"), const FirstRunHooks& hooks = {})
{
    FirstRunApplied applied;
    const bool fullNode = answers.role == HorizonRole::FullNode;

    applied.roleSaved = saveHorizonRole(rolePath, answers.role);
    if (!applied.roleSaved)
        applied.warnings.append(QStringLiteral("Horizon could not save the startup mode. You can pick it again from the top bar."));

    if (fullNode && !answers.existingCoreFolder.isEmpty()) {
        const auto error = hooks.adoptCoreFolder ? hooks.adoptCoreFolder(answers.existingCoreFolder)
                                                 : QStringLiteral("This version cannot open an existing folder from the assistant.");
        applied.coreFolderAdopted = error.isEmpty();
        if (!error.isEmpty())
            applied.warnings.append(QStringLiteral("The existing PGN Core folder was not opened: %1 Open it from Wallet.").arg(error));
    }

    // The extra corpus is not built yet: only the wish and its folder are kept.
    if (fullNode && answers.extraCorpusWanted) {
        settings.setValue(first_run_key::extraCorpusWanted, true);
        applied.corpusWanted = true;
        if (!answers.extraCorpusFolder.isEmpty()) {
            const auto error = setExtraCorpusDirectory(settings, answers.extraCorpusFolder);
            if (!error.isEmpty()) applied.warnings.append(error);
        }
    }

    // A name that is empty, invalid or "PGN" (the anonymous default) is not saved.
    const auto name = ui::canonicalPublicName(answers.name);
    if (name && !answers.name.trimmed().isEmpty() && *name != QStringLiteral("PGN")) {
        applied.nameSaved = ui::savePublicProfileDraft(settings, answers.name);
        if (!applied.nameSaved) applied.warnings.append(QStringLiteral("Your name could not be saved. Choose it again from PROFILE."));
        else if (answers.publishName) applied.publicationAgreed = ui::confirmSavedSocialProfile(settings, answers.name);
        // Unticked on purpose: Horizon never publishes this name by itself (public_profile_button.h).
        else { settings.setValue("public/publishDeclined", true); settings.sync(); }
    }

    settings.setValue(first_run_key::autoMine, answers.autoMine);
    if (answers.autoMine) settings.setValue(first_run_key::autoMinePending, true);
    else settings.remove(first_run_key::autoMinePending);

    markFirstRun(settings, outcome, horizonRoleLabel(answers.role));
    return applied;
}

// Closing the assistant before the end: it never comes back, and Horizon
// starts with the default choices (Full Node, nothing published, no automatic mining).
inline FirstRunApplied closeFirstRun(QSettings& settings, const QString& rolePath)
{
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

inline QString firstRunFreeSpaceText(qint64 bytes)
{
    if (bytes < 0) return {};
    const double gigabytes = double(bytes) / (1024.0 * 1024.0 * 1024.0);
    return gigabytes >= 10 ? QStringLiteral("%1 GB free").arg(qint64(gigabytes))
                           : QStringLiteral("%1 GB free").arg(gigabytes, 0, 'f', 1);
}

}  // namespace pgn::app
