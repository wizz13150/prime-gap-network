#pragma once

#include "cli/command_name.h"
#include "app/horizon_first_run.h"

#include <QString>
#include <functional>
#include <optional>

// `pgn setup`: the questions of the first-start assistant, for a computer without a screen. The answers are applied by
// the assistant's own code (horizon_first_run.h).
namespace pgn::cli {

inline QString headlessSetupError(const QString& roleFile)
{
    if (!QFileInfo(roleFile).exists()) return QStringLiteral("Answer the first questions once: " PGN_COMMAND " setup");
    if (!app::readStartupRole(true, true, roleFile).warning.isEmpty())
        return QStringLiteral("The saved startup mode cannot be read. Set it again with: " PGN_COMMAND " setup");
    return {};
}

struct Talk {
    std::function<void(const QString&)> say;
    std::function<std::optional<QString>()> hear; // one line; nothing: the person left
};

inline std::optional<bool> yes(const Talk& talk, const QString& question, bool usual)
{
    for (;;) {
        talk.say(question + (usual ? QStringLiteral(" [Y/n] ") : QStringLiteral(" [y/N] ")));
        const auto answer = talk.hear();
        if (!answer) return {};
        const auto word = answer->trimmed().toLower();
        if (word.isEmpty()) return usual;
        if (word == "y" || word == "yes") return true;
        if (word == "n" || word == "no") return false;
        talk.say(QStringLiteral("Please answer y or n.\n"));
    }
}

// Starts from `answers`: the usual ones, or those already chosen on this computer. Nothing is written here.
inline std::optional<app::FirstRunAnswers> askSetup(const Talk& talk, app::FirstRunAnswers answers, bool used)
{
    using app::HorizonRole;
    talk.say(QStringLiteral("Enter keeps the choice shown in capitals. Ctrl+C leaves without changing anything.\n\n"
                            "A Full Node keeps the whole chain and checks everything itself.\n"
                            "A Light Miner only mines: it asks the full nodes of the network.\n"));
    const auto full = yes(talk, QStringLiteral("Run a Full Node?"), answers.role == HorizonRole::FullNode);
    if (!full) return {};
    answers.role = *full ? HorizonRole::FullNode : HorizonRole::LightMiner;

    if (*full) {
        talk.say(QStringLiteral("\nThe extra corpus keeps every large gap of every audited ticket, for research. It takes disk space.\n"));
        const auto corpus = yes(talk, QStringLiteral("Keep the extra corpus?"), answers.extraCorpusWanted);
        if (!corpus) return {};
        answers.extraCorpusWanted = *corpus;
    } else answers.extraCorpusWanted = false;

    for (;;) {
        talk.say(QStringLiteral("\nYour name on the network, or - to stay anonymous [%1] ").arg(answers.name.isEmpty() ? QStringLiteral("anonymous") : answers.name));
        const auto answer = talk.hear();
        if (!answer) return {};
        const auto typed = answer->trimmed();
        if (typed.isEmpty()) break;
        if (typed == "-") { answers.name.clear(); answers.publishName = false; break; }
        const auto name = ui::canonicalPublicName(typed);
        if (!name || *name == QStringLiteral("PGN")) { talk.say(QStringLiteral("This name cannot be used. Try another one.\n")); continue; }
        if (*name != answers.name) answers.publishName = false;
        answers.name = *name;
        break;
    }
    if (!answers.name.isEmpty() && !answers.publishName) {
        const auto publish = yes(talk, QStringLiteral("Publish \"%1\"? A published name is permanent.").arg(answers.name), false);
        if (!publish) return {};
        answers.publishName = *publish;
    }

    talk.say(QStringLiteral("\n"));
    const auto mine = yes(talk, QStringLiteral("Start mining as soon as Horizon is ready?"), used ? answers.autoMine : true);
    if (!mine) return {};
    answers.autoMine = *mine;
    const auto always = yes(talk, QStringLiteral("At every opening, mine again on the cards that were mining?"), answers.mineAtEveryOpening);
    if (!always) return {};
    answers.mineAtEveryOpening = *always;
    return answers;
}

}
