#include "app/pgn_command.h"
#include "cli/link.h"
#include "cli/service.h"
#include "cli/setup.h"
#include "cli/state.h"

#include <QCoreApplication>
#include <QFile>
#include <QJsonDocument>
#include <QProcess>
#include <QTemporaryDir>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>

namespace app = pgn::app;
using namespace pgn::cli;

static void require(bool condition, const char* what) { if (!condition) throw std::runtime_error(what); }
static QJsonObject parsed(const char* text)
{
    const auto value = QJsonDocument::fromJson(text).object();
    require(!value.isEmpty(), "the example is readable");
    return value;
}

int main(int argc, char** argv) try {
    if (argc > 1 && std::string(argv[1]) == "--said") { // this very program, standing in for `pgn`
        for (int i = 2; i < argc; ++i) std::cout << (i > 2 ? "|" : "") << argv[i];
        return 3;
    }
    QCoreApplication application(argc, argv);
    const auto page = parsed(R"({"now":1798236720,"unit":"tPGN","version":"Beta 153","mining_address":"tpgn1qexample","height":1141,"difficulty":27.5,
      "node":{"full":true,"peers":8,"light":3,"chain":"Gold testnet","sync":"Up to date"},
      "wallet":{"hidden":false,"balance":1148260,"immature":-5},
      "chain":{"spans":[{"ranges":286,"mine":121,"earned":70200,"blocks":18}]},
      "here":[{"id":"GPU-abcdef12","name":"RTX 3090","mining":true,"stopping":false},{"id":"GPU-ffff0000","name":"RTX 3060","mining":false,"stopping":false}],
      "mining":{"cards":[{"id":"gpu-ABCDEF12","device":"RTX 3090","running":true,"ticket":"5253","stage":"Searching","progress":0.68,"eta":100,"best":1176,"merit":25.341},
                         {"id":"GPU-far","device":"Office · RTX 2060","running":false,"late":true,"ticket":""}]}})");
    const auto now = state(page);
    const auto cards = now.value("cards").toArray();
    require(cards.size() == 2 && cards[0].toObject().value("ticket") == "5253" && cards[0].toObject().value("seconds_left") == 100, "a card keeps its ticket whatever the case of its identifier");
    require(!cards[1].toObject().contains("ticket") && cards[1].toObject().value("number") == 2, "a card at rest has no ticket");
    require(now.value("linked_computers").toArray().size() == 1 && !now.value("linked_computers").toArray()[0].toObject().value("answers").toBool(), "a card of another computer is told apart");
    require(now.value("wallet").toObject().value("balance") == "11482.60" && now.value("wallet").toObject().value("maturing") == "-0.05", "amounts are exact");
    require(now.value("last_24_hours").toObject().value("golds") == 18 && now.value("last_24_hours").toObject().value("earned") == "702.00", "the last 24 hours");

    require(now.value("mining_address") == "tpgn1qexample" && !state({}).contains("mining_address"), "the address that mining pays to");
    const auto text = statusText(now, {});
    for (const auto* wanted : {"PGN Horizon · Beta 153 · Gold testnet · Full Node", "Block 1141 · Up to date · 8 peers · serves 3 Light Miners · difficulty 27.50", "18 Golds · 286 tickets · 121 of mine",
                               "11482.60 tPGN", "1  RTX 3090           Mining · Ticket 5253 · Searching 68 % · 2 min left · best gap 1,176, merit 25.34", "2  RTX 3060           Off", "No answer from its computer"})
        require(text.contains(QString::fromUtf8(wanted)), wanted);
    require(!text.contains('\x1b') && statusText(now, {true}).contains("\x1b[36mMining\x1b[0m"), "colours only when asked");

    // On, but no ticket yet: neither mining nor off.
    auto early = page;
    auto here = page.value("here").toArray();
    auto asked = here[1].toObject(); asked["wanted"] = true; here[1] = asked; early["here"] = here;
    require(statusText(state(early), {}).contains("2  RTX 3060           On, waiting for work") && !cards[1].toObject().value("waiting").toBool(), "a card that waits for work says so");

    // Hidden amounts stay hidden, for a script as well.
    auto quiet = page;
    quiet["wallet"] = QJsonObject{{"hidden", true}};
    const auto told = QString::fromUtf8(QJsonDocument(state(quiet)).toJson());
    require(!told.contains("11482") && !told.contains("702.00") && !told.contains("wallet"), "hidden amounts stay hidden");
    require(statusText(state({}), {}).contains("Not ready yet"), "a Horizon that knows nothing yet says so");

    require(choose(cards, {}).cards.size() == 2, "without a name, every card");
    require(choose(cards, "2").cards[0].toObject().value("name") == "RTX 3060", "by number");
    require(!choose(cards, "9").error.isEmpty() && !choose(cards, "0").error.isEmpty(), "a small number is never a part of a name");
    require(choose(cards, "3090").cards.size() == 1 && choose(cards, "gpu-abc").cards.size() == 1, "by name or identifier");
    require(choose(cards, "rtx").cards.isEmpty() && choose(cards, "rtx").error.contains("Several"), "never a guess between two cards");
    require(!choose(cards, "4090").error.isEmpty() && !choose({}, {}).error.isEmpty(), "an unknown card is refused");
    const auto answered = [](QStringList lines, pgn::app::FirstRunAnswers from, bool used) {
        auto left = std::make_shared<QStringList>(std::move(lines));
        return askSetup({[](const QString&) {}, [left]() -> std::optional<QString> { if (left->isEmpty()) return {}; return left->takeFirst(); }}, from, used);
    };
    using pgn::app::HorizonRole;
    const auto usual = answered({"", "", "", "", ""}, pgn::app::firstRunDefaults(), false);
    require(usual && usual->role == HorizonRole::FullNode && !usual->extraCorpusWanted && usual->name.isEmpty() && !usual->publishName && usual->autoMine && !usual->mineAtEveryOpening, "Enter everywhere: the usual choices, nothing published");
    const auto light = answered({"n", "PGN", "  Ada ", "what", "", "no", "y"}, pgn::app::firstRunDefaults(), false);
    require(light && light->role == HorizonRole::LightMiner && light->name == "Ada" && !light->publishName && !light->autoMine && light->mineAtEveryOpening, "a Light Miner is not asked for the corpus, and a name is published on a clear yes only");
    require(answered({"", "y", "Ada", "yes", "", ""}, pgn::app::firstRunDefaults(), false)->publishName, "a clear yes publishes");
    require(!answered({"", ""}, pgn::app::firstRunDefaults(), false), "leaving in the middle answers nothing");
    auto before = *light; before.publishName = true;
    const auto kept = answered({"", "", "", ""}, before, true);
    require(kept && kept->role == HorizonRole::LightMiner && kept->name == "Ada" && kept->publishName && !kept->autoMine && kept->mineAtEveryOpening, "on a computer already used, Enter keeps everything");
    const auto unit = serviceUnit(QStringLiteral("/home/ada/PGN \"100%\"/pgn"));
    require(unit.contains(QStringLiteral("ExecStart=\"/home/ada/PGN \\\"100%%\\\"/pgn\" open --no-window\n")) && unit.contains("ExecStop=") && !unit.contains("%1"), "the service quotes its program");
#ifndef Q_OS_WIN
    {
        QTemporaryDir home;
        const auto put = [&](const QString& path) { QDir().mkpath(QFileInfo(path).absolutePath()); QFile file(path); require(file.open(QIODevice::WriteOnly), "a file for the link"); file.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner); };
        const auto link = app::commandLink(home.path()), old = home.filePath("old"), next = home.filePath("next");
        for (const auto& folder : {old, next}) for (const auto name : {"/pgn", "/PGN-Horizon"}) put(folder + name);
        require(!app::followCommandLink(old, false, link) && !QFileInfo(link).isSymLink(), "no link is made unless asked");
        require(app::followCommandLink(old, true, link) && QFileInfo(link).symLinkTarget() == old + "/pgn", "the link is made when asked");
        require(app::followCommandLink(next, false, link) && QFileInfo(link).symLinkTarget() == next + "/pgn", "the link follows an update");
        QDir(next).removeRecursively();
        require(app::followCommandLink(old, false, link) && QFileInfo(link).symLinkTarget() == old + "/pgn", "a link to a removed version is repaired");
        QFile::remove(link);
        put(link);
        require(!app::followCommandLink(old, true, link) && !QFileInfo(link).isSymLink(), "another program of that name stays");
    }
#else
    {
        require(app::commandScript("C:/a/PGN/PGN Horizon/v1/pgn.exe", "C:/a/PGN/pgn.cmd") == "@echo off\r\n\"%~dp0PGN Horizon\\v1\\pgn.exe\" %*\r\n", "an installed version, from the folder of the command");
        require(app::commandScript("D:/100%/pgn.exe", "C:/a/PGN/pgn.cmd") == "@echo off\r\n\"D:\\100%%\\pgn.exe\" %*\r\n", "a release opened from another disk");
        QTemporaryDir home;
        const auto link = app::commandLink(home.path());
        const auto put = [&](const QString& folder) { QDir().mkpath(folder); require(QFile::copy(QCoreApplication::applicationFilePath(), folder + "/pgn.exe"), "a program for the command"); };
        const auto old = home.filePath("old"), next = home.filePath(QString::fromUtf8("version é 100%"));
        put(old);
        put(next);
        require(!app::followCommandLink(old, false, link) && app::followCommandLink(old, true, link) && app::followCommandLink(next, false, link), "the command follows an update");
        QProcess asked;
        asked.setNativeArguments("/d /c \"\"" + QDir::toNativeSeparators(link) + "\" --said \"a b\" c\"");
        asked.setProgram("cmd.exe");
        asked.start();
        require(asked.waitForFinished(20000) && asked.readAllStandardOutput().trimmed() == "a b|c" && asked.exitCode() == 3, "the command hands over the words and the exit code");
        require(!app::followCommandLink(home.filePath("none"), true, link), "a folder without the program changes nothing");
    }
#endif
    {
        // The service answers a wish with what it knew before it, as the real one does.
        struct Service {
            QString step = "linked", next, problem;
            QStringList heard;
            QJsonObject answer(const QJsonObject& wish)
            {
                const auto op = wish.value("op").toString();
                const QJsonObject before{{"step", step}, {"code", "ABCD-EFGH"}, {"number", "123 456"}, {"other", "Office"}, {"problem", problem},
                                         {"cards", QJsonArray{QJsonObject{{"id", "aa"}, {"name", "RTX 3090"}}, QJsonObject{{"id", "bb"}, {"name", "RTX 3060"}}}}};
                if (op.isEmpty()) { if (!next.isEmpty()) step = std::exchange(next, {}); return before; }
                heard << (op == "allow" ? QString::fromUtf8(QJsonDocument(wish.value("cards").toArray()).toJson(QJsonDocument::Compact)) : op == "compared" ? (wish.value("same").toBool() ? "same" : "differs") : op);
                if (op == "cancel" || op == "finish") next = "list";
                else if (op == "add") next = "code";
                else if (op == "join") { if (wish.value("code") == "wrong") problem = "This code is not complete."; else next = "compare"; }
                else if (op == "compared") { next = wish.value("same").toBool() ? "allow" : "failed"; if (next == "failed") problem = "The numbers differ."; }
                else if (op == "allow") next = "linked";
                return before;
            }
        };
        const auto run = [](QStringList lines, Service& service) {
            QString said;
            const bool linked = linkComputer({[&](const QString& text) { said += text; }, [&]() -> std::optional<QString> { if (lines.isEmpty()) return {}; return lines.takeFirst(); }},
                [&](const QJsonObject& wish) { return service.answer(wish); }, [] {});
            return std::pair(linked, said);
        };
        Service good, refused, differs, wrong, gone;
        const auto [linked, said] = run({"wxyz", "y", "y", "", "n"}, good);
        require(linked && good.heard == QStringList({"cancel", "add", "join", "same", R"([{"command":false,"id":"aa","see":true},{"command":false,"id":"bb","see":false}])", "finish"}), "a link asks each question once, and allows only what was said");
        require(said.contains("123 456") && said.count("same number?") == 1 && said.endsWith("Linked with Office.\n"), "both numbers are compared by a person");
        require(!run({"wxyz", "n"}, differs).first && !differs.heard.contains("same") && differs.heard.last() == "cancel", "numbers that differ end the link");
        require(!run({"wxyz", ""}, refused).first && !refused.heard.contains("same"), "Enter never says that the numbers are the same");
        require(!run({"wrong"}, wrong).first && wrong.heard.last() == "cancel", "a wrong code says why");
        require(!run({"wxyz", "y"}, gone).first && gone.heard.last() == "cancel", "leaving in the middle links nothing");
        const auto mine = parsed(R"({"computers":[{"id":"1","name":"Home","here":true,"cards":["RTX 3090"]},{"id":"2","name":"Office","online":true,"cards":[],"allowed":[{"name":"RTX 3090","see":true,"command":true}]},{"id":"3","name":"Officer"}],"off":true})");
        require(computerNamed(mine, "office").value("id") == "2" && computerNamed(mine, "offi").isEmpty() && computerNamed(mine, "home").isEmpty(), "never a guess between two computers");
        require(computersText(mine).contains("Here it may use RTX 3090 (see, start and stop)") && computersText(mine).contains("Remote access is off"), "the list says what each may do");
    }
    {
        const Style plain;
        const auto on = corpusText(parsed(R"({"state":"on","lists":1204,"audited":3475,"folder":"/data/lists","free":52400000000})"), plain);
        require(on == "Extra corpus  On\nLists         1,204 saved here · 3,475 audited tickets\nFolder        /data/lists · 52.4 GB free\n", "the extra corpus: its state, its lists, its room");
        const auto off = corpusText(parsed(R"({"state":"off","lists":null,"audited":null,"folder":"/data/lists"})"), plain);
        require(off == "Extra corpus  Off\nFolder        /data/lists\n", "off: no count, and no room that nobody read");
        require(corpusText(parsed(R"({"state":"no_folder","folder":"/x"})"), plain).startsWith("Extra corpus  Folder unavailable\n"), "a folder that left is said");
        require(corpusText(parsed(R"({"state":"starting","folder":"/new","left":"/old"})"), plain).endsWith("What /old holds stays there: nothing was moved.\n"), "a new folder says what stays in the old one");
    }
    std::cout << "PASS cli state: extra corpus, link, service, setup, cards, linked computers, amounts, hidden amounts, colours, choice of a card\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << "FAIL " << error.what() << '\n';
    return 1;
}
